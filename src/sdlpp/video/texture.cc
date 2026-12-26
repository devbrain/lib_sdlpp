/**
 * @file texture.cc
 * @brief Textures that share a palette.
 */

#include <sdlpp/video/texture.hh>

#include "surface_pixels.hh"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace sdlpp {
#if SDL_VERSION_ATLEAST(3, 4, 0)
    namespace {
        // The indices an INDEX8 texture holds.
        constexpr std::size_t max_colors = 256;

        // @p pal if a texture can share it, or why not.
        [[nodiscard]] expected <SDL_Palette*, std::string> shared(palette_ref pal) {
            if (!pal) {
                return make_unexpectedf("Invalid palette");
            }
            if (pal.size() > max_colors) {
                return make_unexpectedf("A palette of", pal.size(), "colours has more than an INDEX8 texture's",
                                        max_colors, "indices reach");
            }
            return pal.get();
        }

        // @p tex sharing @p pal, blended if the palette has an entry that is not fully opaque.
        [[nodiscard]] expected <texture, std::string> sharing(texture tex, SDL_Palette* pal) {
            if (!SDL_SetTexturePalette(tex.get(), pal)) {
                return make_unexpectedf(get_error());
            }
            const std::span <const SDL_Color> colors{pal->colors, static_cast <std::size_t>(pal->ncolors)};
            const bool translucent = std::any_of(colors.begin(), colors.end(),
                                                 [](const SDL_Color& c) { return c.a != 255; });
            if (!SDL_SetTextureBlendMode(tex.get(), translucent ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE)) {
                return make_unexpectedf(get_error());
            }
            return tex;
        }

        // Holds a surface locked while its pixels are read, if it must be.
        class surface_lock {
            public:
                explicit surface_lock(SDL_Surface* s)
                    : m_surface(SDL_MUSTLOCK(s) ? s : nullptr) {
                    if (m_surface != nullptr && !SDL_LockSurface(m_surface)) {
                        m_surface = nullptr;
                        m_failed = true;
                    }
                }

                ~surface_lock() {
                    if (m_surface != nullptr) {
                        SDL_UnlockSurface(m_surface);
                    }
                }

                surface_lock(const surface_lock&) = delete;
                surface_lock& operator=(const surface_lock&) = delete;

                [[nodiscard]] bool failed() const noexcept {
                    return m_failed;
                }

            private:
                SDL_Surface* m_surface;
                bool m_failed = false;
        };

        // An INDEX8 texture of @p s's indices, sharing @p pal, or the surface's own palette when
        // there is no @p pal.
        [[nodiscard]] expected <texture, std::string> indexed_texture(const renderer& r, const surface& s,
                                                                    std::optional <palette_ref> pal,
                                                                    texture_access access) {
            if (!r) {
                return make_unexpectedf("Invalid renderer");
            }
            if (!s) {
                return make_unexpectedf("Invalid surface");
            }
            SDL_Surface* source = s.get();
            if (!SDL_ISPIXELFORMAT_INDEXED(source->format)) {
                return make_unexpectedf("A texture with a palette is made from an indexed surface, not",
                                        SDL_GetPixelFormatName(source->format));
            }
            if (SDL_SurfaceHasColorKey(source)) {
                return make_unexpectedf("A texture has no colour key: remove the surface's key, and give its "
                                        "palette entry alpha 0 to see through it");
            }
            if (!pal) {
                pal = palette_ref(SDL_GetSurfacePalette(source));
                if (!*pal) {
                    return make_unexpectedf("The surface has no palette to share: pass the palette its texture "
                                            "shares");
                }
            }
            const auto palette = shared(*pal);
            if (!palette) {
                return make_unexpectedf(palette.error());
            }
            // 1, 2, 4 or 8, as the format is indexed.
            const int bits = SDL_BITSPERPIXEL(source->format);

            const surface_lock lock(source);
            if (lock.failed()) {
                return make_unexpectedf(get_error());
            }
            if (source->pixels == nullptr) {
                return make_unexpectedf("The surface has no pixels");
            }
            const int w = source->w;
            const int h = source->h;
            // The indices a byte each: an INDEX8 surface's rows as they are, narrower ones widened.
            const auto* rows = static_cast <const std::uint8_t*>(source->pixels);
            int pitch = source->pitch;
            std::vector <std::uint8_t> widened;
            if (bits != 8) {
                const bool msb_first = SDL_PIXELORDER(source->format) != SDL_BITMAPORDER_4321;
                const auto bits_per_index = static_cast <std::uint8_t>(bits);
                widened.resize(static_cast <std::size_t>(w) * static_cast <std::size_t>(h));
                for (int y = 0; y < h; ++y) {
                    const std::uint8_t* row = rows + static_cast <std::ptrdiff_t>(y) * pitch;
                    std::uint8_t* out = widened.data() + static_cast <std::size_t>(y) * static_cast <std::size_t>(w);
                    for (int x = 0; x < w; ++x) {
                        out[x] = static_cast <std::uint8_t>(detail::packed_index(row, x, bits_per_index, msb_first));
                    }
                }
                rows = widened.data();
                pitch = w;
            }
            // An index past the palette's end would show whatever the renderer holds there.
            const int colors = (*palette)->ncolors;
            if (colors < (1 << bits)) {
                for (int y = 0; y < h; ++y) {
                    const std::uint8_t* row = rows + static_cast <std::ptrdiff_t>(y) * pitch;
                    for (int x = 0; x < w; ++x) {
                        if (row[x] >= colors) {
                            return make_unexpectedf("The pixel at (" + std::to_string(x) + ", " + std::to_string(y)
                                                    + ") holds index", static_cast <int>(row[x]),
                                                    "past the end of a palette of", colors, "colours");
                        }
                    }
                }
            }

            SDL_Texture* t = SDL_CreateTexture(r.get(), SDL_PIXELFORMAT_INDEX8, static_cast <SDL_TextureAccess>(access),
                                               w, h);
            if (t == nullptr) {
                return make_unexpectedf(get_error());
            }
            texture tex(t);
            if (!SDL_UpdateTexture(t, nullptr, rows, pitch)) {
                return make_unexpectedf(get_error());
            }
            return sharing(std::move(tex), *palette);
        }
    }

    expected <texture, std::string> texture::create(const renderer& renderer, pixel_format_enum format,
                                                    texture_access access, int width, int height, palette_ref pal) {
        if (!renderer) {
            return make_unexpectedf("Invalid renderer");
        }
        const auto sdl_format = static_cast <SDL_PixelFormat>(format);
        if (sdl_format != SDL_PIXELFORMAT_INDEX8) {
            return make_unexpectedf("A texture with a palette is INDEX8, as SDL makes no other indexed textures, not",
                                    SDL_GetPixelFormatName(sdl_format));
        }
        const auto palette = shared(pal);
        if (!palette) {
            return make_unexpectedf(palette.error());
        }
        SDL_Texture* t = SDL_CreateTexture(renderer.get(), sdl_format, static_cast <SDL_TextureAccess>(access), width,
                                           height);
        if (t == nullptr) {
            return make_unexpectedf(get_error());
        }
        return sharing(texture(t), *palette);
    }

    expected <texture, std::string> texture::create_indexed(const renderer& renderer, const surface& surface,
                                                            texture_access access) {
        return indexed_texture(renderer, surface, std::nullopt, access);
    }

    expected <texture, std::string> texture::create_indexed(const renderer& renderer, const surface& surface,
                                                            palette_ref pal, texture_access access) {
        return indexed_texture(renderer, surface, pal, access);
    }
#endif
}

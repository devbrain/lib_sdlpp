//
// Created by igor on 7/14/25.
//

#pragma once

/**
 * @file texture.hh
 * @brief Modern C++ wrapper for SDL3 texture functionality
 * 
 * This header provides RAII-managed wrappers around SDL3's texture system,
 * which represents images in GPU memory for fast rendering.
 */

#include <sdlpp/core/sdl.hh>
#include <sdlpp/core/error.hh>
#include <sdlpp/detail/expected.hh>
#include <sdlpp/detail/export.hh>
#include <sdlpp/detail/pointer.hh>
#include <sdlpp/utility/geometry.hh>
#include <sdlpp/detail/geometry_conversion.hh>
#include <sdlpp/video/color.hh>
#include <sdlpp/video/pixels.hh>
#include <sdlpp/video/blend_mode.hh>
#include <sdlpp/video/renderer.hh>
#include <sdlpp/video/surface.hh>
#include <sdlpp/video/palette.hh>
#include <string>

namespace sdlpp {
    /**
     * @brief Smart pointer type for SDL_Texture with automatic cleanup
     */
    using texture_ptr = pointer <SDL_Texture, SDL_DestroyTexture>;

    /**
     * @brief RAII wrapper for SDL_Texture
     *
     * This class provides a safe, RAII-managed interface to SDL's texture
     * functionality. Textures are GPU-resident images that can be rendered
     * quickly. The texture is automatically destroyed when the object goes
     * out of scope.
     */
    class texture {
        private:
            texture_ptr ptr;

        public:
            /**
             * @brief Default constructor - creates an empty texture
             */
            texture() = default;

            /**
             * @brief Construct from existing SDL_Texture pointer
             * @param t Existing SDL_Texture pointer (takes ownership)
             */
            explicit texture(SDL_Texture* t)
                : ptr(t) {
            }

            /**
             * @brief Move constructor
             */
            texture(texture&&) = default;

            /**
             * @brief Move assignment operator
             */
            texture& operator=(texture&&) = default;

            // Delete copy operations - textures are move-only
            texture(const texture&) = delete;
            texture& operator=(const texture&) = delete;

            /**
             * @brief Check if the texture is valid
             */
            [[nodiscard]] bool is_valid() const { return ptr != nullptr; }
            [[nodiscard]] explicit operator bool() const { return is_valid(); }

            /**
             * @brief Get the underlying SDL_Texture pointer
             */
            [[nodiscard]] SDL_Texture* get() const { return ptr.get(); }

            /**
             * @brief Get texture properties
             * @return Expected containing properties ID, or error message
             */
            [[nodiscard]] expected <SDL_PropertiesID, std::string> get_properties() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                SDL_PropertiesID props = SDL_GetTextureProperties(ptr.get());
                if (!props) {
                    return make_unexpectedf(get_error());
                }

                return props;
            }

            /**
             * @brief Get texture size
             * @return Expected containing size, or error message
             */
            [[nodiscard]] expected <size_i, std::string> get_size() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                float w, h;
                if (!SDL_GetTextureSize(ptr.get(), &w, &h)) {
                    return make_unexpectedf(get_error());
                }

                return size_i{static_cast <int>(w), static_cast <int>(h)};
            }

            /**
             * @brief A point of this texture as a texture coordinate: a fraction of its size, for
             *        vertex::tex_coord.
             *
             * A texel's corners are whole numbers; its centre is half a texel in. Int texel
             * positions convert implicitly.
             * @return Expected containing the texture coordinate, or error message
             */
            [[nodiscard]] expected <uv_pos, std::string> to_uv(const pos <texel_space, float>& p) const {
                const auto size = get_size();
                if (!size) {
                    return make_unexpectedf(size.error());
                }
                if (size->width <= 0 || size->height <= 0) {
                    return make_unexpectedf("Texture has no texels");
                }
                return uv_pos{p.x / static_cast <float>(size->width), p.y / static_cast <float>(size->height)};
            }

            /**
             * @brief A texture coordinate as a point of this texture, in texels. The inverse of
             *        to_uv().
             * @return Expected containing the texel position, or error message
             */
            [[nodiscard]] expected <pos <texel_space, float>, std::string> to_texel(const uv_pos& p) const {
                const auto size = get_size();
                if (!size) {
                    return make_unexpectedf(size.error());
                }
                return pos <texel_space, float>{p.x * static_cast <float>(size->width),
                                                p.y * static_cast <float>(size->height)};
            }

            /**
             * @brief Get the access the texture was created with
             *
             * SDL records it at creation (SDL_PROP_TEXTURE_ACCESS_NUMBER) and it never changes.
             * @return Expected containing the access, or error message
             */
            [[nodiscard]] expected <texture_access, std::string> get_access() const {
                auto props = get_properties();
                if (!props) {
                    return make_unexpectedf(props.error());
                }

                const auto access = SDL_GetNumberProperty(*props, SDL_PROP_TEXTURE_ACCESS_NUMBER, -1);
                switch (access) {
                    case SDL_TEXTUREACCESS_STATIC: return texture_access::static_access;
                    case SDL_TEXTUREACCESS_STREAMING: return texture_access::streaming;
                    case SDL_TEXTUREACCESS_TARGET: return texture_access::target;
                    default: return make_unexpectedf("Unknown texture access: ", access);
                }
            }

            /**
             * @brief Get the pixel format the texture was created with
             *
             * SDL records it at creation (SDL_PROP_TEXTURE_FORMAT_NUMBER) and it never changes. It is
             * the format SDL chose, which for a texture made from a surface can differ from the
             * surface's.
             * @return Expected containing the format, or error message
             */
            [[nodiscard]] expected <pixel_format_enum, std::string> get_format() const {
                auto props = get_properties();
                if (!props) {
                    return make_unexpectedf(props.error());
                }

                const auto format = SDL_GetNumberProperty(*props, SDL_PROP_TEXTURE_FORMAT_NUMBER,
                                                          SDL_PIXELFORMAT_UNKNOWN);
                if (format == SDL_PIXELFORMAT_UNKNOWN) {
                    return make_unexpectedf("Texture format is unknown");
                }
                return static_cast <pixel_format_enum>(format);
            }

            /**
             * @brief Get the renderer that created this texture
             *
             * The renderer is borrowed, not owned: it must not be wrapped in an owning
             * @ref renderer. A texture can be drawn and bound only by this renderer.
             * @return Expected containing the renderer, or error message
             */
            [[nodiscard]] expected <SDL_Renderer*, std::string> get_renderer() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                SDL_Renderer* owner = SDL_GetRendererFromTexture(ptr.get());
                if (!owner) {
                    return make_unexpectedf(get_error());
                }

                return owner;
            }

            /**
             * @brief Set blend mode
             * @param mode Blend mode to set (defaults to none)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_blend_mode(blend_mode mode = blend_mode::none) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                if (!SDL_SetTextureBlendMode(ptr.get(), static_cast <SDL_BlendMode>(mode))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get blend mode
             * @return Expected containing blend mode, or error message
             */
            [[nodiscard]] expected <blend_mode, std::string> get_blend_mode() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                SDL_BlendMode mode;
                if (!SDL_GetTextureBlendMode(ptr.get(), &mode)) {
                    return make_unexpectedf(get_error());
                }

                return static_cast <blend_mode>(mode);
            }

            /**
             * @brief Set color modulation
             * @param c Color for modulation (RGB components used)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_color_mod(const color& c) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                if (!SDL_SetTextureColorMod(ptr.get(), c.r, c.g, c.b)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get color modulation
             * @return Expected containing color, or error message
             */
            [[nodiscard]] expected <color, std::string> get_color_mod() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                uint8_t r, g, b;
                if (!SDL_GetTextureColorMod(ptr.get(), &r, &g, &b)) {
                    return make_unexpectedf(get_error());
                }

                return color{r, g, b, 255};
            }

            /**
             * @brief Set alpha modulation
             * @param alpha Alpha value (0-255)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_alpha_mod(uint8_t alpha) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                if (!SDL_SetTextureAlphaMod(ptr.get(), alpha)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get alpha modulation
             * @return Expected containing alpha value, or error message
             */
            [[nodiscard]] expected <uint8_t, std::string> get_alpha_mod() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                uint8_t alpha;
                if (!SDL_GetTextureAlphaMod(ptr.get(), &alpha)) {
                    return make_unexpectedf(get_error());
                }

                return alpha;
            }

            /**
             * @brief Set scale mode
             * @param mode Scale mode to use
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_scale_mode(scale_mode mode) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                if (!SDL_SetTextureScaleMode(ptr.get(), static_cast <SDL_ScaleMode>(mode))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get scale mode
             * @return Expected containing scale mode, or error message
             */
            [[nodiscard]] expected <scale_mode, std::string> get_scale_mode() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                SDL_ScaleMode mode;
                if (!SDL_GetTextureScaleMode(ptr.get(), &mode)) {
                    return make_unexpectedf(get_error());
                }

                return static_cast <scale_mode>(mode);
            }

            /**
             * @brief Update texture with new pixel data (entire texture)
             * @param pixels Pixel data
             * @param pitch Number of bytes per row
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> update(const void* pixels, int pitch) {
                return update(std::nullopt, pixels, pitch);
            }

            /**
             * @brief Update texture with new pixel data (entire texture, explicit nullopt)
             * @param pixels Pixel data
             * @param pitch Number of bytes per row
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> update(std::nullopt_t, const void* pixels, int pitch) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                if (!pixels) {
                    return make_unexpectedf("Invalid pixel data");
                }

                if (!SDL_UpdateTexture(ptr.get(), nullptr, pixels, pitch)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Update texture sub-rectangle with new pixel data
             * @param update_rect Area to update
             * @param pixels Pixel data
             * @param pitch Number of bytes per row
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_like R>
            expected <void, std::string> update(const R& update_rect,
                                                const void* pixels, int pitch) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                if (!pixels) {
                    return make_unexpectedf("Invalid pixel data");
                }

                SDL_Rect sdl_rect = detail::to_sdl_rect(update_rect);
                if (!SDL_UpdateTexture(ptr.get(), &sdl_rect, pixels, pitch)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Update texture with new pixel data (optional sub-rectangle)
             * @param update_rect Area to update (nullopt for entire texture)
             * @param pixels Pixel data
             * @param pitch Number of bytes per row
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_like R>
            expected <void, std::string> update(const std::optional <R>& update_rect,
                                                const void* pixels, int pitch) {
                if (update_rect) {
                    return update(*update_rect, pixels, pitch);
                }
                return update(std::nullopt, pixels, pitch);
            }

            /**
             * @brief Lock texture for direct pixel access (entire texture)
             * @return Expected containing pixels pointer and pitch, or error message
             * @note Only works for streaming textures
             */
            expected <std::pair <void*, int>, std::string> lock(std::nullopt_t = std::nullopt) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                void* pixels = nullptr;
                int pitch = 0;

                if (!SDL_LockTexture(ptr.get(), nullptr, &pixels, &pitch)) {
                    return make_unexpectedf(get_error());
                }

                return std::make_pair(pixels, pitch);
            }

            /**
             * @brief Lock texture for direct pixel access (sub-rectangle)
             * @param lock_rect Area to lock
             * @return Expected containing pixels pointer and pitch, or error message
             * @note Only works for streaming textures
             */
            template<rect_like R>
            expected <std::pair <void*, int>, std::string> lock(const R& lock_rect) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }

                void* pixels = nullptr;
                int pitch = 0;

                SDL_Rect sdl_rect = detail::to_sdl_rect(lock_rect);
                if (!SDL_LockTexture(ptr.get(), &sdl_rect, &pixels, &pitch)) {
                    return make_unexpectedf(get_error());
                }

                return std::make_pair(pixels, pitch);
            }

            /**
             * @brief Lock texture for direct pixel access (optional sub-rectangle)
             * @param lock_rect Area to lock (nullopt for entire texture)
             * @return Expected containing pixels pointer and pitch, or error message
             * @note Only works for streaming textures
             */
            template<rect_like R>
            expected <std::pair <void*, int>, std::string> lock(const std::optional <R>& lock_rect = std::nullopt) {
                if (lock_rect) {
                    return lock(*lock_rect);
                }
                return lock();
            }

            /**
             * @brief Unlock texture after pixel access
             */
            void unlock() {
                if (ptr) {
                    SDL_UnlockTexture(ptr.get());
                }
            }

#if SDL_VERSION_ATLEAST(3, 4, 0)
            /**
             * @brief Share @p pal with this indexed texture, in place of the palette it has.
             *
             * The texture keeps @p pal alive, so it may be destroyed after; any number of
             * textures may share it. Each draw shows the palette's colours at the moment of the
             * draw: a change shows at the next draw of every texture sharing it. On a renderer
             * that holds INDEX8 textures itself (renderer::get_texture_formats()) a change costs
             * an upload of the palette; on others SDL converts the texture's pixels again.
             *
             * The texture's blend mode stays as it is, and its indices are not checked against
             * @p pal: an index past its end shows no defined colour.
             * @return Error if the texture or @p pal is invalid, the texture is not indexed, or
             *         @p pal has more colours than its indices reach
             */
            expected <void, std::string> set_palette(palette_ref pal) {
                if (!ptr) {
                    return make_unexpectedf("Invalid texture");
                }
                if (!pal) {
                    return make_unexpectedf("Invalid palette");
                }
                if (!SDL_SetTexturePalette(ptr.get(), pal.get())) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            /**
             * @brief The palette this texture shares, to change its colours
             * @return The palette, or an invalid reference if the texture has none
             */
            [[nodiscard]] palette_ref get_palette() {
                return palette_ref(ptr ? SDL_GetTexturePalette(ptr.get()) : nullptr);
            }

            /**
             * @brief The palette this texture shares
             * @return The palette, or an invalid reference if the texture has none
             */
            [[nodiscard]] const_palette_ref get_palette() const {
                return const_palette_ref(ptr ? SDL_GetTexturePalette(ptr.get()) : nullptr);
            }
#endif

            /**
             * @brief RAII lock guard for texture pixel access
             */
            class lock_guard {
                private:
                    texture* tex;
                    bool locked;

                public:
                    void* pixels = nullptr;
                    int pitch = 0;

                    explicit lock_guard(texture& t, std::nullopt_t = std::nullopt)
                        : tex(&t), locked(false) {
                        if (auto lock_result = tex->lock(std::nullopt)) {
                            std::tie(pixels, pitch) = *lock_result;
                            locked = true;
                        }
                    }

                    template<rect_like R>
                    explicit lock_guard(texture& t, const R& area)
                        : tex(&t), locked(false) {
                        if (auto lock_result = tex->lock(area)) {
                            std::tie(pixels, pitch) = *lock_result;
                            locked = true;
                        }
                    }

                    template<rect_like R>
                    explicit lock_guard(texture& t, const std::optional <R>& area)
                        : tex(&t), locked(false) {
                        if (auto lock_result = tex->lock(area)) {
                            std::tie(pixels, pitch) = *lock_result;
                            locked = true;
                        }
                    }

                    ~lock_guard() {
                        if (locked) {
                            tex->unlock();
                        }
                    }

                    [[nodiscard]] bool is_locked() const { return locked; }

                    // Non-copyable, non-movable
                    lock_guard(const lock_guard&) = delete;
                    lock_guard& operator=(const lock_guard&) = delete;
                    lock_guard(lock_guard&&) = delete;
                    lock_guard& operator=(lock_guard&&) = delete;
            };

            // Static factory methods

            /**
             * @brief Create a texture
             * @param renderer Renderer to create texture for
             * @param format Pixel format, not an indexed one: an indexed texture is created with
             *               its palette, as it cannot be drawn without one
             * @param access Access pattern
             * @param width Texture width
             * @param height Texture height
             * @return Expected containing new texture, or error message
             */
            static expected <texture, std::string> create(
                const renderer& renderer,
                pixel_format_enum format,
                texture_access access,
                int width, int height) {
                if (!renderer) {
                    return make_unexpectedf("Invalid renderer");
                }
                if (SDL_ISPIXELFORMAT_INDEXED(static_cast <SDL_PixelFormat>(format))) {
                    return make_unexpectedf("An indexed texture cannot be drawn without a palette: create it with one");
                }

                SDL_Texture* t = SDL_CreateTexture(
                    renderer.get(),
                    static_cast <SDL_PixelFormat>(format),
                    static_cast <SDL_TextureAccess>(access),
                    width, height
                );

                if (!t) {
                    return make_unexpectedf(get_error());
                }

                return texture(t);
            }

#if SDL_VERSION_ATLEAST(3, 4, 0)
            /**
             * @brief Create an indexed texture that shares the palette @p pal, as set_palette()
             *        shares it; its indices are undefined until written (update(), lock()).
             *
             * Its blend mode is blend if @p pal has an entry that is not fully opaque now, else
             * none: a palette that becomes translucent later, a fade to transparent, needs
             * set_blend_mode(blend_mode::blend).
             * @param renderer Renderer to create the texture for
             * @param format An indexed format: INDEX8, as SDL makes no textures of fewer bits
             * @param access Access pattern; not a render target, as SDL draws on no indexed one
             * @param width Texture width
             * @param height Texture height
             * @param pal The palette to share
             * @return The texture, or an error if the format is not INDEX8, @p pal is invalid or
             *         has more than 256 colours, or SDL refuses
             */
            SDLPP_EXPORT static expected <texture, std::string> create(
                const renderer& renderer,
                pixel_format_enum format,
                texture_access access,
                int width, int height,
                palette_ref pal);

            /**
             * @brief Create an INDEX8 texture of @p surface's indices that shares the surface's
             *        palette: a change to it shows on the texture.
             *
             * Indices of 1, 2 or 4 bits are widened to a byte each. Its blend mode is blend if the
             * palette has an entry that is not fully opaque now, else none: a palette that
             * becomes translucent later needs set_blend_mode(blend_mode::blend). A texture has no
             * colour key: to see through an index, give its palette entry alpha 0. The surface's
             * blend mode and colour and alpha modulation are not carried over.
             * @param renderer Renderer to create the texture for
             * @param surface An indexed surface with a palette and no colour key
             * @param access Access pattern; not a render target, as SDL draws on no indexed one
             * @return The texture, or an error if the surface is not indexed, has no pixels, no
             *         palette or a colour key, a pixel holds an index its palette does not have, or
             *         SDL refuses
             */
            SDLPP_EXPORT static expected <texture, std::string> create_indexed(
                const renderer& renderer,
                const surface& surface,
                texture_access access = texture_access::static_access);

            /**
             * @brief Create an INDEX8 texture of @p surface's indices that shares @p pal in place
             *        of the surface's palette: so textures made from pictures that each bring
             *        their own colours share one palette, and one change reaches them all.
             *
             * As the other create_indexed(), except that the surface needs no palette.
             * @param renderer Renderer to create the texture for
             * @param surface An indexed surface with no colour key
             * @param pal The palette to share, of at most 256 colours
             * @param access Access pattern; not a render target, as SDL draws on no indexed one
             * @return The texture, or an error if the surface is not indexed, has no pixels or a
             *         colour key, @p pal is invalid or has more than 256 colours, a pixel holds an
             *         index @p pal does not have, or SDL refuses
             */
            SDLPP_EXPORT static expected <texture, std::string> create_indexed(
                const renderer& renderer,
                const surface& surface,
                palette_ref pal,
                texture_access access = texture_access::static_access);
#endif

            /**
             * @brief Create a texture from a surface
             *
             * An indexed surface needs a palette. An INDEX8 one without a colour key, on a
             * renderer that holds INDEX8 textures, gives an INDEX8 texture with a copy of the
             * palette taken now; any other indexed surface gives a texture of its colours.
             * create_indexed() shares the palette instead.
             * @param renderer Renderer to create texture for
             * @param surface Surface to create texture from
             * @return Expected containing new texture, or an error if the surface is indexed and
             *         has no palette, or SDL refuses
             */
            static expected <texture, std::string> create(
                const renderer& renderer,
                const surface& surface) {
                if (!renderer) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!surface) {
                    return make_unexpectedf("Invalid surface");
                }
                if (SDL_ISPIXELFORMAT_INDEXED(surface.get()->format) && !surface.has_palette()) {
                    return make_unexpectedf("An indexed surface without a palette makes a texture that cannot be "
                                            "drawn: give the surface its palette");
                }

                SDL_Texture* t = SDL_CreateTextureFromSurface(renderer.get(), surface.get());
                if (!t) {
                    return make_unexpectedf(get_error());
                }

                return texture(t);
            }

            class blend_mode_guard {
                private:
                    texture& t_;
                    blend_mode prev_mode_;
                public:
                    blend_mode_guard(texture& t, blend_mode mode) : t_(t) {
                        auto prev = t_.get_blend_mode();
                        prev_mode_ = prev ? *prev : blend_mode::none;
                        t_.set_blend_mode(mode);
                    }
                    ~blend_mode_guard() {
                        t_.set_blend_mode(prev_mode_);
                    }
                    blend_mode_guard(const blend_mode_guard&) = delete;
                    blend_mode_guard& operator=(const blend_mode_guard&) = delete;
                    blend_mode_guard(blend_mode_guard&&) = delete;
                    blend_mode_guard& operator=(blend_mode_guard&&) = delete;
            };

            class color_mod_guard {
                private:
                    texture& t_;
                    color prev_color_;
                public:
                    color_mod_guard(texture& t, const color& c) : t_(t) {
                        auto prev = t_.get_color_mod();
                        prev_color_ = prev ? *prev : color{255, 255, 255, 255};
                        t_.set_color_mod(c);
                    }
                    ~color_mod_guard() {
                        t_.set_color_mod(prev_color_);
                    }
                    color_mod_guard(const color_mod_guard&) = delete;
                    color_mod_guard& operator=(const color_mod_guard&) = delete;
                    color_mod_guard(color_mod_guard&&) = delete;
                    color_mod_guard& operator=(color_mod_guard&&) = delete;
            };

            class alpha_mod_guard {
                private:
                    texture& t_;
                    uint8_t prev_alpha_;
                public:
                    alpha_mod_guard(texture& t, uint8_t alpha) : t_(t) {
                        auto prev = t_.get_alpha_mod();
                        prev_alpha_ = prev ? *prev : 255;
                        t_.set_alpha_mod(alpha);
                    }
                    ~alpha_mod_guard() {
                        t_.set_alpha_mod(prev_alpha_);
                    }
                    alpha_mod_guard(const alpha_mod_guard&) = delete;
                    alpha_mod_guard& operator=(const alpha_mod_guard&) = delete;
                    alpha_mod_guard(alpha_mod_guard&&) = delete;
                    alpha_mod_guard& operator=(alpha_mod_guard&&) = delete;
            };

            class scale_mode_guard {
                private:
                    texture& t_;
                    scale_mode prev_mode_;
                public:
                    scale_mode_guard(texture& t, scale_mode mode) : t_(t) {
                        auto prev = t_.get_scale_mode();
                        prev_mode_ = prev ? *prev : scale_mode::linear;
                        t_.set_scale_mode(mode);
                    }
                    ~scale_mode_guard() {
                        t_.set_scale_mode(prev_mode_);
                    }
                    scale_mode_guard(const scale_mode_guard&) = delete;
                    scale_mode_guard& operator=(const scale_mode_guard&) = delete;
                    scale_mode_guard(scale_mode_guard&&) = delete;
                    scale_mode_guard& operator=(scale_mode_guard&&) = delete;
            };
    };

    // Now add texture-related methods to renderer
    inline expected <void, std::string> renderer::copy(const texture& texture) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }

        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }

        if (!SDL_RenderTexture(ptr.get(), texture.get(), nullptr, nullptr)) {
            return make_unexpectedf(get_error());
        }

        return {};
    }

    template<rect_param R1, rect_param R2>
    inline expected <void, std::string> renderer::copy(
        const texture& texture,
        const R1& src_rect,
        const R2& dst_rect) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }

        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }

        auto src_opt = detail::to_optional_sdl_frect(src_rect);
        auto dst_opt = detail::to_optional_sdl_frect(dst_rect);

        const SDL_FRect* src_ptr = src_opt ? &*src_opt : nullptr;
        const SDL_FRect* dst_ptr = dst_opt ? &*dst_opt : nullptr;

        if (!SDL_RenderTexture(ptr.get(), texture.get(), src_ptr, dst_ptr)) {
            return make_unexpectedf(get_error());
        }

        return {};
    }

    template<rect_param R1, rect_param R2, point_param P>
    inline expected <void, std::string> renderer::copy_ex(
        const texture& texture,
        const R1& src_rect,
        const R2& dst_rect,
        double angle,
        const P& center,
        flip_mode flip) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }

        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }

        auto src_opt = detail::to_optional_sdl_frect(src_rect);
        auto dst_opt = detail::to_optional_sdl_frect(dst_rect);
        auto cnt_opt = detail::to_optional_sdl_fpoint(center);

        const SDL_FRect* src_ptr = src_opt ? &*src_opt : nullptr;
        const SDL_FRect* dst_ptr = dst_opt ? &*dst_opt : nullptr;
        const SDL_FPoint* cnt_ptr = cnt_opt ? &*cnt_opt : nullptr;

        if (!SDL_RenderTextureRotated(ptr.get(), texture.get(),
                                      src_ptr, dst_ptr,
                                      angle, cnt_ptr,
                                      static_cast <SDL_FlipMode>(flip))) {
            return make_unexpectedf(get_error());
        }

        return {};
    }

    template<rect_param R1, rect_like R2>
    inline expected<void, std::string> renderer::copy_9grid_tiled(
        const texture& texture,
        const R1& src_rect,
        float left_width, float right_width,
        float top_height, float bottom_height,
        float scale,
        const R2& dst_rect,
        float tile_scale) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }

        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }

        auto src_opt = detail::to_optional_sdl_frect(src_rect);
        const SDL_FRect* src_ptr = src_opt ? &*src_opt : nullptr;

        SDL_FRect dst = detail::to_sdl_frect(dst_rect);

        if (!SDL_RenderTexture9GridTiled(ptr.get(), texture.get(),
                                         src_ptr,
                                         left_width, right_width,
                                         top_height, bottom_height,
                                         scale, &dst, tile_scale)) {
            return make_unexpectedf(get_error());
        }

        return {};
    }

    inline expected <void, std::string> renderer::render_geometry(
        const texture& texture, std::span <const vertex> vertices, std::span <const int> indices) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }
        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }
        return detail::render_geometry(ptr.get(), texture.get(), vertices, indices);
    }

    inline expected <void, std::string> renderer::render_geometry(
        const texture& texture, std::span <const vertex> vertices, std::span <const std::uint16_t> indices) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }
        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }
        return detail::render_geometry(ptr.get(), texture.get(), vertices, indices);
    }

    inline expected <void, std::string> renderer::render_geometry(
        const texture& texture, std::span <const vertex> vertices) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }
        if (!texture) {
            return make_unexpectedf("Invalid texture");
        }
        return detail::render_geometry_list(ptr.get(), texture.get(), vertices);
    }

    inline bool renderer::is_target(const texture& target) const {
        return ptr && SDL_GetRenderTarget(ptr.get()) == (target ? target.get() : nullptr);
    }

    inline expected <void, std::string> renderer::set_target(const texture& target) {
        if (!ptr) {
            return make_unexpectedf("Invalid renderer");
        }

        // nullptr means render to default target (window)
        SDL_Texture* tex_ptr = target ? target.get() : nullptr;

        if (!SDL_SetRenderTarget(ptr.get(), tex_ptr)) {
            return make_unexpectedf(get_error());
        }

        return {};
    }

    class renderer::target_guard {
        private:
            renderer* r_;
            SDL_Texture* prev_target_;
            bool restored_ = false;

            void restore_quietly() noexcept {
                if (!restored_ && r_ && *r_) {
                    SDL_SetRenderTarget(r_->get(), prev_target_);
                }
                restored_ = true;
            }
        public:
            /// Save the current target without taking ownership or changing it.
            /// The renderer and saved target must outlive the guard.
            explicit target_guard(renderer& r)
                : r_(&r), prev_target_(r ? SDL_GetRenderTarget(r.get()) : nullptr) {}

            target_guard(renderer& r, const texture& target) : target_guard(r) {
                r_->set_target(target);
            }
            ~target_guard() {
                restore_quietly();
            }

            /// Restore early with error reporting; retry in the destructor on failure.
            expected <void, std::string> restore() {
                if (restored_) return {};
                if (!r_ || !*r_) return make_unexpectedf("Invalid renderer");
                if (!SDL_SetRenderTarget(r_->get(), prev_target_)) {
                    return make_unexpectedf(get_error());
                }
                restored_ = true;
                return {};
            }

            /// Drop the duty to restore: the current target stays bound, and this guard
            /// restores nothing, now or when destroyed.
            void release() noexcept {
                restored_ = true;
            }

            /// Moving transfers the duty to restore; the moved-from guard restores nothing.
            target_guard(target_guard&& other) noexcept
                : r_(other.r_), prev_target_(other.prev_target_), restored_(other.restored_) {
                other.restored_ = true;
            }

            /// Restores this guard's saved target first, then takes over @p other's.
            target_guard& operator=(target_guard&& other) noexcept {
                if (this != &other) {
                    restore_quietly();
                    r_ = other.r_;
                    prev_target_ = other.prev_target_;
                    restored_ = other.restored_;
                    other.restored_ = true;
                }
                return *this;
            }

            target_guard(const target_guard&) = delete;
            target_guard& operator=(const target_guard&) = delete;
    };
} // namespace sdlpp

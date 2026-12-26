/**
 * @file index_table.cc
 * @brief index_table's makers.
 */

#include <sdlpp/video/index_table.hh>

#include "surface_pixels.hh"

#include <SDL3/SDL.h>

#include <algorithm>

namespace sdlpp {
    namespace {
        // A palette a table is made from: its colours, and how SDL matches a colour to them.
        struct table_palette {
            const SDL_Palette* palette;
            std::span <const SDL_Color> colors;
            const SDL_PixelFormatDetails* details;

            // The palette index nearest @p c, as drawing on an indexed surface matches it.
            [[nodiscard]] std::uint8_t nearest(const color& c) const {
                return static_cast <std::uint8_t>(SDL_MapRGBA(details, palette, c.r, c.g, c.b, c.a));
            }
        };

        // @p palette as a table is made from it, or why none can be: SDL's format details are
        // looked up here, as SDL frees them when it quits.
        [[nodiscard]] expected <table_palette, std::string> palette_of(const_palette_ref palette) {
            if (!palette) {
                return make_unexpectedf("Invalid palette");
            }
            if (palette.colors().size() > 256) {
                return make_unexpectedf("An index table is made from at most 256 colours, as an index holds 0 to 255");
            }
            const SDL_PixelFormatDetails* details = SDL_GetPixelFormatDetails(SDL_PIXELFORMAT_INDEX8);
            if (details == nullptr) {
                return make_unexpectedf(std::string(SDL_GetError()));
            }
            return table_palette{palette.get(), palette.colors(), details};
        }

        [[nodiscard]] color color_of(const SDL_Color& c) noexcept {
            return color{c.r, c.g, c.b, c.a};
        }

        // A table whose entries within the palette's @p count colours are @p f(source,
        // destination), the destination elsewhere.
        template <typename F>
        [[nodiscard]] index_table made(std::size_t count, F&& f) {
            index_table table;
            for (std::size_t s = 0; s < 256; ++s) {
                for (std::size_t d = 0; d < 256; ++d) {
                    const auto source = static_cast <std::uint8_t>(s);
                    const auto destination = static_cast <std::uint8_t>(d);
                    table.set(source, destination, s < count && d < count ? f(source, destination) : destination);
                }
            }
            return table;
        }
    }

    index_table::index_table()
        : entries_(256u * 256u) {
        for (std::size_t s = 0; s < 256; ++s) {
            std::fill_n(entries_.begin() + static_cast <std::ptrdiff_t>(s * 256u), 256, static_cast <std::uint8_t>(s));
        }
    }

    expected <index_table, std::string> index_table::translucent(const_palette_ref palette, std::uint8_t alpha) {
        auto from = palette_of(palette);
        if (!from) {
            return make_unexpectedf(from.error());
        }
        const std::span <const SDL_Color> c = from->colors;
        return made(c.size(), [&](std::uint8_t s, std::uint8_t d) {
            const detail::channels src{c[s].r, c[s].g, c[s].b, detail::mul_div_255(c[s].a, alpha)};
            const detail::channels dst{c[d].r, c[d].g, c[d].b, c[d].a};
            const detail::channels out = detail::blend_prepared <blend_mode::blend>(
                detail::prepare_source(src, blend_mode::blend), dst);
            return from->nearest(color{static_cast <std::uint8_t>(out.r), static_cast <std::uint8_t>(out.g),
                                       static_cast <std::uint8_t>(out.b), static_cast <std::uint8_t>(out.a)});
        });
    }

    expected <index_table, std::string> index_table::shade(const_palette_ref palette, const shade_function& f) {
        auto from = palette_of(palette);
        if (!from) {
            return make_unexpectedf(from.error());
        }
        const std::span <const SDL_Color> c = from->colors;
        // The source plays no part, so each destination's colour is worked out once.
        std::array <std::uint8_t, 256> shaded{};
        for (std::size_t d = 0; d < c.size(); ++d) {
            shaded[d] = from->nearest(f(color_of(c[d])));
        }
        return made(c.size(), [&](std::uint8_t, std::uint8_t d) { return shaded[d]; });
    }

    index_table index_table::recolor(const std::array <std::uint8_t, 256>& indices) {
        index_table table;
        for (std::size_t s = 0; s < 256; ++s) {
            std::fill_n(table.entries_.begin() + static_cast <std::ptrdiff_t>(s * 256u), 256, indices[s]);
        }
        return table;
    }

    expected <index_table, std::string> index_table::from_function(const_palette_ref palette,
                                                                    const blend_function& f) {
        auto from = palette_of(palette);
        if (!from) {
            return make_unexpectedf(from.error());
        }
        const std::span <const SDL_Color> c = from->colors;
        return made(c.size(), [&](std::uint8_t s, std::uint8_t d) {
            return from->nearest(f(color_of(c[s]), color_of(c[d])));
        });
    }
}

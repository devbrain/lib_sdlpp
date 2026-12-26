/**
 * @file surface_pixels.hh
 * @brief surface_renderer's pixel writer: one draw's access to a surface, set up once per draw.
 *
 * Internal. A draw names pixels -- single ones, runs along a row, or ones an edge covers in
 * part -- and the sink writes them in the surface's format, clipped and blended as SDL's
 * software renderer blends. The format is read once per draw, the surface locked once, the
 * draw colour mapped once, and the loop that blends a row chosen once for the format and
 * mode. On an indexed surface a colour is matched to the palette once and the match kept
 * between draws while the palette's colours stay. A draw that may name a pixel twice says
 * so, and its pixels are then merged and each written once whenever writing twice would
 * show (a translucent colour, an additive mode, a function, an index table).
 */
#pragma once

#include <sdlpp/detail/expected.hh>
#include <sdlpp/utility/geometry.hh>
#include <sdlpp/video/blend_mode.hh>
#include <sdlpp/video/color.hh>

#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_surface.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// The per-pixel kernels below run for every pixel drawn, inside loops chosen once per draw.
// They are inlined by force: left to the compiler's heuristics, which of them it inlines
// shifts with unrelated changes elsewhere in the file, and a kernel called out of line costs
// a third or more of a draw.
#if defined(_MSC_VER) && !defined(__clang__)
#define SDLPP_PIXEL_KERNEL __forceinline
#else
#define SDLPP_PIXEL_KERNEL __attribute__((always_inline)) inline
#endif

namespace sdlpp::detail {
    /// The pixels a draw may touch, both ends included: the clip rectangle within the surface.
    struct pixel_box {
        std::int64_t x0 = 0;
        std::int64_t y0 = 0;
        std::int64_t x1 = -1;
        std::int64_t y1 = -1;

        [[nodiscard]] bool empty() const noexcept {
            return x0 > x1 || y0 > y1;
        }

        [[nodiscard]] bool contains(std::int64_t x, std::int64_t y) const noexcept {
            return x >= x0 && x <= x1 && y >= y0 && y <= y1;
        }
    };

    /// The part of @p s that @p clip leaves, the whole surface without one; worked out in 64
    /// bits, so a rectangle reaching past INT_MAX is cut rather than wrapped.
    [[nodiscard]] inline pixel_box clip_box(const SDL_Surface* s, const std::optional <rect <int>>& clip) noexcept {
        if (s == nullptr || s->w <= 0 || s->h <= 0) {
            return {};
        }
        pixel_box box{0, 0, static_cast <std::int64_t>(s->w) - 1, static_cast <std::int64_t>(s->h) - 1};
        if (clip) {
            const std::int64_t w = clip->w;
            const std::int64_t h = clip->h;
            if (w <= 0 || h <= 0) {
                return {};
            }
            box.x0 = std::max <std::int64_t>(box.x0, clip->x);
            box.y0 = std::max <std::int64_t>(box.y0, clip->y);
            box.x1 = std::min(box.x1, clip->x + w - 1);
            box.y1 = std::min(box.y1, clip->y + h - 1);
            if (box.empty()) {
                return {};
            }
        }
        return box;
    }

    /// A run of pixels along row @c y, @c x0 to @c x1 included.
    struct pixel_run {
        std::int32_t y;
        std::int32_t x0;
        std::int32_t x1;
    };

    /// A pixel an edge covers in part: @c coverage from 0 to 1.
    struct pixel_cover {
        std::int32_t y;
        std::int32_t x;
        float coverage;
    };

    /// Colour channels, each 0 to 255, while a pixel is worked on.
    struct channels {
        std::uint32_t r;
        std::uint32_t g;
        std::uint32_t b;
        std::uint32_t a;

        bool operator==(const channels&) const = default;
    };

    /// @p x * @p y / 255 rounded down, exactly: SDL's software renderer's division.
    [[nodiscard]] SDLPP_PIXEL_KERNEL constexpr std::uint32_t mul_div_255(std::uint32_t x, std::uint32_t y) noexcept {
        std::uint32_t v = x * y + 1u;
        v += v >> 8;
        return v >> 8;
    }

    /// @p src as @p mode draws it: multiplied by its alpha for blend and add, as given for the
    /// other modes.
    [[nodiscard]] SDLPP_PIXEL_KERNEL constexpr channels prepare_source(channels src, blend_mode mode) noexcept {
        if ((mode == blend_mode::blend || mode == blend_mode::add) && src.a < 255u) {
            return {mul_div_255(src.r, src.a), mul_div_255(src.g, src.a), mul_div_255(src.b, src.a), src.a};
        }
        return src;
    }

    /// @p dst once @p src, as prepare_source made it, is drawn over it in mode @p M, as SDL's
    /// software renderer draws it: straight alpha, nothing more for the premultiplied modes;
    /// add, mod and mul leave the destination's alpha. An invalid mode leaves @p dst.
    template <blend_mode M>
    [[nodiscard]] SDLPP_PIXEL_KERNEL constexpr channels blend_prepared(channels src, channels dst) noexcept {
        constexpr auto clamp = [](std::uint32_t v) { return v > 255u ? 255u : v; };
        if constexpr (M == blend_mode::none) {
            return src;
        } else if constexpr (M == blend_mode::blend) {
            const std::uint32_t keep = 255u - src.a;
            return {mul_div_255(keep, dst.r) + src.r, mul_div_255(keep, dst.g) + src.g,
                    mul_div_255(keep, dst.b) + src.b, mul_div_255(keep, dst.a) + src.a};
        } else if constexpr (M == blend_mode::blend_premultiplied) {
            const std::uint32_t keep = 255u - src.a;
            return {clamp(mul_div_255(keep, dst.r) + src.r), clamp(mul_div_255(keep, dst.g) + src.g),
                    clamp(mul_div_255(keep, dst.b) + src.b), clamp(mul_div_255(keep, dst.a) + src.a)};
        } else if constexpr (M == blend_mode::add || M == blend_mode::add_premultiplied) {
            return {clamp(dst.r + src.r), clamp(dst.g + src.g), clamp(dst.b + src.b), dst.a};
        } else if constexpr (M == blend_mode::mod) {
            return {mul_div_255(src.r, dst.r), mul_div_255(src.g, dst.g), mul_div_255(src.b, dst.b), dst.a};
        } else if constexpr (M == blend_mode::mul) {
            const std::uint32_t keep = 255u - src.a;
            return {clamp(mul_div_255(src.r, dst.r) + mul_div_255(dst.r, keep)),
                    clamp(mul_div_255(src.g, dst.g) + mul_div_255(dst.g, keep)),
                    clamp(mul_div_255(src.b, dst.b) + mul_div_255(dst.b, keep)), dst.a};
        } else {
            return dst;
        }
    }

    /// Whether @p mode is one of the blend modes a draw can use: not invalid, nor a value that
    /// names no mode.
    [[nodiscard]] constexpr bool known_blend_mode(blend_mode mode) noexcept {
        switch (mode) {
            case blend_mode::none:
            case blend_mode::blend:
            case blend_mode::blend_premultiplied:
            case blend_mode::add:
            case blend_mode::add_premultiplied:
            case blend_mode::mod:
            case blend_mode::mul:
                return true;
            case blend_mode::invalid:
                break;
        }
        return false;
    }

    /// How pixels of one format are laid out in memory.
    enum class pixel_layout : std::uint8_t {
        packed8,        ///< An 8-bit value per pixel, channels by mask.
        packed16,       ///< A 16-bit value per pixel, channels by mask.
        packed32,       ///< A 32-bit value per pixel, channels by mask (10-bit channels included).
        packed32_bytes, ///< A 32-bit value per pixel, each channel a whole byte, alpha perhaps absent.
        bytes24,        ///< Three bytes per pixel: RGB24 or BGR24.
        index8,         ///< A palette index per byte.
        index_bits      ///< 1, 2 or 4 bits of palette index per pixel.
    };

    /// The palette index at column @p x of a row packed @p bits (1, 2 or 4) to a pixel, each
    /// byte's leftmost pixel in its high bits when @p msb_first.
    [[nodiscard]] inline unsigned packed_index(const std::uint8_t* row, std::int64_t x, std::uint8_t bits,
                                               bool msb_first) noexcept {
        const std::int64_t bit = x * bits;
        const auto shift = static_cast <unsigned>(msb_first ? 8 - bits - (bit % 8) : bit % 8);
        return (static_cast <unsigned>(row[bit / 8]) >> shift) & ((1u << bits) - 1u);
    }

    /// One channel of a packed format.
    struct packed_channel {
        std::uint32_t mask = 0;
        std::uint8_t shift = 0;
        std::uint8_t bits = 0;
    };

    /// How the pixels of one format are read and written. Made once per draw.
    class pixel_codec {
        public:
            /// The codec for @p s, or an error saying why its pixels cannot be drawn on.
            [[nodiscard]] static expected <pixel_codec, std::string> create(const SDL_Surface* s);

            [[nodiscard]] pixel_layout layout() const noexcept {
                return m_layout;
            }

            [[nodiscard]] bool indexed() const noexcept {
                return m_layout == pixel_layout::index8 || m_layout == pixel_layout::index_bits;
            }

            /// How many palette indices the format holds; meaningful when indexed().
            [[nodiscard]] std::uint32_t index_count() const noexcept {
                return 1u << m_index_bits;
            }

            /// The value @p c is stored as: the format's bits, or the nearest palette index.
            [[nodiscard]] std::uint32_t map(channels c) const noexcept;

            /// The colour a stored value stands for; alpha 255 where the format has none.
            [[nodiscard]] channels unmap(std::uint32_t value) const noexcept;

            /// The value stored at column @p x of @p row.
            [[nodiscard]] std::uint32_t load(const std::uint8_t* row, std::int64_t x) const noexcept;

            /// Store @p value at column @p x of @p row.
            void store(std::uint8_t* row, std::int64_t x, std::uint32_t value) const noexcept;

            /// Store @p value at columns @p x0 to @p x1 of @p row.
            void fill(std::uint8_t* row, std::int64_t x0, std::int64_t x1, std::uint32_t value) const noexcept;

            /// The surface's palette; null unless indexed().
            [[nodiscard]] const SDL_Palette* palette() const noexcept {
                return m_palette;
            }

            /// map(), unmap(), load() and store() for a layout() known when compiled, for the
            /// inner loops of surface_pixels.cc, where they are defined.
            template <pixel_layout L>
            [[nodiscard]] std::uint32_t map_as(channels c) const noexcept;
            template <pixel_layout L>
            [[nodiscard]] channels unmap_as(std::uint32_t value) const noexcept;
            template <pixel_layout L>
            [[nodiscard]] std::uint32_t load_as(const std::uint8_t* row, std::int64_t x) const noexcept;
            template <pixel_layout L>
            void store_as(std::uint8_t* row, std::int64_t x, std::uint32_t value) const noexcept;

        private:
            pixel_codec() = default;

            pixel_layout m_layout = pixel_layout::packed32;
            const SDL_PixelFormatDetails* m_details = nullptr;
            const SDL_Palette* m_palette = nullptr;
            packed_channel m_r;
            packed_channel m_g;
            packed_channel m_b;
            packed_channel m_a;
            bool m_ten_bit = false;
            std::uint8_t m_index_bits = 8;
            bool m_msb_first = true;
            std::uint8_t m_r_byte = 0;
            std::uint8_t m_g_byte = 1;
            std::uint8_t m_b_byte = 2;
    };

    /**
     * @brief The palette colours nearest the colours drawn on an indexed surface, kept between
     *        draws: finding one is a search through the palette, and the same colours come
     *        back draw after draw.
     *
     * What is kept holds while the palette holds the same colours; use() compares them on
     * every draw and forgets everything when they change.
     */
    class palette_memo {
        public:
            /// Keep what is known if @p palette holds the colours it held before, else forget it.
            void use(const SDL_Palette* palette);

            /// The index @p codec maps @p c to: the nearest palette colour, as SDL_MapRGBA finds it.
            [[nodiscard]] std::uint32_t nearest(const pixel_codec& codec, channels c);

            /// What each index becomes when @p src is drawn over it in @p mode, -1 where not yet
            /// known. The table holds until use() forgets or another source or mode is asked for.
            [[nodiscard]] std::array <std::int16_t, 256>& drawn_over(channels src, blend_mode mode);

        private:
            struct entry {
                std::uint32_t rgba = 0;
                std::int32_t index = -1; // -1: empty
            };

            std::vector <SDL_Color> m_colors;
            std::vector <entry> m_nearest; // by a hash of the colour, one colour a slot
            std::array <std::int16_t, 256> m_drawn{};
            channels m_drawn_src{};
            blend_mode m_drawn_mode = blend_mode::invalid; // invalid: no table
    };

    /// A colour for each pixel a draw meets, from its column, its row, the colour drawn and
    /// the colour the pixel holds.
    using pixel_function = std::function <color(int x, int y, const color& source, const color& destination)>;

    /**
     * @brief How one draw writes its pixels: the renderer's draw state, as the sink reads it.
     *
     * A source pixel -- the draw colour, or a colour of its own -- whose alpha is below 255
     * is skipped when @c alpha_test is on. Then @c function, when set, makes the colour
     * written from the source with its alpha scaled by @c alpha_mod; else on an indexed
     * surface @c table, when set, gives the index written from the source's own index if
     * it has one the surface holds, or else the palette index nearest its colour, alpha not
     * modded; else @c mode blends the source, its alpha modded. A draw @c index (indexed
     * surfaces only) is written as it is, or through @c table when one is set; the alpha
     * test, the alpha mod and the function play no part in it.
     */
    struct draw_state {
        color source{255, 255, 255, 255};
        blend_mode mode = blend_mode::none;
        bool alpha_test = false;
        std::uint8_t alpha_mod = 255;
        const pixel_function* function = nullptr; ///< Null or a function that is set.
        std::int32_t index = -1;                  ///< The index drawn, -1 to draw the colour.
        const std::uint8_t* table = nullptr;      ///< 256 by 256: entry source * 256 + destination.
    };

    /// What a renderer keeps between draws, so drawing allocates nothing once warm.
    struct pixel_scratch {
        std::vector <pixel_run> runs;
        std::vector <pixel_cover> covers;
        palette_memo palette;
    };

    /**
     * @brief One draw's access to a surface's pixels: locked, clipped to its box, writing the
     *        draw colour in the draw blend mode, as SDL's software renderer would write it,
     *        or as the rest of the draw state says.
     *
     * Pixels outside the box are dropped, so a draw may name any 64-bit position. A draw
     * that may name a pixel more than once says so (@p may_repeat); when writing a pixel
     * twice would change it again, its runs are kept and merged at finish() and each pixel
     * written once. Pixels an edge covers in part are always merged, keeping the largest
     * coverage, and take what the draw mode draws (blend when the mode is none), mixed with
     * what they held by that coverage; a function is given the colour with its alpha scaled
     * by the coverage, and indices, which do not mix, are written where an edge covers at
     * least half the pixel.
     */
    class pixel_sink {
        public:
            /// A sink on @p s, whose pixels @p codec reads and writes as @p state says. An
            /// index in @p state is one an indexed surface's format holds; a table's entries
            /// are too.
            pixel_sink(SDL_Surface* s, const pixel_codec& codec, const pixel_box& box, const draw_state& state,
                       pixel_scratch& scratch, bool may_repeat);
            ~pixel_sink();

            pixel_sink(const pixel_sink&) = delete;
            pixel_sink& operator=(const pixel_sink&) = delete;
            pixel_sink(pixel_sink&&) = delete;
            pixel_sink& operator=(pixel_sink&&) = delete;

            /// Whether the surface's pixels can be written.
            [[nodiscard]] bool ready() const noexcept {
                return m_error.empty();
            }

            /// Why the sink is not ready.
            [[nodiscard]] const std::string& error() const noexcept {
                return m_error;
            }

            [[nodiscard]] const pixel_box& box() const noexcept {
                return m_box;
            }

            /// The pixel at @p x, @p y.
            void plot(std::int64_t x, std::int64_t y);

            /// The pixels of row @p y from @p x0 to @p x1, both included.
            void span(std::int64_t y, std::int64_t x0, std::int64_t x1);

            /// The pixel at @p x, @p y, covered by @p coverage (0 to 1) of an edge.
            void cover(std::int64_t x, std::int64_t y, float coverage);

            /// The pixel at @p x, @p y in a colour of its own, in the draw mode. The draw names
            /// each such pixel once.
            void plot_color(std::int64_t x, std::int64_t y, color c);

            /// plot_color() for a pixel of an indexed source, which an index table looks up by
            /// @p index rather than by its colour's nearest palette index.
            void plot_indexed(std::int64_t x, std::int64_t y, color c, std::uint8_t index);

            /// Write what was kept for merging. Called once, at the end of the draw.
            void finish();

        private:
            [[nodiscard]] std::uint8_t* row(std::int64_t y) const noexcept {
                return m_pixels + y * m_pitch;
            }

            // Blends the draw colour over columns x0 to x1 of a row.
            using run_writer = void (pixel_sink::*)(std::uint8_t*, std::int64_t, std::int64_t);
            // Draws a colour of its own over one pixel.
            using color_writer = void (pixel_sink::*)(std::uint8_t*, std::int64_t, channels);

            template <pixel_layout L, blend_mode M>
            void blend_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1);
            template <pixel_layout L>
            void store_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1);
            template <pixel_layout L>
            void table_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1);
            void function_writer(std::uint8_t* r, std::int64_t x0, std::int64_t x1);
            void skip_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1);
            template <pixel_layout L, blend_mode M>
            void put_color(std::uint8_t* r, std::int64_t x, channels src);
            template <pixel_layout L>
            [[nodiscard]] static run_writer run_writer_for(blend_mode mode) noexcept;
            template <pixel_layout L>
            [[nodiscard]] static color_writer color_writer_for(blend_mode mode) noexcept;

            void write_run(std::int64_t y, std::int64_t x0, std::int64_t x1);
            void write_one(std::uint8_t* r, std::int64_t x);
            void write_covered(std::int64_t x, std::int64_t y, float coverage);
            // The function's colour for columns x0 to x1 of row y, src drawn.
            void function_run(std::int64_t y, std::int64_t x0, std::int64_t x1, channels src);
            // A pixel of a colour of its own, through the alpha test, the alpha mod, the
            // function or the table; index is its own index, -1 for none.
            void plot_through_modes(std::int64_t x, std::int64_t y, channels c, std::int32_t index);
            [[nodiscard]] channels alpha_modded(channels c) const noexcept;

            SDL_Surface* m_surface;
            pixel_box m_box;
            pixel_scratch& m_scratch;
            const pixel_codec& m_codec;
            std::string m_error;
            bool m_locked = false;
            std::uint8_t* m_pixels = nullptr;
            std::int64_t m_pitch = 0;
            channels m_src{};          // the draw colour, its alpha modded
            channels m_prepared{};     // m_src as the mode draws it
            blend_mode m_mode = blend_mode::none;
            bool m_alpha_test = false;
            std::uint8_t m_alpha_mod = 255;
            const pixel_function* m_function = nullptr;
            const std::uint8_t* m_table = nullptr;
            const std::uint8_t* m_table_row = nullptr; // the table's row for the draw's own source
            bool m_skip = false;       // the alpha test refuses the draw colour: its shapes draw nothing
            bool m_by_function = false; // the function makes the colour of the draw colour's pixels
            bool m_plain = true;       // no alpha test, alpha mod, function or table for colours of their own
            bool m_exact = false;      // the draw writes indices, which do not mix
            bool m_store = true;       // writing is a plain store of m_value, which m_run makes
            bool m_merge = false;      // runs are kept for finish()
            std::uint32_t m_value = 0; // the draw colour as stored
            run_writer m_run = nullptr;
            color_writer m_put = nullptr;         // in the draw mode; set when first needed
            color_writer m_put_covered = nullptr; // in the draw mode, blend for none; set when first needed
            // Indexed surfaces, blended: what each index becomes under the draw colour.
            std::array <std::int16_t, 256>* m_drawn = nullptr;
    };
}

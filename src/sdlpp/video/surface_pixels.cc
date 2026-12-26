/**
 * @file surface_pixels.cc
 * @brief surface_renderer's pixel writer.
 */

#include "surface_pixels.hh"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sdlpp::detail {
    namespace {
        // A channel of @p bits widened to 8 by repeating its bits, as SDL widens it.
        [[nodiscard]] SDLPP_PIXEL_KERNEL std::uint32_t widen(std::uint32_t v, std::uint8_t bits) noexcept {
            if (bits == 0) {
                return 255u;
            }
            if (bits >= 8) {
                return (v >> (bits - 8u)) & 0xFFu;
            }
            std::uint32_t out = 0;
            unsigned filled = 0;
            while (filled < 8u) {
                out = (out << bits) | v;
                filled += bits;
            }
            return (out >> (filled - 8u)) & 0xFFu;
        }

        [[nodiscard]] SDLPP_PIXEL_KERNEL std::uint32_t read_channel(std::uint32_t value,
                                                                    const packed_channel& c) noexcept {
            return widen((value & c.mask) >> c.shift, c.bits);
        }

        // An 8-bit channel stored in @p c's bits, as SDL_MapRGBA stores it: its top bits, or for
        // a 10-bit channel the nearest of its 1024 levels.
        [[nodiscard]] SDLPP_PIXEL_KERNEL std::uint32_t write_channel(std::uint32_t v, const packed_channel& c,
                                                                     bool ten_bit) noexcept {
            if (c.bits == 0) {
                return 0;
            }
            std::uint32_t stored;
            if (ten_bit && c.bits == 10) {
                stored = (v * 1023u + 127u) / 255u; // the nearest of 1024 levels, as SDL's table
            } else {
                stored = v >> (8u - c.bits);
            }
            return (stored << c.shift) & c.mask;
        }

        [[nodiscard]] packed_channel channel_of(std::uint32_t mask, std::uint8_t shift, std::uint8_t bits) noexcept {
            return {mask, shift, bits};
        }
    }

    // --- pixel_codec ---

    expected <pixel_codec, std::string> pixel_codec::create(const SDL_Surface* s) {
        if (s == nullptr) {
            return make_unexpectedf("Invalid surface");
        }
        const SDL_PixelFormat format = s->format;
        if (SDL_ISPIXELFORMAT_FOURCC(format) || SDL_ISPIXELFORMAT_FLOAT(format)) {
            return make_unexpectedf(std::string("Drawing on ") + SDL_GetPixelFormatName(format)
                                    + " surfaces is not supported");
        }
        const SDL_PixelFormatDetails* details = SDL_GetPixelFormatDetails(format);
        if (details == nullptr) {
            return make_unexpectedf(std::string(SDL_GetError()));
        }
        pixel_codec codec;
        codec.m_details = details;
        if (SDL_ISPIXELFORMAT_INDEXED(format)) {
            codec.m_palette = SDL_GetSurfacePalette(const_cast <SDL_Surface*>(s));
            if (codec.m_palette == nullptr) {
                return make_unexpectedf("An indexed surface without a palette cannot be drawn on");
            }
            codec.m_index_bits = details->bits_per_pixel;
            if (codec.m_index_bits == 8) {
                codec.m_layout = pixel_layout::index8;
            } else if (codec.m_index_bits == 1 || codec.m_index_bits == 2 || codec.m_index_bits == 4) {
                codec.m_layout = pixel_layout::index_bits;
                codec.m_msb_first = SDL_PIXELORDER(format) != SDL_BITMAPORDER_4321;
            } else {
                return make_unexpectedf(std::string("Drawing on ") + SDL_GetPixelFormatName(format)
                                        + " surfaces is not supported");
            }
            return codec;
        }
        codec.m_r = channel_of(details->Rmask, details->Rshift, details->Rbits);
        codec.m_g = channel_of(details->Gmask, details->Gshift, details->Gbits);
        codec.m_b = channel_of(details->Bmask, details->Bshift, details->Bbits);
        codec.m_a = channel_of(details->Amask, details->Ashift, details->Abits);
        codec.m_ten_bit = SDL_ISPIXELFORMAT_10BIT(format);
        switch (details->bytes_per_pixel) {
            case 1:
                codec.m_layout = pixel_layout::packed8;
                break;
            case 2:
                codec.m_layout = pixel_layout::packed16;
                break;
            case 4: {
                const bool bytes = !codec.m_ten_bit && codec.m_r.bits == 8 && codec.m_g.bits == 8
                                   && codec.m_b.bits == 8 && (codec.m_a.bits == 0 || codec.m_a.bits == 8);
                codec.m_layout = bytes ? pixel_layout::packed32_bytes : pixel_layout::packed32;
                break;
            }
            case 3:
                codec.m_layout = pixel_layout::bytes24;
                if (format == SDL_PIXELFORMAT_RGB24) {
                    codec.m_r_byte = 0;
                    codec.m_g_byte = 1;
                    codec.m_b_byte = 2;
                } else if (format == SDL_PIXELFORMAT_BGR24) {
                    codec.m_r_byte = 2;
                    codec.m_g_byte = 1;
                    codec.m_b_byte = 0;
                } else {
                    return make_unexpectedf(std::string("Drawing on ") + SDL_GetPixelFormatName(format)
                                            + " surfaces is not supported");
                }
                break;
            default:
                return make_unexpectedf(std::string("Drawing on ") + SDL_GetPixelFormatName(format)
                                        + " surfaces is not supported");
        }
        return codec;
    }

    template <pixel_layout L>
    SDLPP_PIXEL_KERNEL std::uint32_t pixel_codec::map_as(channels c) const noexcept {
        if constexpr (L == pixel_layout::index8 || L == pixel_layout::index_bits) {
            return SDL_MapRGBA(m_details, m_palette, static_cast <Uint8>(c.r), static_cast <Uint8>(c.g),
                               static_cast <Uint8>(c.b), static_cast <Uint8>(c.a));
        } else if constexpr (L == pixel_layout::bytes24) {
            return (c.r << (8u * m_r_byte)) | (c.g << (8u * m_g_byte)) | (c.b << (8u * m_b_byte));
        } else if constexpr (L == pixel_layout::packed32_bytes) {
            return (c.r << m_r.shift) | (c.g << m_g.shift) | (c.b << m_b.shift) | ((c.a << m_a.shift) & m_a.mask);
        } else {
            return write_channel(c.r, m_r, m_ten_bit) | write_channel(c.g, m_g, m_ten_bit)
                   | write_channel(c.b, m_b, m_ten_bit) | write_channel(c.a, m_a, false);
        }
    }

    template <pixel_layout L>
    SDLPP_PIXEL_KERNEL channels pixel_codec::unmap_as(std::uint32_t value) const noexcept {
        if constexpr (L == pixel_layout::index8 || L == pixel_layout::index_bits) {
            if (value < static_cast <std::uint32_t>(m_palette->ncolors)) {
                const SDL_Color& p = m_palette->colors[value];
                return {p.r, p.g, p.b, p.a};
            }
            return {0, 0, 0, 0};
        } else if constexpr (L == pixel_layout::bytes24) {
            return {(value >> (8u * m_r_byte)) & 0xFFu, (value >> (8u * m_g_byte)) & 0xFFu,
                    (value >> (8u * m_b_byte)) & 0xFFu, 255u};
        } else if constexpr (L == pixel_layout::packed32_bytes) {
            return {(value >> m_r.shift) & 0xFFu, (value >> m_g.shift) & 0xFFu, (value >> m_b.shift) & 0xFFu,
                    m_a.bits == 0 ? 255u : (value >> m_a.shift) & 0xFFu};
        } else {
            if (m_ten_bit) {
                return {((value & m_r.mask) >> m_r.shift) >> 2u, ((value & m_g.mask) >> m_g.shift) >> 2u,
                        ((value & m_b.mask) >> m_b.shift) >> 2u, read_channel(value, m_a)};
            }
            return {read_channel(value, m_r), read_channel(value, m_g), read_channel(value, m_b),
                    read_channel(value, m_a)};
        }
    }

    template <pixel_layout L>
    SDLPP_PIXEL_KERNEL std::uint32_t pixel_codec::load_as(const std::uint8_t* row, std::int64_t x) const noexcept {
        if constexpr (L == pixel_layout::packed32 || L == pixel_layout::packed32_bytes) {
            std::uint32_t v;
            std::memcpy(&v, row + x * 4, 4);
            return v;
        } else if constexpr (L == pixel_layout::packed16) {
            std::uint16_t v;
            std::memcpy(&v, row + x * 2, 2);
            return v;
        } else if constexpr (L == pixel_layout::packed8) {
            return row[x];
        } else if constexpr (L == pixel_layout::bytes24) {
            const std::uint8_t* p = row + x * 3;
            return static_cast <std::uint32_t>(p[0]) | (static_cast <std::uint32_t>(p[1]) << 8u)
                   | (static_cast <std::uint32_t>(p[2]) << 16u);
        } else if constexpr (L == pixel_layout::index8) {
            return row[x];
        } else {
            const std::int64_t bit = x * m_index_bits;
            const auto shift = static_cast <unsigned>(m_msb_first ? 8 - m_index_bits - (bit % 8) : bit % 8);
            const unsigned mask = (1u << m_index_bits) - 1u;
            return (static_cast <unsigned>(row[bit / 8]) >> shift) & mask;
        }
    }

    template <pixel_layout L>
    SDLPP_PIXEL_KERNEL void pixel_codec::store_as(std::uint8_t* row, std::int64_t x,
                                                  std::uint32_t value) const noexcept {
        if constexpr (L == pixel_layout::packed32 || L == pixel_layout::packed32_bytes) {
            std::memcpy(row + x * 4, &value, 4);
        } else if constexpr (L == pixel_layout::packed16) {
            const auto v = static_cast <std::uint16_t>(value);
            std::memcpy(row + x * 2, &v, 2);
        } else if constexpr (L == pixel_layout::packed8) {
            row[x] = static_cast <std::uint8_t>(value);
        } else if constexpr (L == pixel_layout::bytes24) {
            std::uint8_t* p = row + x * 3;
            p[0] = static_cast <std::uint8_t>(value);
            p[1] = static_cast <std::uint8_t>(value >> 8u);
            p[2] = static_cast <std::uint8_t>(value >> 16u);
        } else if constexpr (L == pixel_layout::index8) {
            row[x] = static_cast <std::uint8_t>(value);
        } else {
            const std::int64_t bit = x * m_index_bits;
            const auto shift = static_cast <unsigned>(m_msb_first ? 8 - m_index_bits - (bit % 8) : bit % 8);
            const unsigned mask = ((1u << m_index_bits) - 1u) << shift;
            std::uint8_t& byte = row[bit / 8];
            byte = static_cast <std::uint8_t>((byte & ~mask) | ((value << shift) & mask));
        }
    }

    namespace {
        // Calls @p f with the layout @p l as a template argument.
        template <typename F>
        decltype(auto) with_layout(pixel_layout l, F&& f) {
            switch (l) {
                case pixel_layout::packed8:
                    return f.template operator()<pixel_layout::packed8>();
                case pixel_layout::packed16:
                    return f.template operator()<pixel_layout::packed16>();
                case pixel_layout::packed32:
                    return f.template operator()<pixel_layout::packed32>();
                case pixel_layout::packed32_bytes:
                    return f.template operator()<pixel_layout::packed32_bytes>();
                case pixel_layout::bytes24:
                    return f.template operator()<pixel_layout::bytes24>();
                case pixel_layout::index8:
                    return f.template operator()<pixel_layout::index8>();
                case pixel_layout::index_bits:
                    break;
            }
            return f.template operator()<pixel_layout::index_bits>();
        }

        // Calls @p f with the mode @p m as a template argument; invalid as itself.
        template <typename F>
        decltype(auto) with_mode(blend_mode m, F&& f) {
            switch (m) {
                case blend_mode::none:
                    return f.template operator()<blend_mode::none>();
                case blend_mode::blend:
                    return f.template operator()<blend_mode::blend>();
                case blend_mode::blend_premultiplied:
                    return f.template operator()<blend_mode::blend_premultiplied>();
                case blend_mode::add:
                    return f.template operator()<blend_mode::add>();
                case blend_mode::add_premultiplied:
                    return f.template operator()<blend_mode::add_premultiplied>();
                case blend_mode::mod:
                    return f.template operator()<blend_mode::mod>();
                case blend_mode::mul:
                    return f.template operator()<blend_mode::mul>();
                case blend_mode::invalid:
                    break;
            }
            return f.template operator()<blend_mode::invalid>();
        }
    }

    std::uint32_t pixel_codec::map(channels c) const noexcept {
        return with_layout(m_layout, [&]<pixel_layout L>() { return map_as <L>(c); });
    }

    channels pixel_codec::unmap(std::uint32_t value) const noexcept {
        return with_layout(m_layout, [&]<pixel_layout L>() { return unmap_as <L>(value); });
    }

    std::uint32_t pixel_codec::load(const std::uint8_t* row, std::int64_t x) const noexcept {
        return with_layout(m_layout, [&]<pixel_layout L>() { return load_as <L>(row, x); });
    }

    void pixel_codec::store(std::uint8_t* row, std::int64_t x, std::uint32_t value) const noexcept {
        with_layout(m_layout, [&]<pixel_layout L>() { store_as <L>(row, x, value); });
    }

    void pixel_codec::fill(std::uint8_t* row, std::int64_t x0, std::int64_t x1, std::uint32_t value) const noexcept {
        switch (m_layout) {
            case pixel_layout::packed32:
            case pixel_layout::packed32_bytes: {
                std::uint8_t* p = row + x0 * 4;
                for (std::int64_t x = x0; x <= x1; ++x, p += 4) {
                    std::memcpy(p, &value, 4);
                }
                return;
            }
            case pixel_layout::packed16: {
                const auto v = static_cast <std::uint16_t>(value);
                std::uint8_t* p = row + x0 * 2;
                for (std::int64_t x = x0; x <= x1; ++x, p += 2) {
                    std::memcpy(p, &v, 2);
                }
                return;
            }
            case pixel_layout::packed8:
            case pixel_layout::index8:
                std::memset(row + x0, static_cast <int>(value & 0xFFu), static_cast <std::size_t>(x1 - x0 + 1));
                return;
            case pixel_layout::bytes24: {
                std::uint8_t* p = row + x0 * 3;
                const auto b0 = static_cast <std::uint8_t>(value);
                const auto b1 = static_cast <std::uint8_t>(value >> 8u);
                const auto b2 = static_cast <std::uint8_t>(value >> 16u);
                for (std::int64_t x = x0; x <= x1; ++x, p += 3) {
                    p[0] = b0;
                    p[1] = b1;
                    p[2] = b2;
                }
                return;
            }
            case pixel_layout::index_bits:
                break;
        }
        for (std::int64_t x = x0; x <= x1; ++x) {
            store_as <pixel_layout::index_bits>(row, x, value);
        }
    }

    // --- palette_memo ---

    void palette_memo::use(const SDL_Palette* palette) {
        const auto n = palette != nullptr && palette->ncolors > 0 ? static_cast <std::size_t>(palette->ncolors) : 0u;
        const bool same = m_colors.size() == n
                          && (n == 0 || std::memcmp(m_colors.data(), palette->colors, n * sizeof(SDL_Color)) == 0);
        if (same) {
            return;
        }
        if (n == 0) {
            m_colors.clear();
        } else {
            m_colors.assign(palette->colors, palette->colors + n);
        }
        std::fill(m_nearest.begin(), m_nearest.end(), entry{});
        m_drawn_mode = blend_mode::invalid;
    }

    std::uint32_t palette_memo::nearest(const pixel_codec& codec, channels c) {
        constexpr std::size_t slots = 4096;
        if (m_nearest.empty()) {
            m_nearest.resize(slots);
        }
        const std::uint32_t rgba = c.r | (c.g << 8u) | (c.b << 16u) | (c.a << 24u);
        entry& e = m_nearest[(rgba * 2654435761u) >> 20u];
        if (e.index < 0 || e.rgba != rgba) {
            e = {rgba, static_cast <std::int32_t>(codec.map(c))};
        }
        return static_cast <std::uint32_t>(e.index);
    }

    std::array <std::int16_t, 256>& palette_memo::drawn_over(channels src, blend_mode mode) {
        if (m_drawn_mode != mode || !(m_drawn_src == src)) {
            m_drawn.fill(-1);
            m_drawn_src = src;
            m_drawn_mode = mode;
        }
        return m_drawn;
    }

    // --- pixel_sink ---

    template <pixel_layout L, blend_mode M>
    void pixel_sink::blend_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1) {
        if constexpr (L == pixel_layout::index8 || L == pixel_layout::index_bits) {
            // The draw colour and mode are the draw's, so what an index becomes is worked out
            // once per index.
            std::array <std::int16_t, 256>& drawn = *m_drawn;
            for (std::int64_t x = x0; x <= x1; ++x) {
                const std::uint32_t index = m_codec.load_as <L>(r, x);
                std::int16_t& to = drawn[index];
                if (to < 0) {
                    to = static_cast <std::int16_t>(
                        m_scratch.palette.nearest(m_codec,
                                                  blend_prepared <M>(m_prepared, m_codec.unmap_as <L>(index))));
                }
                m_codec.store_as <L>(r, x, static_cast <std::uint32_t>(to));
            }
        } else {
            for (std::int64_t x = x0; x <= x1; ++x) {
                const channels dst = m_codec.unmap_as <L>(m_codec.load_as <L>(r, x));
                m_codec.store_as <L>(r, x, m_codec.map_as <L>(blend_prepared <M>(m_prepared, dst)));
            }
        }
    }

    template <pixel_layout L>
    void pixel_sink::store_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1) {
        if (x0 == x1) {
            m_codec.store_as <L>(r, x0, m_value);
        } else {
            m_codec.fill(r, x0, x1, m_value);
        }
    }

    template <pixel_layout L>
    void pixel_sink::table_run(std::uint8_t* r, std::int64_t x0, std::int64_t x1) {
        if constexpr (L == pixel_layout::index8 || L == pixel_layout::index_bits) {
            const std::uint8_t* to = m_table_row;
            for (std::int64_t x = x0; x <= x1; ++x) {
                m_codec.store_as <L>(r, x, to[m_codec.load_as <L>(r, x)]);
            }
        }
    }

    template <pixel_layout L, blend_mode M>
    void pixel_sink::put_color(std::uint8_t* r, std::int64_t x, channels src) {
        channels out = src;
        if constexpr (M != blend_mode::none) {
            out = blend_prepared <M>(prepare_source(src, M), m_codec.unmap_as <L>(m_codec.load_as <L>(r, x)));
        }
        if constexpr (L == pixel_layout::index8 || L == pixel_layout::index_bits) {
            m_codec.store_as <L>(r, x, m_scratch.palette.nearest(m_codec, out));
        } else {
            m_codec.store_as <L>(r, x, m_codec.map_as <L>(out));
        }
    }

    template <pixel_layout L>
    pixel_sink::run_writer pixel_sink::run_writer_for(blend_mode mode) noexcept {
        return with_mode(mode, []<blend_mode M>() -> run_writer { return &pixel_sink::blend_run <L, M>; });
    }

    template <pixel_layout L>
    pixel_sink::color_writer pixel_sink::color_writer_for(blend_mode mode) noexcept {
        return with_mode(mode, []<blend_mode M>() -> color_writer { return &pixel_sink::put_color <L, M>; });
    }

    pixel_sink::pixel_sink(SDL_Surface* s, const pixel_codec& codec, const pixel_box& box, const draw_state& state,
                           pixel_scratch& scratch, bool may_repeat)
        : m_surface(s), m_box(box), m_scratch(scratch), m_codec(codec) {
        if (SDL_MUSTLOCK(s)) {
            if (!SDL_LockSurface(s)) {
                m_error = std::string(SDL_GetError());
                return;
            }
            m_locked = true;
        }
        if (s->pixels == nullptr) {
            m_error = "The surface has no pixels";
            return;
        }
        m_pixels = static_cast <std::uint8_t*>(s->pixels);
        m_pitch = s->pitch;
        m_mode = state.mode;
        m_alpha_test = state.alpha_test;
        m_alpha_mod = state.alpha_mod;
        m_function = state.function;
        m_table = state.table;
        const channels drawn{state.source.r, state.source.g, state.source.b, state.source.a};
        m_src = alpha_modded(drawn);
        m_prepared = prepare_source(m_src, m_mode);
        m_scratch.runs.clear();
        m_scratch.covers.clear();
        if (m_codec.indexed()) {
            m_scratch.palette.use(m_codec.palette());
        }
        // A pixel the draw replaces whatever it held is written by a plain store, any number
        // of times; any other is merged first if the draw may name it twice.
        if (state.index >= 0) {
            m_exact = true;
            const auto index = static_cast <std::uint32_t>(state.index);
            if (m_table != nullptr) {
                m_table_row = m_table + index * 256u;
                m_store = false;
            } else {
                m_value = index;
            }
        } else if (m_alpha_test && drawn.a < 255u) {
            m_skip = true;
            m_store = false;
            m_run = &pixel_sink::skip_run;
        } else if (m_function != nullptr) {
            m_by_function = true;
            m_store = false;
            m_run = &pixel_sink::function_writer;
        } else if (m_table != nullptr) {
            m_exact = true;
            m_table_row = m_table + m_scratch.palette.nearest(m_codec, drawn) * 256u;
            m_store = false;
        } else {
            const bool opaque_over = (m_mode == blend_mode::blend || m_mode == blend_mode::blend_premultiplied)
                                     && m_src.a == 255u;
            m_store = m_mode == blend_mode::none || opaque_over;
            if (m_codec.indexed()) {
                m_value = m_scratch.palette.nearest(m_codec, m_src);
                if (!m_store) {
                    m_drawn = &m_scratch.palette.drawn_over(m_src, m_mode);
                }
            } else {
                m_value = m_codec.map(m_src);
            }
            if (!m_store) {
                m_run = with_layout(m_codec.layout(), [&]<pixel_layout L>() { return run_writer_for <L>(m_mode); });
            }
        }
        if (m_table_row != nullptr) {
            m_run = with_layout(m_codec.layout(), [&]<pixel_layout L>() -> run_writer {
                return &pixel_sink::table_run <L>;
            });
        }
        if (m_store) {
            // In the order of pixel_layout: a lookup, as most draws are this.
            static constexpr std::array <run_writer, 7> stores{
                &pixel_sink::store_run <pixel_layout::packed8>, &pixel_sink::store_run <pixel_layout::packed16>,
                &pixel_sink::store_run <pixel_layout::packed32>, &pixel_sink::store_run <pixel_layout::packed32_bytes>,
                &pixel_sink::store_run <pixel_layout::bytes24>, &pixel_sink::store_run <pixel_layout::index8>,
                &pixel_sink::store_run <pixel_layout::index_bits>};
            static_assert(static_cast <std::size_t>(pixel_layout::index_bits) + 1 == stores.size());
            m_run = stores[static_cast <std::size_t>(m_codec.layout())];
        }
        m_merge = may_repeat && !m_store && !m_skip;
        m_plain = !m_alpha_test && m_alpha_mod == 255u && m_function == nullptr && m_table == nullptr;
    }

    pixel_sink::~pixel_sink() {
        if (m_locked) {
            SDL_UnlockSurface(m_surface);
        }
    }

    void pixel_sink::plot(std::int64_t x, std::int64_t y) {
        if (!m_box.contains(x, y)) {
            return;
        }
        if (m_merge) {
            const auto yi = static_cast <std::int32_t>(y);
            const auto xi = static_cast <std::int32_t>(x);
            auto& runs = m_scratch.runs;
            if (!runs.empty() && runs.back().y == yi) {
                pixel_run& last = runs.back();
                if (xi == last.x1 + 1) {
                    last.x1 = xi;
                    return;
                }
                if (xi == last.x0 - 1) {
                    last.x0 = xi;
                    return;
                }
            }
            runs.push_back({yi, xi, xi});
            return;
        }
        write_one(row(y), x);
    }

    void pixel_sink::span(std::int64_t y, std::int64_t x0, std::int64_t x1) {
        if (y < m_box.y0 || y > m_box.y1) {
            return;
        }
        x0 = std::max(x0, m_box.x0);
        x1 = std::min(x1, m_box.x1);
        if (x0 > x1) {
            return;
        }
        if (m_merge) {
            m_scratch.runs.push_back({static_cast <std::int32_t>(y), static_cast <std::int32_t>(x0),
                                      static_cast <std::int32_t>(x1)});
            return;
        }
        write_run(y, x0, x1);
    }

    void pixel_sink::cover(std::int64_t x, std::int64_t y, float coverage) {
        if (m_skip || !m_box.contains(x, y) || !(coverage > 0.0f)) {
            return;
        }
        m_scratch.covers.push_back({static_cast <std::int32_t>(y), static_cast <std::int32_t>(x),
                                    std::min(coverage, 1.0f)});
    }

    void pixel_sink::plot_color(std::int64_t x, std::int64_t y, color c) {
        if (!m_box.contains(x, y)) {
            return;
        }
        if (m_put == nullptr) {
            m_put = with_layout(m_codec.layout(), [&]<pixel_layout L>() { return color_writer_for <L>(m_mode); });
        }
        if (m_plain) {
            (this->*m_put)(row(y), x, {c.r, c.g, c.b, c.a});
            return;
        }
        plot_through_modes(x, y, {c.r, c.g, c.b, c.a}, -1);
    }

    void pixel_sink::plot_indexed(std::int64_t x, std::int64_t y, color c, std::uint8_t index) {
        if (!m_box.contains(x, y)) {
            return;
        }
        if (m_put == nullptr) {
            m_put = with_layout(m_codec.layout(), [&]<pixel_layout L>() { return color_writer_for <L>(m_mode); });
        }
        if (m_plain) {
            (this->*m_put)(row(y), x, {c.r, c.g, c.b, c.a});
            return;
        }
        plot_through_modes(x, y, {c.r, c.g, c.b, c.a}, index);
    }

    void pixel_sink::plot_through_modes(std::int64_t x, std::int64_t y, channels c, std::int32_t index) {
        if (m_alpha_test && c.a < 255u) {
            return;
        }
        if (m_function != nullptr) {
            function_run(y, x, x, alpha_modded(c));
            return;
        }
        std::uint8_t* r = row(y);
        if (m_table != nullptr) {
            // An index this surface does not hold names no colour of its palette.
            const bool own = index >= 0 && static_cast <std::uint32_t>(index) < m_codec.index_count();
            const std::uint32_t source = own ? static_cast <std::uint32_t>(index)
                                             : m_scratch.palette.nearest(m_codec, c);
            m_codec.store(r, x, m_table[source * 256u + m_codec.load(r, x)]);
            return;
        }
        (this->*m_put)(r, x, alpha_modded(c));
    }

    void pixel_sink::function_writer(std::uint8_t* r, std::int64_t x0, std::int64_t x1) {
        function_run((r - m_pixels) / m_pitch, x0, x1, m_src);
    }

    void pixel_sink::skip_run(std::uint8_t*, std::int64_t, std::int64_t) {
    }

    channels pixel_sink::alpha_modded(channels c) const noexcept {
        // As SDL's blitters modulate alpha: the alpha alone, rounded down.
        if (m_alpha_mod != 255u) {
            c.a = mul_div_255(c.a, m_alpha_mod);
        }
        return c;
    }

    void pixel_sink::function_run(std::int64_t y, std::int64_t x0, std::int64_t x1, channels src) {
        std::uint8_t* r = row(y);
        const auto as_color = [](channels c) {
            return color{static_cast <std::uint8_t>(c.r), static_cast <std::uint8_t>(c.g),
                         static_cast <std::uint8_t>(c.b), static_cast <std::uint8_t>(c.a)};
        };
        const color source = as_color(src);
        for (std::int64_t x = x0; x <= x1; ++x) {
            const color out = (*m_function)(static_cast <int>(x), static_cast <int>(y), source,
                                            as_color(m_codec.unmap(m_codec.load(r, x))));
            const channels made{out.r, out.g, out.b, out.a};
            m_codec.store(r, x, m_codec.indexed() ? m_scratch.palette.nearest(m_codec, made) : m_codec.map(made));
        }
    }

    void pixel_sink::finish() {
        if (!ready()) {
            return;
        }
        auto& runs = m_scratch.runs;
        if (!runs.empty()) {
            std::sort(runs.begin(), runs.end(), [](const pixel_run& a, const pixel_run& b) {
                return a.y != b.y ? a.y < b.y : a.x0 < b.x0;
            });
            pixel_run current = runs.front();
            for (std::size_t i = 1; i < runs.size(); ++i) {
                const pixel_run& next = runs[i];
                if (next.y == current.y && next.x0 <= current.x1 + 1) {
                    current.x1 = std::max(current.x1, next.x1);
                } else {
                    write_run(current.y, current.x0, current.x1);
                    current = next;
                }
            }
            write_run(current.y, current.x0, current.x1);
            runs.clear();
        }
        auto& covers = m_scratch.covers;
        if (!covers.empty()) {
            std::sort(covers.begin(), covers.end(), [](const pixel_cover& a, const pixel_cover& b) {
                return a.y != b.y ? a.y < b.y : a.x < b.x;
            });
            pixel_cover current = covers.front();
            for (std::size_t i = 1; i < covers.size(); ++i) {
                const pixel_cover& next = covers[i];
                if (next.y == current.y && next.x == current.x) {
                    current.coverage = std::max(current.coverage, next.coverage);
                } else {
                    write_covered(current.x, current.y, current.coverage);
                    current = next;
                }
            }
            write_covered(current.x, current.y, current.coverage);
            covers.clear();
        }
    }

    void pixel_sink::write_run(std::int64_t y, std::int64_t x0, std::int64_t x1) {
        std::uint8_t* r = row(y);
        if (m_store) {
            m_codec.fill(r, x0, x1, m_value);
            return;
        }
        (this->*m_run)(r, x0, x1);
    }

    void pixel_sink::write_one(std::uint8_t* r, std::int64_t x) {
        (this->*m_run)(r, x, x);
    }

    void pixel_sink::write_covered(std::int64_t x, std::int64_t y, float coverage) {
        const auto scaled = [&](std::uint32_t v) {
            return static_cast <std::uint32_t>(std::lround(static_cast <float>(v) * coverage));
        };
        channels src = m_src;
        if (m_exact || m_by_function) {
            if (m_by_function) {
                src.a = scaled(src.a);
                function_run(y, x, x, src);
            } else if (coverage >= 0.5f) {
                // Indices do not mix: one is written where the edge covers at least half the pixel.
                write_one(row(y), x);
            }
            return;
        }
        // What the mode draws, mixed with what the pixel held by the coverage: the alpha scales
        // where the mode weighs the colour by it, the whole colour where it does not, and mod's
        // colour moves towards white, which leaves a pixel as it was.
        switch (m_mode) {
            case blend_mode::none:
            case blend_mode::blend:
            case blend_mode::add:
                src.a = scaled(src.a);
                if (src.a == 0) {
                    return;
                }
                break;
            case blend_mode::blend_premultiplied:
            case blend_mode::add_premultiplied:
            case blend_mode::mul:
                src = {scaled(src.r), scaled(src.g), scaled(src.b), scaled(src.a)};
                break;
            case blend_mode::mod:
                src.r = 255u - scaled(255u - src.r);
                src.g = 255u - scaled(255u - src.g);
                src.b = 255u - scaled(255u - src.b);
                break;
            case blend_mode::invalid:
                return;
        }
        if (m_put_covered == nullptr) {
            const blend_mode mode = m_mode == blend_mode::none ? blend_mode::blend : m_mode;
            m_put_covered = with_layout(m_codec.layout(), [&]<pixel_layout L>() { return color_writer_for <L>(mode); });
        }
        (this->*m_put_covered)(row(y), x, src);
    }
}

// surface_renderer's pixels: each format read and written as SDL reads and writes it, and
// each blend mode worked out as SDL's software renderer works it out.

#include <doctest/doctest.h>

#include <sdlpp/video/index_table.hh>
#include <sdlpp/video/surface_renderer.hh>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sdlpp;

namespace {
    constexpr int side = 64;

    constexpr std::array<blend_mode, 7> modes{blend_mode::none, blend_mode::blend, blend_mode::blend_premultiplied,
                                              blend_mode::add, blend_mode::add_premultiplied, blend_mode::mod,
                                              blend_mode::mul};

    // Colours to draw: the edges of each channel's range, and some at random.
    [[nodiscard]] std::vector<color> sources() {
        std::vector<color> out;
        const std::array<uint8_t, 6> edges{0, 1, 127, 128, 254, 255};
        for (const uint8_t a : edges) {
            for (const uint8_t v : edges) {
                out.push_back(color{v, static_cast<uint8_t>(255 - v), v, a});
            }
        }
        std::mt19937 gen(7);
        std::uniform_int_distribution<int> byte(0, 255);
        for (int i = 0; i < 24; ++i) {
            out.push_back(color{static_cast<uint8_t>(byte(gen)), static_cast<uint8_t>(byte(gen)),
                                static_cast<uint8_t>(byte(gen)), static_cast<uint8_t>(byte(gen))});
        }
        return out;
    }

    // A surface whose every pixel holds a colour of its own, edge values among them.
    void fill_destination(SDL_Surface* s, unsigned seed = 11) {
        std::mt19937 gen(seed);
        std::uniform_int_distribution<int> byte(0, 255);
        const SDL_PixelFormatDetails* details = SDL_GetPixelFormatDetails(s->format);
        const SDL_Palette* palette = SDL_GetSurfacePalette(s);
        for (int y = 0; y < s->h; ++y) {
            for (int x = 0; x < s->w; ++x) {
                Uint8 c[4];
                for (Uint8& v : c) {
                    const int pick = byte(gen);
                    v = pick < 16 ? 0 : (pick < 32 ? 255 : static_cast<Uint8>(byte(gen)));
                }
                REQUIRE(SDL_WriteSurfacePixel(s, x, y, c[0], c[1], c[2], c[3]));
            }
        }
        (void)details;
        (void)palette;
    }

    // The bytes a row's pixels take, pixels of under a byte included.
    [[nodiscard]] std::size_t row_bytes(const SDL_Surface* s) {
        return (static_cast<std::size_t>(s->w) * static_cast<std::size_t>(SDL_BITSPERPIXEL(s->format)) + 7) / 8;
    }

    [[nodiscard]] std::vector<uint8_t> bytes(SDL_Surface* s) {
        std::vector<uint8_t> out;
        const auto* p = static_cast<const uint8_t*>(s->pixels);
        const std::size_t row = row_bytes(s);
        for (int y = 0; y < s->h; ++y) {
            out.insert(out.end(), p + static_cast<std::ptrdiff_t>(y) * s->pitch,
                       p + static_cast<std::ptrdiff_t>(y) * s->pitch + static_cast<std::ptrdiff_t>(row));
        }
        return out;
    }

    void restore(SDL_Surface* s, const std::vector<uint8_t>& from) {
        auto* p = static_cast<uint8_t*>(s->pixels);
        const std::size_t row = row_bytes(s);
        for (int y = 0; y < s->h; ++y) {
            std::memcpy(p + static_cast<std::ptrdiff_t>(y) * s->pitch, from.data() + static_cast<std::size_t>(y) * row,
                        row);
        }
    }

    struct channels {
        unsigned r, g, b, a;
    };

    // SDL's software renderer, as src/render/software/SDL_draw.h writes it.
    [[nodiscard]] unsigned draw_mul(unsigned a, unsigned b) {
        return a * b / 255;
    }

    [[nodiscard]] channels sdl_draw(channels s, channels d, blend_mode mode) {
        if (mode == blend_mode::blend || mode == blend_mode::add) {
            s.r = draw_mul(s.r, s.a);
            s.g = draw_mul(s.g, s.a);
            s.b = draw_mul(s.b, s.a);
        }
        const unsigned inva = 255 - s.a;
        const auto clamp = [](unsigned v) { return std::min(v, 255u); };
        switch (mode) {
            case blend_mode::blend:
                return {draw_mul(inva, d.r) + s.r, draw_mul(inva, d.g) + s.g, draw_mul(inva, d.b) + s.b,
                        draw_mul(inva, d.a) + s.a};
            case blend_mode::blend_premultiplied:
                return {clamp(draw_mul(inva, d.r) + s.r), clamp(draw_mul(inva, d.g) + s.g),
                        clamp(draw_mul(inva, d.b) + s.b), clamp(draw_mul(inva, d.a) + s.a)};
            case blend_mode::add:
            case blend_mode::add_premultiplied:
                return {clamp(d.r + s.r), clamp(d.g + s.g), clamp(d.b + s.b), d.a};
            case blend_mode::mod:
                return {draw_mul(d.r, s.r), draw_mul(d.g, s.g), draw_mul(d.b, s.b), d.a};
            case blend_mode::mul:
                return {clamp(draw_mul(d.r, s.r) + draw_mul(inva, d.r)),
                        clamp(draw_mul(d.g, s.g) + draw_mul(inva, d.g)),
                        clamp(draw_mul(d.b, s.b) + draw_mul(inva, d.b)), d.a};
            default:
                return s;
        }
    }

    [[nodiscard]] std::string name_of(SDL_PixelFormat f) {
        return SDL_GetPixelFormatName(f);
    }

    // A palette for an indexed surface: colours of every kind, alpha among them.
    void give_palette(SDL_Surface* s) {
        SDL_Palette* palette = SDL_CreateSurfacePalette(s);
        REQUIRE(palette != nullptr);
        std::vector<SDL_Color> entries;
        for (int i = 0; i < palette->ncolors; ++i) {
            entries.push_back(SDL_Color{static_cast<Uint8>(i * 37), static_cast<Uint8>(i * 11),
                                        static_cast<Uint8>(255 - i), static_cast<Uint8>(i * 53)});
        }
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, palette->ncolors));
    }

    // What a mode draws, in reals from 0 to 1, where nothing saturates.
    struct real_channels {
        double r, g, b;
    };

    [[nodiscard]] real_channels real_draw(real_channels s, double a, real_channels d, blend_mode mode) {
        const auto each = [&](auto f) { return real_channels{f(s.r, d.r), f(s.g, d.g), f(s.b, d.b)}; };
        switch (mode) {
            case blend_mode::none:
            case blend_mode::blend:
                return each([&](double sv, double dv) { return sv * a + dv * (1.0 - a); });
            case blend_mode::blend_premultiplied:
                return each([&](double sv, double dv) { return sv + dv * (1.0 - a); });
            case blend_mode::add:
                return each([&](double sv, double dv) { return dv + sv * a; });
            case blend_mode::add_premultiplied:
                return each([&](double sv, double dv) { return dv + sv; });
            case blend_mode::mod:
                return each([&](double sv, double dv) { return dv * sv; });
            case blend_mode::mul:
                return each([&](double sv, double dv) { return dv * sv + dv * (1.0 - a); });
            default:
                return d;
        }
    }
}

TEST_SUITE("surface_renderer pixels") {
    TEST_CASE("each blend mode matches SDL's software renderer on the formats it draws on") {
        // SDL's software renderer blends on these; on 16-bit pixels with alpha it refuses.
        const std::array<SDL_PixelFormat, 9> formats{
            SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_RGBA8888, SDL_PIXELFORMAT_ABGR8888,
            SDL_PIXELFORMAT_BGRA8888, SDL_PIXELFORMAT_XBGR8888, SDL_PIXELFORMAT_RGB565, SDL_PIXELFORMAT_BGR565,
            SDL_PIXELFORMAT_XRGB1555};
        const std::vector<color> colours = sources();
        for (const SDL_PixelFormat format : formats) {
            CAPTURE(name_of(format));
            surface_renderer painter(side, side, format);
            SDL_Surface* ours = painter.get_surface();
            REQUIRE(ours != nullptr);
            SDL_Surface* theirs = SDL_CreateSurface(side, side, format);
            REQUIRE(theirs != nullptr);
            SDL_Renderer* reference = SDL_CreateSoftwareRenderer(theirs);
            REQUIRE(reference != nullptr);
            fill_destination(ours);
            const std::vector<uint8_t> start = bytes(ours);
            for (const blend_mode mode : modes) {
                CAPTURE(static_cast<int>(mode));
                REQUIRE(painter.set_draw_blend_mode(mode));
                REQUIRE(SDL_SetRenderDrawBlendMode(reference, static_cast<SDL_BlendMode>(mode)));
                for (const color c : colours) {
                    const std::string colour = std::to_string(c.r) + "," + std::to_string(c.g) + "," +
                                               std::to_string(c.b) + "," + std::to_string(c.a);
                    CAPTURE(colour);
                    restore(ours, start);
                    restore(theirs, start);
                    REQUIRE(painter.set_draw_color(c));
                    REQUIRE(painter.fill_rect(rect_i{0, 0, side, side}));
                    REQUIRE(SDL_SetRenderDrawColor(reference, c.r, c.g, c.b, c.a));
                    REQUIRE(SDL_RenderFillRect(reference, nullptr));
                    REQUIRE(SDL_FlushRenderer(reference));
                    const bool same = bytes(ours) == bytes(theirs);
                    CHECK(same);
                    if (!same) {
                        break;
                    }
                }
            }
            SDL_DestroyRenderer(reference);
            SDL_DestroySurface(theirs);
        }
    }

    TEST_CASE("formats SDL's renderer does not draw on take the same formulas") {
        const std::array<SDL_PixelFormat, 10> formats{
            SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_BGR24, SDL_PIXELFORMAT_XRGB2101010, SDL_PIXELFORMAT_ARGB2101010,
            SDL_PIXELFORMAT_ARGB1555, SDL_PIXELFORMAT_ARGB4444, SDL_PIXELFORMAT_RGBA4444, SDL_PIXELFORMAT_INDEX8,
            SDL_PIXELFORMAT_RGBA8888, SDL_PIXELFORMAT_RGB332};
        const std::vector<color> colours = sources();
        for (const SDL_PixelFormat format : formats) {
            CAPTURE(name_of(format));
            surface_renderer painter(side, side, format);
            SDL_Surface* s = painter.get_surface();
            REQUIRE(s != nullptr);
            if (SDL_ISPIXELFORMAT_INDEXED(format)) {
                SDL_Palette* palette = SDL_CreateSurfacePalette(s);
                REQUIRE(palette != nullptr);
                std::vector<SDL_Color> entries;
                for (int i = 0; i < 256; ++i) {
                    entries.push_back(SDL_Color{static_cast<Uint8>(i * 37), static_cast<Uint8>(i * 11),
                                                static_cast<Uint8>(255 - i), static_cast<Uint8>(i * 53)});
                }
                REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, 256));
            }
            fill_destination(s);
            const std::vector<uint8_t> start = bytes(s);
            const SDL_PixelFormatDetails* details = SDL_GetPixelFormatDetails(format);
            const SDL_Palette* palette = SDL_GetSurfacePalette(s);
            for (const blend_mode mode : modes) {
                CAPTURE(static_cast<int>(mode));
                REQUIRE(painter.set_draw_blend_mode(mode));
                for (std::size_t i = 0; i < colours.size(); i += 3) {
                    const color c = colours[i];
                    const std::string colour = std::to_string(c.r) + "," + std::to_string(c.g) + "," +
                                               std::to_string(c.b) + "," + std::to_string(c.a);
                    CAPTURE(colour);
                    restore(s, start);
                    // What each pixel should become, from what it holds.
                    std::vector<Uint32> expected;
                    for (int y = 0; y < side; ++y) {
                        for (int x = 0; x < side; ++x) {
                            Uint8 r, g, b, a;
                            REQUIRE(SDL_ReadSurfacePixel(s, x, y, &r, &g, &b, &a));
                            const channels out = sdl_draw({c.r, c.g, c.b, c.a}, {r, g, b, a}, mode);
                            expected.push_back(SDL_MapRGBA(details, palette, static_cast<Uint8>(out.r),
                                                           static_cast<Uint8>(out.g), static_cast<Uint8>(out.b),
                                                           static_cast<Uint8>(out.a)));
                        }
                    }
                    REQUIRE(painter.set_draw_color(c));
                    REQUIRE(painter.fill_rect(rect_i{0, 0, side, side}));
                    std::size_t wrong = 0;
                    const int bpp = SDL_BYTESPERPIXEL(format);
                    for (int y = 0; y < side; ++y) {
                        const auto* row =
                            static_cast<const uint8_t*>(s->pixels) + static_cast<std::ptrdiff_t>(y) * s->pitch;
                        for (int x = 0; x < side; ++x) {
                            Uint32 v = 0;
                            for (int k = 0; k < bpp; ++k) {
                                v |= static_cast<Uint32>(row[x * bpp + k]) << (8 * k);
                            }
                            if (v != expected[static_cast<std::size_t>(y * side + x)]) {
                                ++wrong;
                            }
                        }
                    }
                    CHECK(wrong == 0);
                }
            }
        }
    }

    TEST_CASE("1, 2 and 4-bit indexed surfaces hold a palette index per pixel") {
        const std::array<SDL_PixelFormat, 6> formats{SDL_PIXELFORMAT_INDEX1MSB, SDL_PIXELFORMAT_INDEX1LSB,
                                                     SDL_PIXELFORMAT_INDEX2MSB, SDL_PIXELFORMAT_INDEX2LSB,
                                                     SDL_PIXELFORMAT_INDEX4MSB, SDL_PIXELFORMAT_INDEX4LSB};
        for (const SDL_PixelFormat format : formats) {
            CAPTURE(name_of(format));
            const int colours = 1 << SDL_BITSPERPIXEL(format);
            surface_renderer painter(13, 3, format);
            SDL_Surface* s = painter.get_surface();
            REQUIRE(s != nullptr);
            SDL_Palette* palette = SDL_CreateSurfacePalette(s);
            REQUIRE(palette != nullptr);
            std::vector<SDL_Color> entries;
            for (int i = 0; i < colours; ++i) {
                entries.push_back(SDL_Color{static_cast<Uint8>(i * 255 / (colours - 1)), 0, 0, 255});
            }
            REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, colours));
            // Index (x + y) % colours at each pixel, by drawing that entry's colour.
            for (int y = 0; y < 3; ++y) {
                for (int x = 0; x < 13; ++x) {
                    const SDL_Color& e = entries[static_cast<std::size_t>((x + y) % colours)];
                    REQUIRE(painter.set_draw_color(color{e.r, e.g, e.b, e.a}));
                    REQUIRE(painter.draw_point(point_i{x, y}));
                }
            }
            // SDL reads the bits back: each pixel's colour, the palette's entries all differing.
            SDL_Surface* wide = SDL_ConvertSurface(s, SDL_PIXELFORMAT_ARGB8888);
            REQUIRE(wide != nullptr);
            for (int y = 0; y < 3; ++y) {
                for (int x = 0; x < 13; ++x) {
                    Uint8 r, g, b, a;
                    REQUIRE(SDL_ReadSurfacePixel(wide, x, y, &r, &g, &b, &a));
                    CHECK(int{r} == int{entries[static_cast<std::size_t>((x + y) % colours)].r});
                }
            }
            SDL_DestroySurface(wide);
        }
    }

    TEST_CASE("a translucent colour on an indexed surface becomes the nearest palette entry") {
        surface_renderer painter(2, 1, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        SDL_Palette* palette = SDL_CreateSurfacePalette(s);
        REQUIRE(palette != nullptr);
        const std::array<SDL_Color, 3> entries{SDL_Color{0, 0, 0, 255}, SDL_Color{255, 255, 255, 255},
                                               SDL_Color{128, 128, 128, 255}};
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, 3));
        REQUIRE(painter.set_draw_blend_mode(blend_mode::blend));
        REQUIRE(painter.set_draw_color(color{255, 255, 255, 128}));
        REQUIRE(painter.draw_point(point_i{0, 0}));
        // White at half over black is grey: entry 2, not entry 0 as the colour mapped without
        // its palette would be.
        CHECK(int{static_cast<const uint8_t*>(s->pixels)[0]} == 2);
        CHECK(int{static_cast<const uint8_t*>(s->pixels)[1]} == 0);
    }

    TEST_CASE("palette colours changed between draws are the ones the next draw matches") {
        surface_renderer painter(4, 1, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        SDL_Palette* palette = SDL_CreateSurfacePalette(s);
        REQUIRE(palette != nullptr);
        std::array<SDL_Color, 3> entries{SDL_Color{0, 0, 0, 255}, SDL_Color{250, 0, 0, 255},
                                         SDL_Color{0, 0, 250, 255}};
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, 3));
        const auto index_at = [&](int x) { return int{static_cast<const uint8_t*>(s->pixels)[x]}; };

        REQUIRE(painter.set_draw_color(color{255, 0, 0, 255}));
        REQUIRE(painter.draw_point(point_i{0, 0}));
        CHECK(index_at(0) == 1);
        REQUIRE(painter.set_draw_blend_mode(blend_mode::add));
        REQUIRE(painter.set_draw_color(color{0, 0, 250, 255}));
        REQUIRE(painter.draw_point(point_i{2, 0})); // black + blue: entry 2

        // The same palette, its colours swapped in place.
        std::swap(entries[1], entries[2]);
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, 3));
        REQUIRE(painter.set_draw_blend_mode(blend_mode::none));
        REQUIRE(painter.set_draw_color(color{255, 0, 0, 255}));
        REQUIRE(painter.draw_point(point_i{1, 0}));
        CHECK(index_at(1) == 2);
        REQUIRE(painter.set_draw_blend_mode(blend_mode::add));
        REQUIRE(painter.set_draw_color(color{0, 0, 250, 255}));
        REQUIRE(painter.draw_point(point_i{3, 0})); // black + blue: now entry 1
        CHECK(index_at(3) == 1);
        CHECK(index_at(2) == 2); // drawn before the change
    }

    TEST_CASE("surfaces whose pixels are not 8-bit channels are refused") {
        surface_renderer wide(4, 4, SDL_PIXELFORMAT_RGBA64);
        REQUIRE(wide.get_surface() != nullptr);
        CHECK_FALSE(wide.draw_point(point_i{1, 1}).has_value());
        surface_renderer floats(4, 4, SDL_PIXELFORMAT_RGBA128_FLOAT);
        REQUIRE(floats.get_surface() != nullptr);
        CHECK_FALSE(floats.fill_rect(rect_i{0, 0, 2, 2}).has_value());
        CHECK_FALSE(floats.clear().has_value());
    }

    TEST_CASE("an antialiased line draws its coverage times the colour's alpha") {
        surface_renderer painter(20, 10, SDL_PIXELFORMAT_ARGB8888);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        REQUIRE(painter.set_draw_color(color{255, 255, 255, 255}));
        REQUIRE(painter.draw_line_aa(point_f{2.0f, 3.0f}, point_f{17.0f, 3.0f}));
        REQUIRE(painter.draw_line_aa(point_f{2.0f, 6.5f}, point_f{17.0f, 6.5f}));
        const auto red = [&](int x, int y) {
            Uint8 r, g, b, a;
            REQUIRE(SDL_ReadSurfacePixel(s, x, y, &r, &g, &b, &a));
            return int{r};
        };
        CHECK(red(9, 3) == 255);  // on the line
        CHECK(red(9, 2) == 0);
        CHECK(red(9, 4) == 0);
        CHECK(red(2, 3) == 128);  // half an end pixel
        CHECK(red(9, 6) == 128);  // between two rows: half of each
        CHECK(red(9, 7) == 128);
        CHECK(red(9, 5) == 0);
    }

    TEST_CASE("a pixel an edge covers in part takes that share of what each mode draws") {
        surface_renderer painter(24, 10, SDL_PIXELFORMAT_ARGB8888);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        const real_channels held{100.0 / 255.0, 150.0 / 255.0, 200.0 / 255.0};
        const real_channels drawn{120.0 / 255.0, 60.0 / 255.0, 30.0 / 255.0};
        const double alpha = 200.0 / 255.0;
        for (const blend_mode mode : modes) {
            CAPTURE(static_cast<int>(mode));
            REQUIRE(SDL_FillSurfaceRect(s, nullptr, SDL_MapSurfaceRGBA(s, 100, 150, 200, 255)));
            REQUIRE(painter.set_draw_blend_mode(mode));
            REQUIRE(painter.set_draw_color(color{120, 60, 30, 200}));
            // Row 5 covered by three quarters, row 6 by one.
            REQUIRE(painter.draw_line_aa(point_f{2.0f, 5.25f}, point_f{20.0f, 5.25f}));
            const real_channels full = real_draw(drawn, alpha, held, mode);
            for (const auto& [y, coverage] : {std::pair{5, 0.75}, std::pair{6, 0.25}}) {
                CAPTURE(y);
                Uint8 r, g, b, a;
                REQUIRE(SDL_ReadSurfacePixel(s, 10, y, &r, &g, &b, &a));
                const auto mixed = [&](double from, double to) { return 255.0 * (from + (to - from) * coverage); };
                // Within the rounding of the mode's integer formulas.
                CHECK(std::abs(r - mixed(held.r, full.r)) <= 2.5);
                CHECK(std::abs(g - mixed(held.g, full.g)) <= 2.5);
                CHECK(std::abs(b - mixed(held.b, full.b)) <= 2.5);
                CHECK(int{a} == 255);
            }
        }
        // An additive mode adds that share of the colour, up to white.
        REQUIRE(SDL_FillSurfaceRect(s, nullptr, SDL_MapSurfaceRGBA(s, 200, 200, 200, 255)));
        REQUIRE(painter.set_draw_blend_mode(blend_mode::add));
        REQUIRE(painter.set_draw_color(color{200, 40, 0, 255}));
        REQUIRE(painter.draw_line_aa(point_f{2.0f, 5.25f}, point_f{20.0f, 5.25f}));
        Uint8 r, g, b, a;
        REQUIRE(SDL_ReadSurfacePixel(s, 10, 5, &r, &g, &b, &a));
        CHECK(int{r} == 255);
        CHECK(std::abs(int{g} - 230) <= 1);
        CHECK(int{b} == 200);
    }

    TEST_CASE("blend_surface writes each pixel as drawing a point in its colour writes it") {
        const std::array<SDL_PixelFormat, 16> formats{
            SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_ABGR8888, SDL_PIXELFORMAT_RGB565,
            SDL_PIXELFORMAT_XRGB1555, SDL_PIXELFORMAT_RGB24, SDL_PIXELFORMAT_BGR24, SDL_PIXELFORMAT_XRGB2101010,
            SDL_PIXELFORMAT_ARGB2101010, SDL_PIXELFORMAT_ARGB1555, SDL_PIXELFORMAT_ARGB4444, SDL_PIXELFORMAT_RGBA4444,
            SDL_PIXELFORMAT_RGB332, SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_INDEX4MSB, SDL_PIXELFORMAT_INDEX1LSB};
        constexpr int w = 12;
        constexpr int h = 8;
        // A source of every colour the draws use.
        surface_renderer source(w, h, SDL_PIXELFORMAT_ARGB8888);
        const std::vector<color> colours = sources();
        for (int i = 0; i < w * h; ++i) {
            const color c = colours[static_cast<std::size_t>(i) % colours.size()];
            REQUIRE(SDL_WriteSurfacePixel(source.get_surface(), i % w, i / w, c.r, c.g, c.b, c.a));
        }
        for (const SDL_PixelFormat format : formats) {
            CAPTURE(name_of(format));
            surface_renderer blended(w, h, format);
            surface_renderer pointed(w, h, format);
            for (SDL_Surface* s : {blended.get_surface(), pointed.get_surface()}) {
                REQUIRE(s != nullptr);
                if (SDL_ISPIXELFORMAT_INDEXED(format)) {
                    give_palette(s);
                }
            }
            std::vector<uint8_t> start;
            if (SDL_BITSPERPIXEL(format) < 8) {
                // Any bits are indices of the palette.
                std::mt19937 gen(3);
                std::uniform_int_distribution<int> byte(0, 255);
                start.resize(row_bytes(blended.get_surface()) * static_cast<std::size_t>(h));
                for (uint8_t& v : start) {
                    v = static_cast<uint8_t>(byte(gen));
                }
            } else {
                fill_destination(blended.get_surface());
                start = bytes(blended.get_surface());
            }
            for (const blend_mode mode : modes) {
                CAPTURE(static_cast<int>(mode));
                restore(blended.get_surface(), start);
                restore(pointed.get_surface(), start);
                REQUIRE(blended.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, mode));
                REQUIRE(pointed.set_draw_blend_mode(mode));
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        Uint8 r, g, b, a;
                        REQUIRE(SDL_ReadSurfacePixel(source.get_surface(), x, y, &r, &g, &b, &a));
                        REQUIRE(pointed.set_draw_color(color{r, g, b, a}));
                        REQUIRE(pointed.draw_point(point_i{x, y}));
                    }
                }
                CHECK(bytes(blended.get_surface()) == bytes(pointed.get_surface()));
            }
        }
    }
}

namespace {
    [[nodiscard]] channels of(const color& c) {
        return {c.r, c.g, c.b, c.a};
    }

    [[nodiscard]] channels of(const SDL_Color& c) {
        return {c.r, c.g, c.b, c.a};
    }

    [[nodiscard]] color to_color(channels c) {
        return color{static_cast<uint8_t>(c.r), static_cast<uint8_t>(c.g), static_cast<uint8_t>(c.b),
                     static_cast<uint8_t>(c.a)};
    }

    [[nodiscard]] bool same(channels p, channels q) {
        return p.r == q.r && p.g == q.g && p.b == q.b && p.a == q.a;
    }

    [[nodiscard]] std::vector<channels> colors_of(SDL_Surface* s) {
        std::vector<channels> out;
        for (int y = 0; y < s->h; ++y) {
            for (int x = 0; x < s->w; ++x) {
                Uint8 r, g, b, a;
                REQUIRE(SDL_ReadSurfacePixel(s, x, y, &r, &g, &b, &a));
                out.push_back({r, g, b, a});
            }
        }
        return out;
    }

    // The colour @p s reads back once @p c is stored in its format, as SDL maps and reads it.
    [[nodiscard]] channels stored_as(SDL_Surface* s, channels c) {
        const Uint32 value = SDL_MapSurfaceRGBA(s, static_cast<Uint8>(c.r), static_cast<Uint8>(c.g),
                                                static_cast<Uint8>(c.b), static_cast<Uint8>(c.a));
        Uint8 r, g, b, a;
        SDL_GetRGBA(value, SDL_GetPixelFormatDetails(s->format), SDL_GetSurfacePalette(s), &r, &g, &b, &a);
        return {r, g, b, a};
    }

    // The palette index SDL matches to @p c.
    [[nodiscard]] unsigned nearest_index(const SDL_Palette* palette, channels c) {
        return SDL_MapRGBA(SDL_GetPixelFormatDetails(SDL_PIXELFORMAT_INDEX8), palette, static_cast<Uint8>(c.r),
                           static_cast<Uint8>(c.g), static_cast<Uint8>(c.b), static_cast<Uint8>(c.a));
    }

    // The index at (x, y) of an indexed surface, read from its bytes.
    [[nodiscard]] unsigned index_at(const SDL_Surface* s, int x, int y) {
        const int bits = SDL_BITSPERPIXEL(s->format);
        const auto* row = static_cast<const uint8_t*>(s->pixels) + static_cast<std::ptrdiff_t>(y) * s->pitch;
        if (bits == 8) {
            return row[x];
        }
        const int bit = x * bits;
        const bool lsb_first = SDL_PIXELORDER(s->format) == SDL_BITMAPORDER_4321;
        const int shift = lsb_first ? bit % 8 : 8 - bits - bit % 8;
        return (static_cast<unsigned>(row[bit / 8]) >> shift) & ((1u << bits) - 1u);
    }

    void put_index(SDL_Surface* s, int x, int y, unsigned v) {
        const int bits = SDL_BITSPERPIXEL(s->format);
        auto* row = static_cast<uint8_t*>(s->pixels) + static_cast<std::ptrdiff_t>(y) * s->pitch;
        if (bits == 8) {
            row[x] = static_cast<uint8_t>(v);
            return;
        }
        const int bit = x * bits;
        const bool lsb_first = SDL_PIXELORDER(s->format) == SDL_BITMAPORDER_4321;
        const int shift = lsb_first ? bit % 8 : 8 - bits - bit % 8;
        const unsigned mask = ((1u << bits) - 1u) << shift;
        row[bit / 8] = static_cast<uint8_t>((row[bit / 8] & ~mask) | ((v << shift) & mask));
    }

    [[nodiscard]] std::vector<unsigned> indices_of(const SDL_Surface* s) {
        std::vector<unsigned> out;
        for (int y = 0; y < s->h; ++y) {
            for (int x = 0; x < s->w; ++x) {
                out.push_back(index_at(s, x, y));
            }
        }
        return out;
    }

    // Indices below @p count at random at every pixel.
    void fill_indices(SDL_Surface* s, unsigned count, unsigned seed) {
        std::mt19937 gen(seed);
        std::uniform_int_distribution<unsigned> pick(0, count - 1);
        for (int y = 0; y < s->h; ++y) {
            for (int x = 0; x < s->w; ++x) {
                put_index(s, x, y, pick(gen));
            }
        }
    }

    // A palette whose colours all differ but for entry 5, the same as entry 2; entry 7 is
    // translucent.
    void give_twin_palette(SDL_Surface* s) {
        SDL_Palette* palette = SDL_CreateSurfacePalette(s);
        REQUIRE(palette != nullptr);
        std::vector<SDL_Color> entries;
        for (int i = 0; i < palette->ncolors; ++i) {
            entries.push_back(SDL_Color{static_cast<Uint8>(i * 255 / std::max(palette->ncolors - 1, 1)),
                                        static_cast<Uint8>(255 - i), static_cast<Uint8>(i * 7), 255});
        }
        if (palette->ncolors > 7) {
            entries[5] = entries[2];
            entries[7].a = 100;
        }
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, palette->ncolors));
    }

    using draw_call = std::function<expected<void, std::string>(surface_renderer&)>;

    struct shape {
        const char* name;
        bool antialiased;
        draw_call draw;
    };

    // Shapes of every kind, some naming pixels more than once on their way.
    [[nodiscard]] std::vector<shape> shapes() {
        const auto styled = [](line_style style, point_i from, point_i to, float width) -> draw_call {
            return [=](surface_renderer& r) -> expected<void, std::string> {
                REQUIRE(r.set_line_style(style));
                auto drawn = r.draw_line_thick(from, to, width);
                REQUIRE(r.set_line_style(line_style::solid()));
                return drawn;
            };
        };
        return {
            {"rect", false, [](surface_renderer& r) { return r.draw_rect(rect_i{3, 4, 6, 4}); }},
            {"filled rect", false, [](surface_renderer& r) { return r.fill_rect(rect_i{30, 4, 9, 7}); }},
            {"polygon", false, [](surface_renderer& r) {
                return r.draw_polygon(std::vector<point_i>{{2, 2}, {40, 5}, {20, 40}, {5, 20}});
            }},
            {"filled polygon", false, [](surface_renderer& r) {
                return r.fill_polygon(std::vector<point_i>{{2, 2}, {40, 5}, {20, 40}, {30, 20}, {5, 20}});
            }},
            {"thick arrow", false, [](surface_renderer& r) {
                return r.draw_arrow(point_i{5, 5}, point_i{40, 30}, 12.0f, 30.0f, 3.0f);
            }},
            {"thick cross", false, [](surface_renderer& r) { return r.draw_cross(point_i{20, 20}, 9.0f, 3.0f); }},
            {"cubic curve", false, [](surface_renderer& r) {
                return r.draw_bezier_cubic(point_i{2, 40}, point_i{10, -20}, point_i{50, 60}, point_i{60, 5});
            }},
            {"catmull-rom", false, [](surface_renderer& r) {
                return r.draw_catmull_rom(std::vector<point_i>{{2, 40}, {10, 2}, {30, 45}, {50, 2}, {60, 40}});
            }},
            {"filled ellipse", false, [](surface_renderer& r) { return r.fill_ellipse(point_i{30, 24}, 25, 9); }},
            {"wrapping arc", false, [](surface_renderer& r) {
                return r.draw_ellipse_arc(point_i{30, 24}, 17, 17, 5.0f, 2.0f);
            }},
            {"dashed line", false, [](surface_renderer& r) {
                return r.draw_line_dashed(point_i{2, 3}, point_i{60, 40}, 3.0f, 1.0f);
            }},
            {"thick dashes that touch", false, styled(line_style::dashed(4.0f, 0.5f), {2, 3}, {60, 40}, 5.0f)},
            {"thick dots that overlap", false, styled(line_style::dotted(2.0f), {2, 3}, {60, 40}, 7.0f)},
            {"antialiased line", true, [](surface_renderer& r) {
                return r.draw_line_aa(point_f{2.3f, 3.6f}, point_f{60.2f, 40.7f});
            }},
            {"antialiased polygon", true, [](surface_renderer& r) {
                return r.draw_polygon_aa(
                    std::vector<point_f>{{2.5f, 2.2f}, {40.1f, 5.7f}, {20.4f, 40.0f}, {5.0f, 20.3f}});
            }},
        };
    }

    // What @p draw lights: drawn opaque white over black with no blending on a w by h ARGB8888
    // surface, each pixel's red. A pixel an edge covers in part holds 255 times the coverage,
    // rounded: the coverage scales the alpha, and white at that alpha over black is it.
    [[nodiscard]] std::vector<unsigned> reference(int w, int h, const draw_call& draw) {
        surface_renderer r(w, h, SDL_PIXELFORMAT_ARGB8888);
        REQUIRE(r.set_draw_color(color{0, 0, 0, 255}));
        REQUIRE(r.clear());
        REQUIRE(r.set_draw_color(color{255, 255, 255, 255}));
        REQUIRE(draw(r));
        std::vector<unsigned> out;
        for (const channels& c : colors_of(r.get_surface())) {
            out.push_back(c.r);
        }
        return out;
    }
}

TEST_SUITE("surface_renderer pixel modes") {
    TEST_CASE("the alpha test skips source pixels not fully opaque; the draw alpha mod scales what remains") {
        const std::array<uint8_t, 4> mods{255, 0, 128, 200};
        const std::vector<color> colours = sources();
        for (const SDL_PixelFormat format : {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_INDEX8}) {
            CAPTURE(name_of(format));
            surface_renderer painter(side, side, format);
            SDL_Surface* s = painter.get_surface();
            REQUIRE(s != nullptr);
            if (SDL_ISPIXELFORMAT_INDEXED(format)) {
                give_palette(s);
            }
            fill_destination(s);
            const std::vector<uint8_t> start = bytes(s);
            const std::vector<channels> held = colors_of(s);
            // A surface blended on it, of colours of every kind.
            surface_renderer source(side, side, SDL_PIXELFORMAT_ARGB8888);
            fill_destination(source.get_surface(), 5);
            const std::vector<channels> own = colors_of(source.get_surface());
            for (const blend_mode mode : modes) {
                for (const bool test : {false, true}) {
                    for (const uint8_t mod : mods) {
                        CAPTURE(static_cast<int>(mode));
                        CAPTURE(test);
                        CAPTURE(int{mod});
                        REQUIRE(painter.set_draw_blend_mode(mode));
                        REQUIRE(painter.set_alpha_test(test));
                        REQUIRE(painter.set_draw_alpha_mod(mod));
                        const auto expect = [&](channels src, channels dst) {
                            if (test && src.a < 255) {
                                return dst;
                            }
                            src.a = src.a * mod / 255;
                            return stored_as(s, sdl_draw(src, dst, mode));
                        };
                        const auto wrong = [&](const auto& source_at) {
                            const std::vector<channels> got = colors_of(s);
                            int count = 0;
                            for (std::size_t i = 0; i < got.size(); ++i) {
                                count += same(got[i], expect(source_at(i), held[i])) ? 0 : 1;
                            }
                            return count;
                        };
                        for (std::size_t i = 0; i < colours.size(); i += 3) {
                            CAPTURE(i);
                            restore(s, start);
                            REQUIRE(painter.set_draw_color(colours[i]));
                            REQUIRE(painter.fill_rect(rect_i{0, 0, side, side}));
                            CHECK(wrong([&](std::size_t) { return of(colours[i]); }) == 0);
                        }
                        restore(s, start);
                        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, mode));
                        CHECK(wrong([&](std::size_t k) { return own[k]; }) == 0);
                    }
                }
            }
        }
    }

    TEST_CASE("an edge covering part of a pixel scales the alpha the draw alpha mod left") {
        for (const blend_mode mode : {blend_mode::blend, blend_mode::add, blend_mode::none}) {
            CAPTURE(static_cast<int>(mode));
            for (const shape& sh : shapes()) {
                if (!sh.antialiased) {
                    continue;
                }
                CAPTURE(sh.name);
                surface_renderer modded(64, 48, SDL_PIXELFORMAT_ARGB8888);
                surface_renderer plain(64, 48, SDL_PIXELFORMAT_ARGB8888);
                fill_destination(modded.get_surface());
                fill_destination(plain.get_surface());
                REQUIRE(modded.set_draw_blend_mode(mode));
                REQUIRE(plain.set_draw_blend_mode(mode));
                REQUIRE(modded.set_draw_alpha_mod(150));
                REQUIRE(modded.set_draw_color(color{200, 100, 50, 180}));
                REQUIRE(plain.set_draw_color(color{200, 100, 50, 180 * 150 / 255}));
                REQUIRE(sh.draw(modded));
                REQUIRE(sh.draw(plain));
                CHECK(bytes(modded.get_surface()) == bytes(plain.get_surface()));
                // A colour the alpha test refuses draws nothing, its edges either.
                const std::vector<uint8_t> before = bytes(modded.get_surface());
                REQUIRE(modded.set_alpha_test(true));
                REQUIRE(sh.draw(modded));
                CHECK(bytes(modded.get_surface()) == before);
            }
        }
    }

    TEST_CASE("a draw function makes each pixel's colour from its place, the colour drawn and the colour held") {
        for (const SDL_PixelFormat format : {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_RGB565,
                                             SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_INDEX4MSB}) {
            CAPTURE(name_of(format));
            surface_renderer painter(side, side, format);
            SDL_Surface* s = painter.get_surface();
            REQUIRE(s != nullptr);
            if (SDL_ISPIXELFORMAT_INDEXED(format)) {
                give_palette(s);
                fill_indices(s, 1u << SDL_BITSPERPIXEL(format), 4);
            } else {
                fill_destination(s);
            }
            const std::vector<uint8_t> start = bytes(s);
            const std::vector<channels> held = colors_of(s);
            const auto f = [](int x, int y, const color& src, const color& dst) {
                return color{static_cast<uint8_t>(x * 3), static_cast<uint8_t>(y * 5),
                             static_cast<uint8_t>(src.r ^ dst.r), static_cast<uint8_t>(src.a + dst.g)};
            };
            // In place of the blend mode, given the colour with its alpha modded.
            REQUIRE(painter.set_draw_blend_mode(blend_mode::add));
            REQUIRE(painter.set_draw_alpha_mod(200));
            REQUIRE(painter.set_draw_color(color{10, 200, 30, 180}));
            REQUIRE(painter.set_draw_function(f));
            CHECK(static_cast<bool>(painter.get_draw_function()));
            REQUIRE(painter.fill_rect(rect_i{5, 7, 20, 11}));
            const color modded{10, 200, 30, 180 * 200 / 255};
            std::vector<channels> got = colors_of(s);
            int wrong = 0;
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    const std::size_t k = static_cast<std::size_t>(y * side + x);
                    const bool inside = x >= 5 && x < 25 && y >= 7 && y < 18;
                    const channels want = inside ? stored_as(s, of(f(x, y, modded, to_color(held[k])))) : held[k];
                    wrong += same(got[k], want) ? 0 : 1;
                }
            }
            CHECK(wrong == 0);

            // A blended surface's and a gradient's own colours, the alpha test first.
            surface_renderer source(side, side, SDL_PIXELFORMAT_ARGB8888);
            fill_destination(source.get_surface(), 5);
            const std::vector<channels> own = colors_of(source.get_surface());
            const auto copy = [](int, int, const color& src, const color&) { return src; };
            REQUIRE(painter.set_draw_function(copy));
            REQUIRE(painter.set_draw_alpha_mod(255));
            REQUIRE(painter.set_alpha_test(true));
            restore(s, start);
            REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::blend));
            got = colors_of(s);
            wrong = 0;
            for (std::size_t k = 0; k < got.size(); ++k) {
                wrong += same(got[k], own[k].a < 255 ? held[k] : stored_as(s, own[k])) ? 0 : 1;
            }
            CHECK(wrong == 0);
            REQUIRE(painter.set_alpha_test(false));
            restore(s, start);
            const color c1{255, 0, 0, 10}, c2{0, 255, 0, 120}, c3{0, 0, 255, 200}, c4{9, 9, 9, 255};
            REQUIRE(painter.fill_rect_gradient(rect_i{2, 3, 40, 30}, c1, c2, c3, c4));
            surface_renderer unblended(side, side, format);
            if (SDL_ISPIXELFORMAT_INDEXED(format)) {
                give_palette(unblended.get_surface());
            }
            restore(unblended.get_surface(), start);
            REQUIRE(unblended.fill_rect_gradient(rect_i{2, 3, 40, 30}, c1, c2, c3, c4));
            CHECK(bytes(s) == bytes(unblended.get_surface()));

            // clear() fills with the draw colour as it is.
            REQUIRE(painter.set_draw_alpha_mod(10));
            REQUIRE(painter.set_alpha_test(true));
            REQUIRE(painter.clear());
            got = colors_of(s);
            CHECK(std::all_of(got.begin(), got.end(), [&](channels c) {
                return same(c, stored_as(s, of(color{10, 200, 30, 180})));
            }));
            // An empty function returns to the blend mode.
            REQUIRE(painter.set_draw_function({}));
            CHECK_FALSE(static_cast<bool>(painter.get_draw_function()));
        }
    }

    TEST_CASE("a draw function is called once for each pixel a shape writes") {
        constexpr int w = 64;
        constexpr int h = 48;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_ARGB8888);
        std::vector<int> calls(w * h);
        REQUIRE(painter.set_draw_function([&](int x, int y, const color&, const color& held) {
            REQUIRE((x >= 0 && x < w && y >= 0 && y < h));
            ++calls[static_cast<std::size_t>(y * w + x)];
            return held;
        }));
        for (const shape& sh : shapes()) {
            CAPTURE(sh.name);
            std::fill(calls.begin(), calls.end(), 0);
            REQUIRE(sh.draw(painter));
            const std::vector<unsigned> lit = reference(w, h, sh.draw);
            int twice = 0;
            int missed = 0;
            int extra = 0;
            for (std::size_t k = 0; k < calls.size(); ++k) {
                twice += calls[k] > 1 ? 1 : 0;
                missed += lit[k] > 0 && calls[k] == 0 ? 1 : 0;
                // An edge covering a pixel too little to show is still the function's to colour.
                extra += !sh.antialiased && lit[k] == 0 && calls[k] > 0 ? 1 : 0;
            }
            CHECK(std::count(lit.begin(), lit.end(), 0u) < static_cast<long>(lit.size()));
            CHECK(twice == 0);
            CHECK(missed == 0);
            CHECK(extra == 0);
        }
    }

    TEST_CASE("a draw function is given the share of a pixel an edge covers as the alpha drawn") {
        constexpr int w = 64;
        constexpr int h = 48;
        for (const shape& sh : shapes()) {
            if (!sh.antialiased) {
                continue;
            }
            CAPTURE(sh.name);
            surface_renderer painter(w, h, SDL_PIXELFORMAT_ARGB8888);
            REQUIRE(painter.set_draw_color(color{0, 0, 0, 255}));
            REQUIRE(painter.clear());
            REQUIRE(painter.set_draw_color(color{255, 255, 255, 255}));
            REQUIRE(painter.set_draw_function([](int, int, const color& src, const color&) {
                return color{src.a, 0, 0, 255};
            }));
            REQUIRE(sh.draw(painter));
            std::vector<unsigned> got;
            for (const channels& c : colors_of(painter.get_surface())) {
                got.push_back(c.r);
            }
            CHECK(got == reference(w, h, sh.draw));
        }
    }

    TEST_CASE("an exception from the draw function ends the draw, the surface unlocked") {
        surface_renderer painter(16, 16, SDL_PIXELFORMAT_ARGB8888);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        // SDL encodes the surface at its first blit, and it is locked to be drawn on from then.
        REQUIRE(SDL_SetSurfaceRLE(s, true));
        SDL_Surface* other = SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_ARGB8888);
        REQUIRE(other != nullptr);
        REQUIRE(SDL_BlitSurface(s, nullptr, other, nullptr));
        SDL_DestroySurface(other);
        REQUIRE(SDL_MUSTLOCK(s));
        int calls = 0;
        REQUIRE(painter.set_draw_function([&](int, int, const color&, const color&) {
            if (++calls == 10) {
                throw std::runtime_error("stop");
            }
            return color{9, 9, 9, 255};
        }));
        CHECK_THROWS_AS((void)painter.fill_rect(rect_i{0, 0, 16, 16}), std::runtime_error);
        CHECK((s->flags & SDL_SURFACE_LOCKED) == 0u);
        const std::vector<channels> got = colors_of(s);
        CHECK(std::count_if(got.begin(), got.end(), [](channels c) { return same(c, {9, 9, 9, 255}); }) == 9);
        REQUIRE(painter.set_draw_function({}));
        REQUIRE(painter.fill_rect(rect_i{0, 0, 16, 16}));
        const std::vector<channels> after = colors_of(s);
        CHECK(std::all_of(after.begin(), after.end(), [](channels c) { return same(c, {255, 255, 255, 255}); }));
    }

    TEST_CASE("a draw index is written as it is, whatever the rest of the draw state says") {
        surface_renderer painter(side, side, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        give_twin_palette(s);
        fill_indices(s, 256, 2);
        const std::vector<unsigned> start = indices_of(s);
        CHECK_FALSE(painter.get_draw_index()->has_value());
        // Entry 7 is translucent, and the alpha test, the alpha mod, the function and the mode
        // play no part.
        REQUIRE(painter.set_draw_index(7));
        REQUIRE(painter.set_draw_blend_mode(blend_mode::add));
        REQUIRE(painter.set_alpha_test(true));
        REQUIRE(painter.set_draw_alpha_mod(0));
        REQUIRE(painter.set_draw_function([](int, int, const color&, const color&) { return color{1, 2, 3, 4}; }));
        CHECK(**painter.get_draw_index() == 7);
        REQUIRE(painter.fill_rect(rect_i{3, 4, 10, 6}));
        std::vector<unsigned> got = indices_of(s);
        int wrong = 0;
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const std::size_t k = static_cast<std::size_t>(y * side + x);
                const bool inside = x >= 3 && x < 13 && y >= 4 && y < 10;
                wrong += got[k] == (inside ? 7u : start[k]) ? 0 : 1;
            }
        }
        CHECK(wrong == 0);
        REQUIRE(painter.clear());
        got = indices_of(s);
        CHECK(std::all_of(got.begin(), got.end(), [](unsigned i) { return i == 7; }));

        // Entry 5 is entry 2's colour: as an index it stays 5, as a colour it matches 2.
        REQUIRE(painter.set_draw_index(5));
        REQUIRE(painter.fill_rect(rect_i{0, 0, 4, 4}));
        CHECK(index_at(s, 1, 1) == 5u);
        REQUIRE(painter.set_draw_function({}));
        REQUIRE(painter.set_draw_blend_mode(blend_mode::none));
        REQUIRE(painter.set_draw_alpha_mod(255));
        const SDL_Color twin = SDL_GetSurfacePalette(s)->colors[5];
        REQUIRE(painter.set_draw_color(color{twin.r, twin.g, twin.b, twin.a}));
        CHECK_FALSE(painter.get_draw_index()->has_value());
        REQUIRE(painter.fill_rect(rect_i{0, 0, 4, 4}));
        CHECK(index_at(s, 1, 1) == 2u);
    }

    TEST_CASE("a draw index lands on the pixels the shape lights, on every indexed format") {
        const std::array<SDL_PixelFormat, 7> formats{SDL_PIXELFORMAT_INDEX8, SDL_PIXELFORMAT_INDEX1MSB,
                                                     SDL_PIXELFORMAT_INDEX1LSB, SDL_PIXELFORMAT_INDEX2MSB,
                                                     SDL_PIXELFORMAT_INDEX2LSB, SDL_PIXELFORMAT_INDEX4MSB,
                                                     SDL_PIXELFORMAT_INDEX4LSB};
        constexpr int w = 64;
        constexpr int h = 48;
        for (const SDL_PixelFormat format : formats) {
            CAPTURE(name_of(format));
            const unsigned count = 1u << SDL_BITSPERPIXEL(format);
            surface_renderer painter(w, h, format);
            SDL_Surface* s = painter.get_surface();
            REQUIRE(s != nullptr);
            give_palette(s);
            for (const shape& sh : shapes()) {
                CAPTURE(sh.name);
                fill_indices(s, count, 8);
                const std::vector<unsigned> start = indices_of(s);
                REQUIRE(painter.set_draw_index(static_cast<uint8_t>(count - 1)));
                REQUIRE(sh.draw(painter));
                const std::vector<unsigned> got = indices_of(s);
                const std::vector<unsigned> lit = reference(w, h, sh.draw);
                // Indices do not mix: an edge covering half a pixel or more writes it.
                int wrong = 0;
                for (std::size_t k = 0; k < got.size(); ++k) {
                    wrong += got[k] == (lit[k] >= 128 ? count - 1 : start[k]) ? 0 : 1;
                }
                CHECK(wrong == 0);
            }
            // Only indices the format holds, and only on indexed surfaces.
            REQUIRE(painter.set_draw_index(1));
            if (count < 256) {
                CHECK_FALSE(painter.set_draw_index(static_cast<uint8_t>(count)));
                CHECK(**painter.get_draw_index() == 1);
            }
        }
        surface_renderer rgba(4, 4, SDL_PIXELFORMAT_ARGB8888);
        CHECK_FALSE(rgba.set_draw_index(0));
        CHECK_FALSE(rgba.get_draw_index()->has_value());
    }

    TEST_CASE("an index is written where an edge covers half a pixel or more") {
        surface_renderer painter(side, side, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        give_palette(s);
        for (const bool through_table : {false, true}) {
            CAPTURE(through_table);
            REQUIRE(painter.set_draw_index_table(std::nullopt));
            REQUIRE(painter.set_draw_index(0));
            REQUIRE(painter.clear());
            if (through_table) {
                REQUIRE(painter.set_draw_index_table(index_table{}));
            }
            REQUIRE(painter.set_draw_index(5));
            // A line along the border of two rows covers each of them by half.
            REQUIRE(painter.draw_line_aa(point_f{2.0f, 6.5f}, point_f{17.0f, 6.5f}));
            for (int x = 4; x < 16; ++x) {
                CAPTURE(x);
                CHECK(index_at(s, x, 5) == 0u);
                CHECK(index_at(s, x, 6) == 5u);
                CHECK(index_at(s, x, 7) == 5u);
                CHECK(index_at(s, x, 8) == 0u);
            }
        }
    }

    TEST_CASE("an index table gives the index a pixel holds once a draw meets it") {
        surface_renderer painter(side, side, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        give_palette(s);
        const SDL_Palette* palette = SDL_GetSurfacePalette(s);
        fill_indices(s, 256, 6);
        const std::vector<uint8_t> start = bytes(s);
        const std::vector<unsigned> held = indices_of(s);
        index_table table;
        std::mt19937 gen(9);
        std::uniform_int_distribution<int> byte(0, 255);
        for (int src = 0; src < 256; ++src) {
            for (int dst = 0; dst < 256; ++dst) {
                table.set(static_cast<uint8_t>(src), static_cast<uint8_t>(dst), static_cast<uint8_t>(byte(gen)));
            }
        }
        REQUIRE(painter.set_draw_index_table(table));
        REQUIRE(painter.get_draw_index_table() != nullptr);
        CHECK(*painter.get_draw_index_table() == table);
        const auto check_rect = [&](unsigned source) {
            const std::vector<unsigned> got = indices_of(s);
            int wrong = 0;
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    const std::size_t k = static_cast<std::size_t>(y * side + x);
                    const bool inside = x >= 3 && x < 33 && y >= 4 && y < 24;
                    const unsigned want = inside ? table(static_cast<uint8_t>(source), static_cast<uint8_t>(held[k]))
                                                 : held[k];
                    wrong += got[k] == want ? 0 : 1;
                }
            }
            return wrong;
        };
        // The draw index looked up.
        REQUIRE(painter.set_draw_index(9));
        REQUIRE(painter.fill_rect(rect_i{3, 4, 30, 20}));
        CHECK(check_rect(9) == 0);
        // A colour by its nearest index, its alpha not modded; the blend mode plays no part.
        restore(s, start);
        const color drawn{90, 30, 200, 77};
        REQUIRE(painter.set_draw_color(drawn));
        REQUIRE(painter.set_draw_alpha_mod(3));
        REQUIRE(painter.set_draw_blend_mode(blend_mode::add));
        REQUIRE(painter.fill_rect(rect_i{3, 4, 30, 20}));
        CHECK(check_rect(nearest_index(palette, of(drawn))) == 0);
        // clear() fills with the colour's nearest index, the table playing no part.
        REQUIRE(painter.clear());
        const std::vector<unsigned> cleared = indices_of(s);
        const unsigned plain = nearest_index(palette, of(drawn));
        CHECK(std::all_of(cleared.begin(), cleared.end(), [&](unsigned i) { return i == plain; }));
        // nullopt returns to the blend mode.
        REQUIRE(painter.reset_draw_index_table());
        CHECK(painter.get_draw_index_table() == nullptr);
    }

    TEST_CASE("an index table is looked up once for each pixel a shape writes") {
        constexpr int w = 64;
        constexpr int h = 48;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        give_palette(s);
        // Each pixel's index goes up by one each time the table is looked up for it.
        index_table step;
        for (int src = 0; src < 256; ++src) {
            for (int dst = 0; dst < 256; ++dst) {
                step.set(static_cast<uint8_t>(src), static_cast<uint8_t>(dst), static_cast<uint8_t>(dst + 1));
            }
        }
        REQUIRE(painter.set_draw_index_table(step));
        for (const bool by_index : {true, false}) {
            CAPTURE(by_index);
            if (by_index) {
                REQUIRE(painter.set_draw_index(3));
            } else {
                REQUIRE(painter.set_draw_color(color{1, 2, 3, 40}));
            }
            for (const shape& sh : shapes()) {
                CAPTURE(sh.name);
                fill_indices(s, 200, 12);
                const std::vector<unsigned> start = indices_of(s);
                REQUIRE(sh.draw(painter));
                const std::vector<unsigned> got = indices_of(s);
                const std::vector<unsigned> lit = reference(w, h, sh.draw);
                int wrong = 0;
                for (std::size_t k = 0; k < got.size(); ++k) {
                    wrong += got[k] == start[k] + (lit[k] >= 128 ? 1u : 0u) ? 0 : 1;
                }
                CHECK(wrong == 0);
            }
        }
    }

    TEST_CASE("an index table looks up a blended surface's pixels by their own indices") {
        constexpr int w = 32;
        constexpr int h = 24;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_INDEX8);
        surface_renderer source(w, h, SDL_PIXELFORMAT_INDEX8);
        give_twin_palette(painter.get_surface());
        give_twin_palette(source.get_surface());
        fill_indices(painter.get_surface(), 16, 1);
        fill_indices(source.get_surface(), 16, 2);
        const std::vector<uint8_t> start = bytes(painter.get_surface());
        const std::vector<unsigned> held = indices_of(painter.get_surface());
        const std::vector<unsigned> own = indices_of(source.get_surface());
        REQUIRE(std::count(own.begin(), own.end(), 5u) > 0);
        REQUIRE(std::count(own.begin(), own.end(), 7u) > 0);
        // The default table copies indices exactly, entry 5 too, though its colour is entry 2's.
        REQUIRE(painter.set_draw_index_table(index_table{}));
        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::blend));
        CHECK(indices_of(painter.get_surface()) == own);
        // The alpha test first: entry 7 is translucent.
        restore(painter.get_surface(), start);
        REQUIRE(painter.set_alpha_test(true));
        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::blend));
        std::vector<unsigned> got = indices_of(painter.get_surface());
        int wrong = 0;
        for (std::size_t k = 0; k < got.size(); ++k) {
            wrong += got[k] == (own[k] == 7u ? held[k] : own[k]) ? 0 : 1;
        }
        CHECK(wrong == 0);
        REQUIRE(painter.set_alpha_test(false));
        // A surface of colours by each colour's nearest index.
        surface_renderer colours(w, h, SDL_PIXELFORMAT_ARGB8888);
        fill_destination(colours.get_surface(), 3);
        const std::vector<channels> tint = colors_of(colours.get_surface());
        const index_table table = index_table::recolor([] {
            std::array<uint8_t, 256> to{};
            for (std::size_t i = 0; i < to.size(); ++i) {
                to[i] = static_cast<uint8_t>(255 - i);
            }
            return to;
        }());
        REQUIRE(painter.set_draw_index_table(table));
        restore(painter.get_surface(), start);
        REQUIRE(painter.blend_surface(colours, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::blend));
        got = indices_of(painter.get_surface());
        const SDL_Palette* palette = SDL_GetSurfacePalette(painter.get_surface());
        wrong = 0;
        for (std::size_t k = 0; k < got.size(); ++k) {
            wrong += got[k] == 255u - nearest_index(palette, tint[k]) ? 0 : 1;
        }
        CHECK(wrong == 0);
        // Onto itself, by the indices it held before.
        restore(painter.get_surface(), start);
        REQUIRE(painter.set_draw_index_table(index_table{}));
        REQUIRE(painter.blend_surface(painter, std::optional<rect_i>{rect_i{0, 0, 16, 12}}, point_i{8, 6},
                                      blend_mode::blend));
        got = indices_of(painter.get_surface());
        wrong = 0;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const bool inside = x >= 8 && x < 24 && y >= 6 && y < 18;
                const unsigned want = inside ? held[static_cast<std::size_t>((y - 6) * w + (x - 8))]
                                             : held[static_cast<std::size_t>(y * w + x)];
                wrong += got[static_cast<std::size_t>(y * w + x)] == want ? 0 : 1;
            }
        }
        CHECK(wrong == 0);
    }

    TEST_CASE("blend_surface keeps the indices of a source with the surface's palette") {
        constexpr int w = 32;
        constexpr int h = 24;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_INDEX8);
        surface_renderer source(w, h, SDL_PIXELFORMAT_INDEX8);
        give_twin_palette(painter.get_surface());
        give_twin_palette(source.get_surface());
        fill_indices(painter.get_surface(), 16, 1);
        fill_indices(source.get_surface(), 16, 2);
        const std::vector<uint8_t> start = bytes(painter.get_surface());
        const std::vector<unsigned> held = indices_of(painter.get_surface());
        const std::vector<unsigned> own = indices_of(source.get_surface());
        REQUIRE(std::count(own.begin(), own.end(), 5u) > 0);
        REQUIRE(std::count(own.begin(), own.end(), 7u) > 0);
        // Entry 5 stays 5, though its colour is entry 2's, whatever the mode.
        for (const blend_mode mode : modes) {
            CAPTURE(static_cast<int>(mode));
            restore(painter.get_surface(), start);
            REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, mode));
            CHECK(indices_of(painter.get_surface()) == own);
        }
        // The alpha test still comes first: entry 7 is translucent.
        restore(painter.get_surface(), start);
        REQUIRE(painter.set_alpha_test(true));
        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        REQUIRE(painter.set_alpha_test(false));
        const std::vector<unsigned> tested = indices_of(painter.get_surface());
        for (std::size_t k = 0; k < own.size(); ++k) {
            CHECK(tested[k] == (own[k] == 7u ? held[k] : own[k]));
        }
        // A table set looks the indices up, in place of the default one.
        restore(painter.get_surface(), start);
        index_table reversed;
        for (unsigned i = 0; i < 256; ++i) {
            for (unsigned under = 0; under < 256; ++under) {
                reversed.set(static_cast<uint8_t>(i), static_cast<uint8_t>(under), static_cast<uint8_t>(255 - i));
            }
        }
        REQUIRE(painter.set_draw_index_table(reversed));
        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        REQUIRE(painter.set_draw_index_table(std::nullopt));
        const std::vector<unsigned> looked_up = indices_of(painter.get_surface());
        for (std::size_t k = 0; k < own.size(); ++k) {
            CHECK(looked_up[k] == 255u - own[k]);
        }
        // A source palette that begins the surface's counts as the surface's.
        surface_renderer shorter(w, h, SDL_PIXELFORMAT_INDEX4MSB);
        {
            SDL_Palette* p = SDL_CreateSurfacePalette(shorter.get_surface());
            REQUIRE(p != nullptr);
            const SDL_Palette* full = SDL_GetSurfacePalette(painter.get_surface());
            REQUIRE(SDL_SetPaletteColors(p, full->colors, 0, p->ncolors));
        }
        fill_indices(shorter.get_surface(), 16, 4);
        restore(painter.get_surface(), start);
        REQUIRE(painter.blend_surface(shorter, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        CHECK(indices_of(painter.get_surface()) == indices_of(shorter.get_surface()));
        // A palette that differs anywhere goes by colour: entry 5 lands on entry 2, the first
        // entry of its colour.
        surface_renderer other(w, h, SDL_PIXELFORMAT_INDEX8);
        give_twin_palette(other.get_surface());
        {
            SDL_Palette* p = SDL_GetSurfacePalette(other.get_surface());
            SDL_Color changed = p->colors[200];
            changed.b = static_cast<Uint8>(changed.b ^ 1u);
            REQUIRE(SDL_SetPaletteColors(p, &changed, 200, 1));
        }
        fill_indices(other.get_surface(), 16, 2);
        REQUIRE(indices_of(other.get_surface()) == own);
        restore(painter.get_surface(), start);
        REQUIRE(painter.blend_surface(other, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        const std::vector<unsigned> by_colour = indices_of(painter.get_surface());
        for (std::size_t k = 0; k < own.size(); ++k) {
            CHECK(by_colour[k] == (own[k] == 5u ? 2u : own[k]));
        }
    }

    TEST_CASE("blend_surface_indices draws an indexed source by its indices, whatever its palette") {
        constexpr int w = 32;
        constexpr int h = 24;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_INDEX8);
        give_twin_palette(painter.get_surface());
        fill_indices(painter.get_surface(), 16, 1);
        // A grey ramp, nothing like the painter's palette; entry 7 translucent.
        surface_renderer source(w, h, SDL_PIXELFORMAT_INDEX8);
        {
            SDL_Palette* p = SDL_CreateSurfacePalette(source.get_surface());
            REQUIRE(p != nullptr);
            std::vector<SDL_Color> entries;
            for (int i = 0; i < 256; ++i) {
                entries.push_back(SDL_Color{static_cast<Uint8>(i), static_cast<Uint8>(i), static_cast<Uint8>(i), 255});
            }
            entries[7].a = 100;
            REQUIRE(SDL_SetPaletteColors(p, entries.data(), 0, 256));
        }
        fill_indices(source.get_surface(), 16, 2);
        const std::vector<uint8_t> start = bytes(painter.get_surface());
        const std::vector<unsigned> held = indices_of(painter.get_surface());
        const std::vector<unsigned> own = indices_of(source.get_surface());
        REQUIRE(std::count(own.begin(), own.end(), 7u) > 0);
        REQUIRE(std::count(own.begin(), own.end(), 3u) > 0);
        // By colour, as blend_surface draws it, the source would not keep its indices.
        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        REQUIRE(indices_of(painter.get_surface()) != own);
        // The indices go in as they are, whatever the draw blend mode and alpha mod.
        for (const blend_mode mode : modes) {
            CAPTURE(static_cast<int>(mode));
            restore(painter.get_surface(), start);
            REQUIRE(painter.set_draw_blend_mode(mode));
            REQUIRE(painter.set_draw_alpha_mod(128));
            REQUIRE(painter.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
            CHECK(indices_of(painter.get_surface()) == own);
        }
        REQUIRE(painter.set_draw_blend_mode(blend_mode::none));
        REQUIRE(painter.set_draw_alpha_mod(255));
        // The alpha test goes by the source palette's alpha: entry 7 is left out.
        restore(painter.get_surface(), start);
        REQUIRE(painter.set_alpha_test(true));
        REQUIRE(painter.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
        REQUIRE(painter.set_alpha_test(false));
        std::vector<unsigned> got = indices_of(painter.get_surface());
        for (std::size_t k = 0; k < own.size(); ++k) {
            CHECK(got[k] == (own[k] == 7u ? held[k] : own[k]));
        }
        // The colour key is left out.
        restore(painter.get_surface(), start);
        REQUIRE(SDL_SetSurfaceColorKey(source.get_surface(), true, 3));
        REQUIRE(painter.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
        REQUIRE(SDL_SetSurfaceColorKey(source.get_surface(), false, 0));
        got = indices_of(painter.get_surface());
        for (std::size_t k = 0; k < own.size(); ++k) {
            CHECK(got[k] == (own[k] == 3u ? held[k] : own[k]));
        }
        // A table set looks the indices up.
        restore(painter.get_surface(), start);
        index_table reversed;
        for (unsigned i = 0; i < 256; ++i) {
            for (unsigned under = 0; under < 256; ++under) {
                reversed.set(static_cast<uint8_t>(i), static_cast<uint8_t>(under), static_cast<uint8_t>(255 - i));
            }
        }
        REQUIRE(painter.set_draw_index_table(reversed));
        REQUIRE(painter.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
        REQUIRE(painter.set_draw_index_table(std::nullopt));
        got = indices_of(painter.get_surface());
        for (std::size_t k = 0; k < own.size(); ++k) {
            CHECK(got[k] == 255u - own[k]);
        }
        // The draw function is given the pixel's colour in the source's palette, its alpha
        // modded, and what it gives is drawn: here entry 9 of the painter's palette.
        restore(painter.get_surface(), start);
        const SDL_Palette* painted = SDL_GetSurfacePalette(painter.get_surface());
        const color nine{painted->colors[9].r, painted->colors[9].g, painted->colors[9].b, 255};
        bool given_right = true;
        REQUIRE(painter.set_draw_alpha_mod(128));
        REQUIRE(painter.set_draw_function([&](int x, int y, const color& from, const color&) {
            const auto i = static_cast<Uint8>(own[static_cast<std::size_t>(y * w + x)]);
            const auto a = static_cast<Uint8>((i == 7 ? 100 : 255) * 128 / 255);
            given_right = given_right && from.r == i && from.g == i && from.b == i && from.a == a;
            return nine;
        }));
        REQUIRE(painter.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
        REQUIRE(painter.set_draw_function({}));
        REQUIRE(painter.set_draw_alpha_mod(255));
        CHECK(given_right);
        got = indices_of(painter.get_surface());
        CHECK(std::count(got.begin(), got.end(), 9u) == static_cast<std::ptrdiff_t>(got.size()));
    }

    TEST_CASE("blend_surface_indices: an index the surface cannot hold goes by colour; direct ones are refused") {
        constexpr int w = 8;
        constexpr int h = 2;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_INDEX4MSB);
        give_twin_palette(painter.get_surface());
        surface_renderer source(w, h, SDL_PIXELFORMAT_INDEX8);
        {
            SDL_Palette* p = SDL_CreateSurfacePalette(source.get_surface());
            REQUIRE(p != nullptr);
            // Entry 20 is the painter's entry 3; the rest are grey.
            std::vector<SDL_Color> entries;
            for (int i = 0; i < 256; ++i) {
                entries.push_back(SDL_Color{static_cast<Uint8>(i), static_cast<Uint8>(i), static_cast<Uint8>(i), 255});
            }
            entries[20] = SDL_GetSurfacePalette(painter.get_surface())->colors[3];
            REQUIRE(SDL_SetPaletteColors(p, entries.data(), 0, 256));
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                put_index(source.get_surface(), x, y, x == 0 ? 20u : static_cast<unsigned>(x + 8));
            }
        }
        REQUIRE(painter.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
        const std::vector<unsigned> got = indices_of(painter.get_surface());
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                CAPTURE(x);
                CHECK(got[static_cast<std::size_t>(y * w + x)] == (x == 0 ? 3u : static_cast<unsigned>(x + 8)));
            }
        }
        // Both surfaces must be indexed, whatever the area drawn.
        surface_renderer direct(w, h, SDL_PIXELFORMAT_ARGB8888);
        CHECK_FALSE(painter.blend_surface_indices(direct, std::optional<rect_i>{}, point_i{0, 0}));
        CHECK_FALSE(direct.blend_surface_indices(source, std::optional<rect_i>{}, point_i{0, 0}));
        CHECK_FALSE(direct.blend_surface_indices(source, std::optional<rect_i>{rect_i{0, 0, 0, 0}}, point_i{0, 0}));
        CHECK_FALSE(painter.blend_surface_indices(direct, std::optional<rect_i>{}, point_i{w, h}));
    }

    TEST_CASE("blend_surface leaves out the source's colour key; a direct key matches the colour bits alone") {
        constexpr int w = 8;
        constexpr int h = 4;
        const color blue{0, 0, 255, 255};
        surface_renderer painter(w, h, SDL_PIXELFORMAT_ARGB8888);
        for (const SDL_PixelFormat format : {SDL_PIXELFORMAT_ARGB8888, SDL_PIXELFORMAT_XRGB8888, SDL_PIXELFORMAT_RGB24,
                                             SDL_PIXELFORMAT_BGR24, SDL_PIXELFORMAT_RGB565}) {
            CAPTURE(name_of(format));
            surface_renderer source(w, h, format);
            SDL_Surface* s = source.get_surface();
            // Brown in the even columns, green in the odd; the top row half transparent where the
            // format holds alpha. Brown's channels are not all ones in their low bits, as a 16-bit
            // format's key must be matched by its stored bits.
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const bool brown = x % 2 == 0;
                    REQUIRE(SDL_WriteSurfacePixel(s, x, y, brown ? 200 : 0, brown ? 90 : 255, brown ? 20 : 0,
                                                  y == 0 ? 128 : 255));
                }
            }
            for (const bool keyed : {true, false}) {
                CAPTURE(keyed);
                REQUIRE(painter.set_draw_color(blue));
                REQUIRE(painter.clear());
                REQUIRE(SDL_SetSurfaceColorKey(s, keyed, SDL_MapSurfaceRGBA(s, 200, 90, 20, 255)));
                REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        CAPTURE(x);
                        CAPTURE(y);
                        Uint8 r, g, b, a;
                        REQUIRE(SDL_ReadSurfacePixel(painter.get_surface(), x, y, &r, &g, &b, &a));
                        Uint8 sr, sg, sb, sa;
                        REQUIRE(SDL_ReadSurfacePixel(s, x, y, &sr, &sg, &sb, &sa));
                        if (x % 2 == 0 && keyed) {
                            CHECK((int{r} == 0 && int{g} == 0 && int{b} == 255 && int{a} == 255));
                        } else {
                            CHECK((r == sr && g == sg && b == sb && a == sa));
                        }
                    }
                }
            }
        }

        // An indexed key is an index, drawn onto another surface and onto the source itself.
        surface_renderer indexed(w, h, SDL_PIXELFORMAT_INDEX8);
        surface_renderer target(w, h, SDL_PIXELFORMAT_INDEX8);
        give_twin_palette(indexed.get_surface());
        give_twin_palette(target.get_surface());
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                put_index(indexed.get_surface(), x, y, x % 2 == 0 ? 3u : 4u);
                put_index(target.get_surface(), x, y, 9u);
            }
        }
        REQUIRE(SDL_SetSurfaceColorKey(indexed.get_surface(), true, 3));
        REQUIRE(target.blend_surface(indexed, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        for (int x = 0; x < w; ++x) {
            CAPTURE(x);
            CHECK(index_at(target.get_surface(), x, 1) == (x % 2 == 0 ? 9u : 4u));
        }
        // Onto itself, one column right: a column takes its left neighbour unless that is the key.
        REQUIRE(indexed.blend_surface(indexed, std::optional<rect_i>{rect_i{0, 0, w - 1, 1}}, point_i{1, 0},
                                      blend_mode::none));
        CHECK(index_at(indexed.get_surface(), 0, 0) == 3u);
        for (int x = 1; x < w; ++x) {
            CAPTURE(x);
            CHECK(index_at(indexed.get_surface(), x, 0) == 4u);
        }
    }

    TEST_CASE("the draw function comes before an index table, a draw index before the function") {
        surface_renderer painter(side, side, SDL_PIXELFORMAT_INDEX8);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        give_palette(s);
        fill_indices(s, 256, 3);
        const std::vector<unsigned> held = indices_of(s);
        const SDL_Color four = SDL_GetSurfacePalette(s)->colors[4];
        std::array<uint8_t, 256> nine{};
        nine.fill(9);
        REQUIRE(painter.set_draw_index_table(index_table::recolor(nine)));
        REQUIRE(painter.set_draw_function([&](int, int, const color&, const color&) {
            return color{four.r, four.g, four.b, four.a};
        }));
        REQUIRE(painter.fill_rect(rect_i{0, 0, 4, 4}));
        CHECK(index_at(s, 2, 2) == 4u);
        // So too for a blended surface's pixels, indexed or not, and a gradient's.
        surface_renderer indexed_source(4, 4, SDL_PIXELFORMAT_INDEX8);
        give_palette(indexed_source.get_surface());
        fill_indices(indexed_source.get_surface(), 256, 5);
        surface_renderer rgba_source(4, 4, SDL_PIXELFORMAT_ARGB8888);
        REQUIRE(rgba_source.set_draw_color(color{10, 200, 30, 255}));
        REQUIRE(rgba_source.clear());
        REQUIRE(painter.blend_surface(indexed_source, std::optional<rect_i>{}, point_i{4, 0}));
        REQUIRE(painter.blend_surface(rgba_source, std::optional<rect_i>{}, point_i{8, 0}));
        REQUIRE(painter.fill_rect_gradient(rect_i{12, 0, 4, 4}, color{1, 2, 3, 255}, color{90, 80, 70, 255},
                                           color{200, 10, 100, 255}, color{5, 250, 5, 255}));
        for (int x = 4; x < 16; ++x) {
            CAPTURE(x);
            CHECK(index_at(s, x, 2) == 4u);
        }
        REQUIRE(painter.set_draw_index(6));
        REQUIRE(painter.fill_rect(rect_i{0, 0, 4, 4}));
        CHECK(index_at(s, 2, 2) == 9u);
        REQUIRE(painter.reset_draw_index_table());
        REQUIRE(painter.fill_rect(rect_i{0, 0, 4, 4}));
        CHECK(index_at(s, 2, 2) == 6u);
        CHECK(index_at(s, 5, 5) == held[static_cast<std::size_t>(5 * side + 5)]);
    }

    TEST_CASE("an index table is for indexed surfaces, and gives only indices their format holds") {
        surface_renderer rgba(4, 4, SDL_PIXELFORMAT_ARGB8888);
        CHECK_FALSE(rgba.set_draw_index_table(index_table{}));
        CHECK(rgba.set_draw_index_table(std::nullopt));
        CHECK(rgba.get_draw_index_table() == nullptr);

        surface_renderer painter(side, side, SDL_PIXELFORMAT_INDEX4LSB);
        SDL_Surface* s = painter.get_surface();
        REQUIRE(s != nullptr);
        give_palette(s);
        // Past the format's indices, entries are never looked up.
        index_table table = *index_table::translucent(const_palette_ref(SDL_GetSurfacePalette(s)), 128);
        table.set(20, 3, 200);
        REQUIRE(painter.set_draw_index_table(table));
        const index_table accepted = table;
        table.set(1, 2, 16);
        CHECK_FALSE(painter.set_draw_index_table(table));
        // The refused table leaves the one set before.
        CHECK(*painter.get_draw_index_table() == accepted);
        fill_indices(s, 16, 4);
        const std::vector<unsigned> held = indices_of(s);
        REQUIRE(painter.set_draw_index(3));
        REQUIRE(painter.fill_rect(rect_i{0, 0, side, side}));
        const std::vector<unsigned> got = indices_of(s);
        const index_table& set = *painter.get_draw_index_table();
        int wrong = 0;
        for (std::size_t k = 0; k < got.size(); ++k) {
            wrong += got[k] == set(3, static_cast<uint8_t>(held[k])) ? 0 : 1;
        }
        CHECK(wrong == 0);
    }

    TEST_CASE("the index table makers match the colours they make to the palette") {
        SDL_Palette* palette = SDL_CreatePalette(16);
        REQUIRE(palette != nullptr);
        std::vector<SDL_Color> entries;
        std::mt19937 gen(21);
        std::uniform_int_distribution<int> byte(0, 255);
        for (int i = 0; i < 16; ++i) {
            const auto a = static_cast<Uint8>(i == 0 ? 0 : (i < 12 ? 255 : byte(gen)));
            entries.push_back(SDL_Color{static_cast<Uint8>(byte(gen)), static_cast<Uint8>(byte(gen)),
                                        static_cast<Uint8>(byte(gen)), a});
        }
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, 16));
        const const_palette_ref ref(palette);
        const auto each = [](const index_table& table, auto&& want) {
            int wrong = 0;
            for (unsigned src = 0; src < 256; ++src) {
                for (unsigned dst = 0; dst < 256; ++dst) {
                    const unsigned got = table(static_cast<uint8_t>(src), static_cast<uint8_t>(dst));
                    wrong += got == (src < 16 && dst < 16 ? want(src, dst) : dst) ? 0 : 1;
                }
            }
            return wrong;
        };
        auto translucent = index_table::translucent(ref, 100);
        REQUIRE(translucent);
        CHECK(each(*translucent, [&](unsigned src, unsigned dst) {
            channels from = of(entries[src]);
            from.a = from.a * 100 / 255;
            return nearest_index(palette, sdl_draw(from, of(entries[dst]), blend_mode::blend));
        }) == 0);
        const auto halve = [](const color& c) {
            return color{static_cast<uint8_t>(c.r / 2), static_cast<uint8_t>(c.g / 2), static_cast<uint8_t>(c.b / 2),
                         c.a};
        };
        auto shaded = index_table::shade(ref, halve);
        REQUIRE(shaded);
        CHECK(each(*shaded, [&](unsigned, unsigned dst) {
            return nearest_index(palette, of(halve(color{entries[dst].r, entries[dst].g, entries[dst].b,
                                                         entries[dst].a})));
        }) == 0);
        const auto mix = [](const color& src, const color& dst) {
            return color{src.r, dst.g, static_cast<uint8_t>((src.b + dst.b) / 2), 255};
        };
        auto mixed = index_table::from_function(ref, mix);
        REQUIRE(mixed);
        CHECK(each(*mixed, [&](unsigned src, unsigned dst) {
            const SDL_Color& p = entries[src];
            const SDL_Color& q = entries[dst];
            return nearest_index(palette, of(mix(color{p.r, p.g, p.b, p.a}, color{q.r, q.g, q.b, q.a})));
        }) == 0);
        // recolor knows no palette: every entry is the source's new index.
        std::array<uint8_t, 256> to{};
        for (std::size_t i = 0; i < to.size(); ++i) {
            to[i] = static_cast<uint8_t>(i * 7 + 1);
        }
        const index_table recolored = index_table::recolor(to);
        const index_table copied;
        int wrong = 0;
        for (unsigned src = 0; src < 256; ++src) {
            for (unsigned dst = 0; dst < 256; ++dst) {
                wrong += recolored(static_cast<uint8_t>(src), static_cast<uint8_t>(dst)) == to[src] ? 0 : 1;
                wrong += copied(static_cast<uint8_t>(src), static_cast<uint8_t>(dst)) == src ? 0 : 1;
                wrong += recolored.row(static_cast<uint8_t>(src))[dst] == to[src] ? 0 : 1;
            }
        }
        CHECK(wrong == 0);
        CHECK_FALSE(index_table::translucent(const_palette_ref(), 1));
        CHECK_FALSE(index_table::shade(const_palette_ref(), halve));
        CHECK_FALSE(index_table::from_function(const_palette_ref(), mix));
        SDL_DestroyPalette(palette);
    }

    TEST_CASE("a translucent table stores what drawing in blend with that alpha mod stores") {
        surface_renderer tabled(side, side, SDL_PIXELFORMAT_INDEX8);
        surface_renderer blended(side, side, SDL_PIXELFORMAT_INDEX8);
        give_palette(tabled.get_surface());
        give_palette(blended.get_surface());
        fill_indices(tabled.get_surface(), 256, 17);
        restore(blended.get_surface(), bytes(tabled.get_surface()));
        const SDL_Palette* palette = SDL_GetSurfacePalette(tabled.get_surface());
        auto table = index_table::translucent(const_palette_ref(palette), 90);
        REQUIRE(table);
        REQUIRE(tabled.set_draw_index_table(*table));
        REQUIRE(blended.set_draw_blend_mode(blend_mode::blend));
        REQUIRE(blended.set_draw_alpha_mod(90));
        for (const uint8_t index : {uint8_t{0}, uint8_t{40}, uint8_t{130}, uint8_t{255}}) {
            const SDL_Color& c = palette->colors[index];
            REQUIRE(tabled.set_draw_index(index));
            REQUIRE(blended.set_draw_color(color{c.r, c.g, c.b, c.a}));
            const rect_i area{index / 8, index / 16, 30, 20};
            REQUIRE(tabled.fill_rect(area));
            REQUIRE(blended.fill_rect(area));
        }
        CHECK(bytes(tabled.get_surface()) == bytes(blended.get_surface()));
    }

    TEST_CASE("the pixel modes are off at first and move with the renderer") {
        surface_renderer painter(8, 8, SDL_PIXELFORMAT_INDEX8);
        give_palette(painter.get_surface());
        CHECK_FALSE(*painter.get_alpha_test());
        CHECK(int{*painter.get_draw_alpha_mod()} == 255);
        CHECK_FALSE(static_cast<bool>(painter.get_draw_function()));
        CHECK_FALSE(painter.get_draw_index()->has_value());
        CHECK(painter.get_draw_index_table() == nullptr);
        REQUIRE(painter.set_alpha_test(true));
        REQUIRE(painter.set_draw_alpha_mod(7));
        REQUIRE(painter.set_draw_function([](int, int, const color& src, const color&) { return src; }));
        REQUIRE(painter.set_draw_index(4));
        REQUIRE(painter.set_draw_index_table(index_table::recolor({})));
        const auto kept = [](const surface_renderer& r) {
            CHECK(*r.get_alpha_test());
            CHECK(int{*r.get_draw_alpha_mod()} == 7);
            CHECK(static_cast<bool>(r.get_draw_function()));
            CHECK(**r.get_draw_index() == 4);
            CHECK(*r.get_draw_index_table() == index_table::recolor({}));
        };
        surface_renderer moved(std::move(painter));
        kept(moved);
        surface_renderer assigned(2, 2, SDL_PIXELFORMAT_ARGB8888);
        assigned = std::move(moved);
        kept(assigned);
        // A table moved from is still the table: moving one copies it.
        std::array<uint8_t, 256> to{};
        to.fill(6);
        index_table from = index_table::recolor(to);
        const index_table taken = std::move(from);
        CHECK(from == taken);
        CHECK(from(1, 2) == 6);
    }

    TEST_CASE("an indexed blended surface's index the surface does not hold is looked up by its colour") {
        constexpr int w = 32;
        constexpr int h = 16;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_INDEX4MSB);
        surface_renderer source(w, h, SDL_PIXELFORMAT_INDEX8);
        give_palette(painter.get_surface());
        give_palette(source.get_surface());
        fill_indices(painter.get_surface(), 16, 7);
        fill_indices(source.get_surface(), 256, 8);
        const std::vector<unsigned> held = indices_of(painter.get_surface());
        const std::vector<unsigned> own = indices_of(source.get_surface());
        const std::vector<channels> tint = colors_of(source.get_surface());
        REQUIRE(std::count_if(own.begin(), own.end(), [](unsigned i) { return i >= 16; }) > 0);
        // Entries past the 4-bit indices may give anything: they are never looked up.
        index_table table;
        table.set(20, 3, 200);
        table.set(200, 3, 250);
        REQUIRE(painter.set_draw_index_table(table));
        REQUIRE(painter.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::blend));
        const std::vector<unsigned> got = indices_of(painter.get_surface());
        const SDL_Palette* palette = SDL_GetSurfacePalette(painter.get_surface());
        int wrong = 0;
        for (std::size_t k = 0; k < got.size(); ++k) {
            const unsigned looked_up = own[k] < 16 ? own[k] : nearest_index(palette, tint[k]);
            wrong += got[k] == table(static_cast<uint8_t>(looked_up), static_cast<uint8_t>(held[k])) ? 0 : 1;
        }
        CHECK(wrong == 0);
    }

    TEST_CASE("the index table makers take palettes of up to 256 colours, and outlive an SDL session") {
        SDL_Palette* wide = SDL_CreatePalette(300);
        REQUIRE(wide != nullptr);
        const auto same_colour = [](const color& c) { return c; };
        const auto first = [](const color& src, const color&) { return src; };
        CHECK_FALSE(index_table::translucent(const_palette_ref(wide), 9));
        CHECK_FALSE(index_table::shade(const_palette_ref(wide), same_colour));
        CHECK_FALSE(index_table::from_function(const_palette_ref(wide), first));
        SDL_DestroyPalette(wide);
        SDL_Palette* palette = SDL_CreatePalette(256);
        REQUIRE(palette != nullptr);
        std::vector<SDL_Color> entries;
        for (int i = 0; i < 256; ++i) {
            entries.push_back(SDL_Color{static_cast<Uint8>(i), static_cast<Uint8>(i * 3), static_cast<Uint8>(255 - i),
                                        255});
        }
        REQUIRE(SDL_SetPaletteColors(palette, entries.data(), 0, 256));
        auto before = index_table::translucent(const_palette_ref(palette), 100);
        REQUIRE(before);
        // SDL frees what it knows of pixel formats when it quits; a table made after is the same.
        SDL_Quit();
        auto after = index_table::translucent(const_palette_ref(palette), 100);
        REQUIRE(after);
        CHECK(*before == *after);
        SDL_DestroyPalette(palette);
    }

    TEST_CASE("a draw function cannot draw with its renderer, or change what the draw reads") {
        constexpr int w = 32;
        constexpr int h = 24;
        const std::vector<point_i> corners{{2, 2}, {28, 4}, {16, 20}, {4, 14}};
        const std::array<draw_call, 2> draws{
            [&](surface_renderer& r) { return r.draw_polygon(corners); },
            // Its pixels are written, and the function called, once all its edges are traced.
            [&](surface_renderer& r) { return r.draw_polygon_aa(corners); },
        };
        for (std::size_t k = 0; k < draws.size(); ++k) {
            CAPTURE(k);
            // What the draw leaves, its draw function trying to call back into the renderer or not.
            const auto drawn = [&](bool calling_back) {
                surface_renderer painter(w, h, SDL_PIXELFORMAT_ARGB8888);
                REQUIRE(painter.set_draw_color(color{0, 0, 0, 255}));
                REQUIRE(painter.clear());
                REQUIRE(painter.set_draw_color(color{255, 255, 255, 255}));
                // Every call that draws, and every setter of state the draw reads as it goes.
                const point_i a{0, 0};
                const point_i b{6, 4};
                const std::vector<point_i> few{{0, 0}, {5, 0}, {5, 5}, {0, 5}};
                const color c{1, 2, 3, 255};
                const std::vector<std::function<expected<void, std::string>()>> call_backs{
                    [&] { return painter.set_draw_function({}); },
                    [&] { return painter.set_draw_index_table(std::nullopt); },
                    [&] { return painter.set_line_style(line_style::dotted(2.0f)); },
                    [&] { return painter.clear(); },
                    [&] { return painter.draw_point(a); },
                    [&] { return painter.draw_line(a, b); },
                    [&] { return painter.draw_line_solid(a, b); },
                    [&] { return painter.draw_line_aa(a, b); },
                    [&] { return painter.draw_line_dashed(a, b, 2.0f, 2.0f); },
                    [&] { return painter.draw_line_dotted(a, b, 2.0f); },
                    [&] { return painter.draw_line_thick(a, b, 3.0f); },
                    [&] { return painter.draw_line_thick_solid(a, b, 3.0f); },
                    [&] { return painter.draw_rect(rect_i{1, 1, 4, 4}); },
                    [&] { return painter.fill_rect(rect_i{1, 1, 4, 4}); },
                    [&] { return painter.draw_arrow(a, b); },
                    [&] { return painter.draw_cross(b); },
                    [&] { return painter.draw_circle(b, 3); },
                    [&] { return painter.fill_circle(b, 3); },
                    [&] { return painter.draw_ellipse(b, 4, 2); },
                    [&] { return painter.fill_ellipse(b, 4, 2); },
                    [&] { return painter.draw_ellipse_arc(b, 4, 2, 0.0f, 90.0f); },
                    [&] { return painter.draw_bezier_quad(a, b, point_i{9, 0}); },
                    [&] { return painter.draw_bezier_cubic(a, b, point_i{9, 0}, point_i{9, 9}); },
                    [&] { return painter.draw_bspline(few); },
                    [&] { return painter.draw_catmull_rom(few); },
                    [&] { return painter.draw_curve([](float t) { return point_f{5.0f * t, 3.0f * t}; }); },
                    [&] { return painter.draw_polygon(few); },
                    [&] { return painter.fill_polygon(few); },
                    [&] { return painter.draw_polygon_aa(few); },
                    [&] { return painter.blend_surface(painter, std::optional<rect_i>{}, point_i{0, 0}); },
                    [&] { return painter.fill_rect_gradient(rect_i{1, 1, 4, 4}, c, c, c, c); },
                };
                int refused = 0;
                int calls = 0;
                REQUIRE(painter.set_draw_function([&](int, int, const color& src, const color&) {
                    ++calls;
                    if (calling_back) {
                        for (std::size_t i = 0; i < call_backs.size(); ++i) {
                            if (!call_backs[i]()) {
                                ++refused;
                            } else {
                                FAIL_CHECK("call back ", i, " was not refused");
                            }
                        }
                    }
                    return src;
                }));
                REQUIRE(draws[k](painter));
                CHECK(calls > 0);
                CHECK(refused == (calling_back ? static_cast<int>(call_backs.size()) * calls : 0));
                std::vector<unsigned> out;
                for (const channels& p : colors_of(painter.get_surface())) {
                    out.push_back(p.r << 24 | p.g << 16 | p.b << 8 | p.a);
                }
                // The renderer draws again once the draw is done.
                CHECK(static_cast<bool>(painter.get_draw_function()));
                REQUIRE(painter.set_draw_function({}));
                CHECK(painter.draw_point(point_i{1, 1}));
                return out;
            };
            // The draw went on whole.
            CHECK(drawn(true) == drawn(false));
        }
    }

    TEST_CASE("a draw function can draw on another renderer, with a draw function of its own") {
        constexpr int w = 24;
        constexpr int h = 16;
        surface_renderer painter(w, h, SDL_PIXELFORMAT_ARGB8888);
        surface_renderer other(w, h, SDL_PIXELFORMAT_ARGB8888);
        for (surface_renderer* r : {&painter, &other}) {
            REQUIRE(r->set_draw_color(color{0, 0, 0, 255}));
            REQUIRE(r->clear());
        }
        REQUIRE(painter.set_draw_color(color{255, 255, 255, 255}));
        REQUIRE(other.set_draw_color(color{255, 0, 0, 255}));
        int inner = 0;
        REQUIRE(other.set_draw_function([&](int, int, const color& src, const color&) {
            ++inner;
            return src;
        }));
        int calls = 0;
        int drew = 0;
        REQUIRE(painter.set_draw_function([&](int x, int y, const color& src, const color&) {
            ++calls;
            drew += other.draw_point(point_i{x, y}) ? 1 : 0;
            return src;
        }));
        const draw_call fill = [](surface_renderer& r) { return r.fill_rect(rect_i{2, 2, 10, 6}); };
        REQUIRE(fill(painter));
        CHECK(calls == 60);
        CHECK(drew == calls);
        CHECK(inner == calls);
        // Each renderer holds the rectangle, in its own colour.
        std::vector<unsigned> mine;
        std::vector<unsigned> theirs;
        for (const channels& p : colors_of(painter.get_surface())) {
            mine.push_back(p.g);
        }
        for (const channels& p : colors_of(other.get_surface())) {
            theirs.push_back(p.r);
        }
        CHECK(mine == reference(w, h, fill));
        CHECK(theirs == reference(w, h, fill));
    }
}

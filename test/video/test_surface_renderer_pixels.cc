// surface_renderer's pixels: each format read and written as SDL reads and writes it, and
// each blend mode worked out as SDL's software renderer works it out.

#include <doctest/doctest.h>

#include <sdlpp/video/surface_renderer.hh>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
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
    void fill_destination(SDL_Surface* s) {
        std::mt19937 gen(11);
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

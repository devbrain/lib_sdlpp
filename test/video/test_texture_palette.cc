/**
 * @file test_texture_palette.cc
 * @brief Palette operations, and textures that share a palette.
 *
 * The texture checks run on the software renderer, and on the window's renderer when a window
 * can be made: the one the drivers chosen at run time give, OpenGL with SDL_VIDEO_DRIVER=offscreen
 * and SDL_RENDER_DRIVER=opengl.
 */

#include <doctest/doctest.h>

#include <sdlpp/video/palette.hh>
#include <sdlpp/video/renderer.hh>
#include <sdlpp/video/surface.hh>
#include <sdlpp/video/texture.hh>
#include <sdlpp/video/window.hh>

#include <SDL3/SDL.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sdlpp;

namespace {
    // A colour as text, so that a failed comparison shows it.
    std::string text(const color& c) {
        return "{" + std::to_string(c.r) + ", " + std::to_string(c.g) + ", " + std::to_string(c.b) + ", "
               + std::to_string(c.a) + "}";
    }

    // A colour for each index, told apart by red alone.
    color tone(int i) {
        return color{static_cast <std::uint8_t>(i * 37 % 256), static_cast <std::uint8_t>(255 - i * 11 % 256),
                     static_cast <std::uint8_t>(i * 5 % 256), 255};
    }

    std::vector <color> tones(int count) {
        std::vector <color> out;
        for (int i = 0; i < count; ++i) {
            out.push_back(tone(i));
        }
        return out;
    }

    palette palette_of(const std::vector <color>& colours) {
        auto made = palette::create(static_cast <int>(colours.size()));
        REQUIRE(made.has_value());
        REQUIRE(made->set_colors(colours).has_value());
        return std::move(*made);
    }

    // An indexed surface of @p format whose pixel (x, y) holds indices[y * w + x], packed here
    // bit by bit, the first pixel of a byte in its low bits for the LSB formats.
    surface indexed(pixel_format_enum format, int w, int h, const std::vector <int>& indices) {
        auto made = surface::create_rgb(w, h, format);
        REQUIRE(made.has_value());
        SDL_Surface* raw = made->get();
        const int bits = SDL_BITSPERPIXEL(raw->format);
        const bool lsb_first = SDL_PIXELORDER(raw->format) == SDL_BITMAPORDER_4321;
        auto* bytes = static_cast <std::uint8_t*>(raw->pixels);
        std::memset(bytes, 0, static_cast <std::size_t>(raw->pitch) * static_cast <std::size_t>(h));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const int bit = x * bits;
                const int shift = lsb_first ? bit % 8 : 8 - bits - bit % 8;
                bytes[y * raw->pitch + bit / 8] |= static_cast <std::uint8_t>(indices[static_cast <std::size_t>(
                    y * w + x)] << shift);
            }
        }
        return std::move(*made);
    }

    // The channel exactly between @p a and @p b by @p amount out of 255, to nearest; never half
    // way between two values, as 255 is odd.
    std::uint8_t exact_mix(std::uint8_t a, std::uint8_t b, int amount) {
        const double sum = a * (255.0 - amount) + b * static_cast <double>(amount);
        return static_cast <std::uint8_t>(std::lround(sum / 255.0));
    }

    color exact_mix(const color& a, const color& b, int amount) {
        return color{exact_mix(a.r, b.r, amount), exact_mix(a.g, b.g, amount), exact_mix(a.b, b.b, amount),
                     exact_mix(a.a, b.a, amount)};
    }
}

TEST_SUITE("palette operations") {
    TEST_CASE("cycle turns a range round, either way, by any number of steps") {
        const std::vector <color> start = tones(8);
        // Entries 2 to 5 after turning by steps: the colour at 2 + i moves to 2 + (i + steps) mod 4.
        const auto turned = [&](int steps) {
            std::vector <color> out = start;
            const int turn = ((steps % 4) + 4) % 4;
            for (int i = 0; i < 4; ++i) {
                out[static_cast <std::size_t>(2 + (i + turn) % 4)] = start[static_cast <std::size_t>(2 + i)];
            }
            return out;
        };
        for (const int steps : {1, -1, 2, 3, 4, 5, -5, 0, 1001, INT_MAX, INT_MIN}) {
            CAPTURE(steps);
            palette pal = palette_of(start);
            REQUIRE(pal.cycle(2, 5, steps).has_value());
            CHECK(pal.to_vector() == turned(steps));
        }
        palette pal = palette_of(start);
        REQUIRE(pal.cycle(2, 5).has_value());
        CHECK(pal.to_vector()[3] == start[2]);
        CHECK(pal.to_vector()[2] == start[5]);
        // A range of one entry, and the whole palette.
        REQUIRE(pal.cycle(4, 4, 3).has_value());
        CHECK(pal.to_vector() == turned(1));
        palette whole = palette_of(start);
        REQUIRE(whole.cycle(0, 7, 1).has_value());
        CHECK(whole.to_vector()[0] == start[7]);
        CHECK(whole.to_vector()[7] == start[6]);
    }

    TEST_CASE("cycle refuses a range that is not in the palette, and leaves it as it was") {
        const std::vector <color> start = tones(8);
        palette pal = palette_of(start);
        CHECK_FALSE(pal.cycle(-1, 3).has_value());
        CHECK_FALSE(pal.cycle(0, 8).has_value());
        CHECK_FALSE(pal.cycle(5, 4).has_value());
        CHECK_FALSE(pal.cycle(INT_MIN, INT_MAX).has_value());
        CHECK(pal.to_vector() == start);
        CHECK_FALSE(palette_ref{}.cycle(0, 0).has_value());
        CHECK_FALSE(palette{}.cycle(0, 0).has_value());
    }

    TEST_CASE("copy_from writes a palette's colours from an entry on, where they fit") {
        const std::vector <color> start = tones(8);
        const palette three = palette_of({color{1, 2, 3, 4}, color{5, 6, 7, 8}, color{9, 10, 11, 12}});
        palette pal = palette_of(start);
        REQUIRE(pal.copy_from(three, 4).has_value());
        std::vector <color> expected_colours = start;
        expected_colours[4] = three.get_color(0);
        expected_colours[5] = three.get_color(1);
        expected_colours[6] = three.get_color(2);
        CHECK(pal.to_vector() == expected_colours);
        // Up to the last entry.
        REQUIRE(pal.copy_from(three, 5).has_value());
        CHECK(pal.to_vector()[7] == three.get_color(2));
        CHECK(pal.to_vector()[4] == three.get_color(0));
        // From the first, by default.
        REQUIRE(pal.copy_from(three).has_value());
        CHECK(pal.to_vector()[0] == three.get_color(0));

        const std::vector <color> before = pal.to_vector();
        CHECK_FALSE(pal.copy_from(three, 6).has_value());
        CHECK_FALSE(pal.copy_from(three, -1).has_value());
        CHECK_FALSE(pal.copy_from(three, 9).has_value());
        CHECK_FALSE(pal.copy_from(three, INT_MAX).has_value());
        CHECK_FALSE(pal.copy_from(palette_of(tones(9))).has_value());
        CHECK_FALSE(pal.copy_from(const_palette_ref{}).has_value());
        CHECK(pal.to_vector() == before);
        CHECK_FALSE(palette_ref{}.copy_from(three).has_value());

        // Itself.
        REQUIRE(pal.copy_from(pal).has_value());
        CHECK(pal.to_vector() == before);
    }

    TEST_CASE("mix gives from at 0, to at 255, and each channel rounded to nearest between") {
        const std::vector <color> from_colours{color{0, 0, 0, 255}, color{255, 128, 10, 0}, color{17, 200, 99, 31},
                                               color{3, 254, 1, 128}};
        const std::vector <color> to_colours{color{255, 255, 255, 255}, color{0, 129, 11, 255}, color{200, 17, 100, 30},
                                             color{3, 0, 255, 128}};
        const palette from = palette_of(from_colours);
        const palette to = palette_of(to_colours);
        palette live = palette_of(tones(4));
        for (int amount = 0; amount <= 255; ++amount) {
            CAPTURE(amount);
            REQUIRE(live.mix(from, to, static_cast <std::uint8_t>(amount)).has_value());
            for (std::size_t i = 0; i < 4; ++i) {
                CAPTURE(i);
                CHECK(live.get_color(i) == exact_mix(from_colours[i], to_colours[i], amount));
            }
        }
        REQUIRE(live.mix(from, to, 0).has_value());
        CHECK(live.to_vector() == from_colours);
        REQUIRE(live.mix(from, to, 255).has_value());
        CHECK(live.to_vector() == to_colours);
        // The sources stay as they were.
        CHECK(from.to_vector() == from_colours);
        CHECK(to.to_vector() == to_colours);
    }

    TEST_CASE("mix with a colour fades to or from it, with no palette of it") {
        const std::vector <color> art = tones(6);
        const palette source = palette_of(art);
        const color black{0, 0, 0, 255};
        palette live = palette_of(tones(6));
        for (int amount = 0; amount <= 255; amount += 5) {
            CAPTURE(amount);
            // A fade in: black first, the picture's colours at the end.
            REQUIRE(live.mix(source, black, static_cast <std::uint8_t>(255 - amount)).has_value());
            for (std::size_t i = 0; i < art.size(); ++i) {
                CHECK(live.get_color(i) == exact_mix(art[i], black, 255 - amount));
            }
        }
        REQUIRE(live.mix(source, black, 255).has_value());
        CHECK(live.to_vector() == std::vector <color>(art.size(), black));
        REQUIRE(live.mix(source, color{9, 9, 9, 0}, 0).has_value());
        CHECK(live.to_vector() == art);
        // Each channel toward its own: a red dusk, its alpha too.
        const color dusk{200, 40, 10, 128};
        REQUIRE(live.mix(source, dusk, 77).has_value());
        for (std::size_t i = 0; i < art.size(); ++i) {
            CHECK(live.get_color(i) == exact_mix(art[i], dusk, 77));
        }
        REQUIRE(live.mix(source, dusk, 255).has_value());
        CHECK(live.to_vector() == std::vector <color>(art.size(), dusk));
    }

    TEST_CASE("mix may write into a palette it reads") {
        const std::vector <color> a = tones(5);
        std::vector <color> b;
        for (int i = 0; i < 5; ++i) {
            b.push_back(tone(i + 100));
        }
        const palette other = palette_of(b);
        palette live = palette_of(a);
        REQUIRE(live.mix(live, other, 100).has_value());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CHECK(live.get_color(i) == exact_mix(a[i], b[i], 100));
        }
        live = palette_of(a);
        REQUIRE(live.mix(other, live, 100).has_value());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CHECK(live.get_color(i) == exact_mix(b[i], a[i], 100));
        }
        live = palette_of(a);
        REQUIRE(live.mix(live, color{0, 0, 0, 0}, 51).has_value());
        for (std::size_t i = 0; i < a.size(); ++i) {
            CHECK(live.get_color(i) == exact_mix(a[i], color{0, 0, 0, 0}, 51));
        }
    }

    TEST_CASE("mix refuses palettes of other sizes, and invalid ones, and leaves the palette as it was") {
        const palette four = palette_of(tones(4));
        const palette five = palette_of(tones(5));
        palette live = palette_of(tones(4));
        REQUIRE(live.set_color(0, color{7, 7, 7, 7}).has_value());
        const std::vector <color> before = live.to_vector();
        CHECK_FALSE(live.mix(four, five, 9).has_value());
        CHECK_FALSE(live.mix(five, four, 9).has_value());
        CHECK_FALSE(live.mix(five, color{}, 9).has_value());
        CHECK_FALSE(live.mix(const_palette_ref{}, four, 9).has_value());
        CHECK_FALSE(live.mix(four, const_palette_ref{}, 9).has_value());
        CHECK_FALSE(live.mix(const_palette_ref{}, color{}, 9).has_value());
        CHECK(live.to_vector() == before);
        CHECK_FALSE(palette_ref{}.mix(four, four, 9).has_value());
        CHECK_FALSE(palette_ref{}.mix(four, color{}, 9).has_value());
    }

    TEST_CASE("set_colors refuses a run past the palette's end, however far") {
        const std::vector <color> two{color{1, 1, 1, 1}, color{2, 2, 2, 2}};
        palette pal = palette_of(tones(8));
        const std::vector <color> before = pal.to_vector();
        CHECK_FALSE(pal.set_colors(two, 7).has_value());
        CHECK_FALSE(pal.set_colors(two, 9).has_value());
        CHECK_FALSE(pal.set_colors(two, -1).has_value());
        CHECK_FALSE(pal.set_colors(two, INT_MAX).has_value());
        CHECK_FALSE(pal.ref().set_colors(two, INT_MAX).has_value());
        CHECK(pal.to_vector() == before);
        REQUIRE(pal.set_colors(two, 6).has_value());
        CHECK(pal.get_color(7) == two[1]);
        // No colours at the end: nothing to set, as copy_from takes it.
        CHECK(pal.set_colors(std::vector <color>{}, 8).has_value());
        CHECK_FALSE(pal.set_colors(std::vector <color>{}, 9).has_value());
    }

    TEST_CASE("each operation changes the palette once, so a texture uploads it once") {
        palette pal = palette_of(tones(8));
        const palette other = palette_of(tones(8));
        const auto changes = [&](auto&& operation) {
            const Uint32 before = pal.get()->version;
            REQUIRE(operation().has_value());
            return pal.get()->version - before;
        };
        CHECK(changes([&] { return pal.cycle(1, 6, 2); }) == 1);
        CHECK(changes([&] { return pal.cycle(1, 6, 6); }) == 0);
        CHECK(changes([&] { return pal.copy_from(palette_of(tones(3)), 2); }) == 1);
        CHECK(changes([&] { return pal.mix(other, other, 9); }) == 1);
        CHECK(changes([&] { return pal.mix(other, color{}, 9); }) == 1);
        CHECK(changes([&] { return pal.set_colors(tones(8)); }) == 1);
        CHECK(changes([&] { return pal.set_colors(std::vector <color>{}, 3); }) == 0);
    }

    TEST_CASE("a palette is viewed mutably unless it is const") {
        struct views {
            static int of(palette_ref) { return 1; }
            static int of(const_palette_ref) { return 2; }
        };
        palette pal = palette_of(tones(2));
        CHECK(views::of(pal) == 1);
        CHECK(views::of(std::as_const(pal)) == 2);
        const_palette_ref read = std::as_const(pal);
        CHECK(read.get() == pal.get());
        const_palette_ref also = pal;
        CHECK(also.get() == pal.get());
        static_assert(!std::is_convertible_v <const palette&, palette_ref>);
        static_assert(std::is_convertible_v <const palette&, const_palette_ref>);
        static_assert(std::is_convertible_v <palette&, const_palette_ref>);
        struct own_palette : palette {};
        static_assert(!std::is_convertible_v <const own_palette&, palette_ref>);
        static_assert(std::is_convertible_v <const own_palette&, const_palette_ref>);
        static_assert(std::is_convertible_v <own_palette&, palette_ref>);
    }

    TEST_CASE("the operations change a surface's palette through its reference") {
        surface s = indexed(pixel_format_enum::INDEX8, 2, 1, {0, 1});
        // The surface shares the palette it is given: its own, apart from start.
        const palette start = palette_of(tones(4));
        REQUIRE(s.set_palette(palette_of(tones(4))).has_value());
        palette_ref pal = s.get_palette();
        REQUIRE(pal.cycle(0, 3).has_value());
        CHECK(s.get_palette().get_color(1) == tone(0));
        REQUIRE(pal.mix(start, color{0, 0, 0, 255}, 255).has_value());
        CHECK(s.get_palette().get_color(2) == color{0, 0, 0, 255});
        REQUIRE(pal.copy_from(start).has_value());
        CHECK(s.get_palette().to_vector() == tones(4));
    }
}

#if SDL_VERSION_ATLEAST(3, 4, 0)
namespace {
    constexpr int stage_w = 32;
    constexpr int stage_h = 16;

    // A renderer to draw textures with, and what it draws on.
    struct stage {
        std::string name;
        surface target;
        window win;
        renderer r;
    };

    std::vector <std::unique_ptr <stage>> stages() {
        std::vector <std::unique_ptr <stage>> out;
        {
            auto s = std::make_unique <stage>();
            auto target = surface::create_rgb(stage_w, stage_h, pixel_format_enum::RGBA8888);
            REQUIRE(target.has_value());
            s->target = std::move(*target);
            auto r = renderer::create_software(s->target.get());
            REQUIRE(r.has_value());
            s->r = std::move(*r);
            s->name = "software";
            out.push_back(std::move(s));
        }
        auto win = window::create("texture palette", stage_w, stage_h);
        if (!win) {
            MESSAGE("No window, so only the software renderer: ", win.error());
            return out;
        }
        auto s = std::make_unique <stage>();
        s->win = std::move(*win);
        auto r = renderer::create(s->win);
        if (!r) {
            MESSAGE("No window renderer, so only the software renderer: ", r.error());
            return out;
        }
        s->r = std::move(*r);
        s->name = std::string("window ") + SDL_GetRendererName(s->r.get());
        out.push_back(std::move(s));
        return out;
    }

    // The colours the renderer's target holds, row by row.
    std::vector <color> shot(const renderer& r) {
        auto pixels = r.read_pixels();
        REQUIRE(pixels.has_value());
        std::vector <color> out;
        for (int y = 0; y < stage_h; ++y) {
            for (int x = 0; x < stage_w; ++x) {
                auto c = pixels->get_pixel(x, y);
                REQUIRE(c.has_value());
                out.push_back(*c);
            }
        }
        return out;
    }

    color at(const std::vector <color>& pixels, int x, int y) {
        return pixels[static_cast <std::size_t>(y * stage_w + x)];
    }

    void clear(renderer& r, const color& c) {
        REQUIRE(r.set_draw_color(c).has_value());
        REQUIRE(r.clear().has_value());
    }

    // Draws @p t at its size, unfiltered: linear filtering on GLES2 samples a little off the texels'
    // centres, and mixes in their neighbours.
    void draw(renderer& r, texture& t, int x, int y) {
        REQUIRE(t.set_scale_mode(scale_mode::nearest).has_value());
        auto size = t.get_size();
        REQUIRE(size.has_value());
        REQUIRE(r.copy(t, std::nullopt, rect_i{x, y, size->width, size->height}).has_value());
    }

    // The colours drawn where @p t was drawn at (x, y): the palette's colour of each index.
    void check_drawn(const std::vector <color>& pixels, int x0, int y0, int w, int h, const std::vector <int>& indices,
                     const_palette_ref pal) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const auto index = static_cast <std::size_t>(indices[static_cast <std::size_t>(y * w + x)]);
                CAPTURE(x);
                CAPTURE(y);
                CHECK(text(at(pixels, x0 + x, y0 + y)) == text(pal.get_color(index)));
            }
        }
    }

    std::vector <int> pattern(int w, int h, int count) {
        std::vector <int> out;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                out.push_back((x * 3 + y * 5) % count);
            }
        }
        return out;
    }
}

TEST_SUITE("texture palette") {
    TEST_CASE("an indexed texture is made with its palette") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            palette pal = palette_of(tones(16));
            CHECK_FALSE(texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 4, 4).has_value());
            CHECK_FALSE(texture::create(r, pixel_format_enum::INDEX4MSB, texture_access::static_access, 4, 4)
                            .has_value());

            auto made = texture::create(r, pixel_format_enum::INDEX8, texture_access::streaming, 4, 4, pal);
            REQUIRE(made.has_value());
            CHECK(made->get_palette().get() == pal.get());
            CHECK(std::as_const(*made).get_palette().get() == pal.get());

            CHECK_FALSE(texture::create(r, pixel_format_enum::RGBA8888, texture_access::static_access, 4, 4, pal)
                            .has_value());
            CHECK_FALSE(texture::create(r, pixel_format_enum::INDEX4MSB, texture_access::static_access, 4, 4, pal)
                            .has_value());
            CHECK_FALSE(texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 4, 4,
                                        palette_ref{}).has_value());
            palette too_many = palette_of(tones(257));
            const auto refused = texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 4, 4,
                                                 too_many);
            REQUIRE_FALSE(refused.has_value());
            CHECK(refused.error().find("257 colours") != std::string::npos);
            CHECK_FALSE(texture::create(r, pixel_format_enum::INDEX8, texture_access::target, 4, 4, pal).has_value());
            CHECK_FALSE(texture::create(renderer{}, pixel_format_enum::INDEX8, texture_access::static_access, 4, 4, pal)
                            .has_value());
            // A whole 256-colour palette.
            palette full = palette_of(tones(256));
            CHECK(texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 4, 4, full)
                      .has_value());
        }
    }

    TEST_CASE("a texture made from an indexed surface shares its palette") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            const std::vector <int> indices = pattern(7, 3, 4);
            surface s = indexed(pixel_format_enum::INDEX8, 7, 3, indices);
            REQUIRE(s.set_palette(palette_of(tones(4))).has_value());
            auto tex = texture::create_indexed(r, s);
            REQUIRE(tex.has_value());
            CHECK(tex->get_palette().get() == s.get_palette().get());
            CHECK(tex->get_blend_mode() == blend_mode::none);

            clear(r, color{0, 0, 0, 255});
            draw(r, *tex, 2, 1);
            check_drawn(shot(r), 2, 1, 7, 3, indices, s.get_palette());

            REQUIRE(s.get_palette().set_color(1, color{250, 1, 2, 255}).has_value());
            draw(r, *tex, 2, 1);
            const auto after = shot(r);
            check_drawn(after, 2, 1, 7, 3, indices, s.get_palette());
            CHECK(at(after, 2, 2) == color{250, 1, 2, 255}); // the picture's (0, 1) holds index 5 % 4 = 1
        }
    }

    TEST_CASE("indices of 1, 2 and 4 bits are widened exactly, in either bit order") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            for (const pixel_format_enum format : {pixel_format_enum::INDEX1LSB, pixel_format_enum::INDEX1MSB,
                                                   pixel_format_enum::INDEX2LSB, pixel_format_enum::INDEX2MSB,
                                                   pixel_format_enum::INDEX4LSB, pixel_format_enum::INDEX4MSB,
                                                   pixel_format_enum::INDEX8}) {
                const std::string format_name = SDL_GetPixelFormatName(static_cast <SDL_PixelFormat>(format));
                CAPTURE(format_name);
                const int count = std::min(1 << SDL_BITSPERPIXEL(static_cast <SDL_PixelFormat>(format)), 16);
                constexpr int w = 13;
                constexpr int h = 3;
                const std::vector <int> indices = pattern(w, h, count);
                surface s = indexed(format, w, h, indices);
                const palette pal = palette_of(tones(count));
                REQUIRE(s.set_palette(pal).has_value());
                for (const bool own : {true, false}) {
                    CAPTURE(own);
                    palette other = palette_of(tones(count));
                    auto tex = own ? texture::create_indexed(r, s) : texture::create_indexed(r, s, other);
                    REQUIRE(tex.has_value());
                    clear(r, color{0, 0, 0, 255});
                    draw(r, *tex, 1, 2);
                    check_drawn(shot(r), 1, 2, w, h, indices, pal);
                }
            }
        }
    }

    TEST_CASE("textures sharing a palette all change with it") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            palette live = palette_of(tones(8));
            const std::vector <int> indices = pattern(5, 4, 8);
            // Two pictures that bring their own colours, and an empty streaming texture.
            surface a = indexed(pixel_format_enum::INDEX8, 5, 4, indices);
            REQUIRE(a.set_palette(palette_of(std::vector <color>(8, color{1, 1, 1, 255}))).has_value());
            surface b = indexed(pixel_format_enum::INDEX4MSB, 5, 4, indices);
            REQUIRE(b.set_palette(palette_of(std::vector <color>(16, color{2, 2, 2, 255}))).has_value());
            auto ta = texture::create_indexed(r, a, live);
            auto tb = texture::create_indexed(r, b, live);
            auto tc = texture::create(r, pixel_format_enum::INDEX8, texture_access::streaming, 5, 4, live);
            REQUIRE(ta.has_value());
            REQUIRE(tb.has_value());
            REQUIRE(tc.has_value());
            {
                auto locked = tc->lock();
                REQUIRE(locked.has_value());
                auto* rows = static_cast <std::uint8_t*>(locked->first);
                for (int y = 0; y < 4; ++y) {
                    for (int x = 0; x < 5; ++x) {
                        rows[y * locked->second + x] = static_cast <std::uint8_t>(indices[static_cast <std::size_t>(
                            y * 5 + x)]);
                    }
                }
                tc->unlock();
            }
            CHECK(ta->get_palette().get() == live.get());
            CHECK(tb->get_palette().get() == live.get());
            CHECK(tc->get_palette().get() == live.get());

            const auto draw_all = [&] {
                clear(r, color{0, 0, 0, 255});
                draw(r, *ta, 0, 0);
                draw(r, *tb, 8, 0);
                draw(r, *tc, 16, 0);
                return shot(r);
            };
            auto pixels = draw_all();
            for (const int x : {0, 8, 16}) {
                check_drawn(pixels, x, 0, 5, 4, indices, live);
            }
            REQUIRE(live.mix(live, color{255, 255, 255, 255}, 200).has_value());
            pixels = draw_all();
            for (const int x : {0, 8, 16}) {
                check_drawn(pixels, x, 0, 5, 4, indices, live);
            }
            CHECK(at(pixels, 0, 0) == exact_mix(tone(0), color{255, 255, 255, 255}, 200));
        }
    }

    TEST_CASE("each draw shows the palette of its moment") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            palette live = palette_of(tones(4));
            const std::vector <int> indices = pattern(6, 5, 4);
            surface s = indexed(pixel_format_enum::INDEX8, 6, 5, indices);
            auto tex = texture::create_indexed(r, s, live);
            REQUIRE(tex.has_value());
            clear(r, color{0, 0, 0, 255});
            draw(r, *tex, 0, 0);
            const std::vector <color> before = live.to_vector();
            REQUIRE(live.cycle(0, 3).has_value());
            draw(r, *tex, 10, 0);
            const auto pixels = shot(r);
            check_drawn(pixels, 0, 0, 6, 5, indices, palette_of(before));
            check_drawn(pixels, 10, 0, 6, 5, indices, live);
        }
    }

    TEST_CASE("an entry of alpha 0 shows what is below, the texture blended") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            std::vector <color> colours = tones(4);
            colours[0].a = 0;
            palette see_through = palette_of(colours);
            const std::vector <int> indices = pattern(6, 3, 4);
            surface s = indexed(pixel_format_enum::INDEX8, 6, 3, indices);
            REQUIRE(s.set_palette(see_through).has_value());
            auto tex = texture::create_indexed(r, s);
            REQUIRE(tex.has_value());
            CHECK(tex->get_blend_mode() == blend_mode::blend);
            const color below{0, 255, 0, 255};
            clear(r, below);
            draw(r, *tex, 3, 3);
            const auto pixels = shot(r);
            for (int y = 0; y < 3; ++y) {
                for (int x = 0; x < 6; ++x) {
                    const int index = indices[static_cast <std::size_t>(y * 6 + x)];
                    CAPTURE(x);
                    CAPTURE(y);
                    CHECK(at(pixels, 3 + x, 3 + y) == (index == 0 ? below : colours[static_cast <std::size_t>(index)]));
                }
            }
            // Opaque palettes leave the texture unblended, whichever way it is made.
            palette opaque = palette_of(tones(4));
            auto plain = texture::create_indexed(r, s, opaque);
            REQUIRE(plain.has_value());
            CHECK(plain->get_blend_mode() == blend_mode::none);
            auto empty = texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 2, 2, opaque);
            REQUIRE(empty.has_value());
            CHECK(empty->get_blend_mode() == blend_mode::none);
            auto blended = texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 2, 2,
                                           see_through);
            REQUIRE(blended.has_value());
            CHECK(blended->get_blend_mode() == blend_mode::blend);
            // Any entry short of opaque blends it.
            std::vector <color> nearly = tones(4);
            nearly[3].a = 254;
            palette nearly_opaque = palette_of(nearly);
            auto faint = texture::create_indexed(r, s, nearly_opaque);
            REQUIRE(faint.has_value());
            CHECK(faint->get_blend_mode() == blend_mode::blend);
        }
    }

    TEST_CASE("linear filtering mixes colours, never indices") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            // Indices 0 and 2 are black and white; averaging them would give index 1, red.
            const palette pal = palette_of({color{0, 0, 0, 255}, color{255, 0, 0, 255}, color{255, 255, 255, 255}});
            surface s = indexed(pixel_format_enum::INDEX8, 2, 1, {0, 2});
            REQUIRE(s.set_palette(pal).has_value());
            auto tex = texture::create_indexed(r, s);
            REQUIRE(tex.has_value());
            REQUIRE(tex->set_scale_mode(scale_mode::linear).has_value());
            clear(r, color{0, 0, 0, 255});
            REQUIRE(r.copy(*tex, std::nullopt, rect_i{0, 0, stage_w, 1}).has_value());
            const auto pixels = shot(r);
            for (int x = 0; x < stage_w; ++x) {
                CAPTURE(x);
                const color c = at(pixels, x, 0);
                CHECK(c.r == c.g);
                CHECK(c.g == c.b);
            }
        }
    }

    TEST_CASE("a texture keeps its palette alive after the palette is destroyed") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            const std::vector <int> indices = pattern(4, 4, 6);
            std::optional <texture> tex;
            {
                palette pal = palette_of(tones(6));
                auto made = texture::create(r, pixel_format_enum::INDEX8, texture_access::static_access, 4, 4, pal);
                REQUIRE(made.has_value());
                tex = std::move(*made);
            }
            {
                surface s = indexed(pixel_format_enum::INDEX8, 4, 4, indices);
                REQUIRE(tex->update(s.pixels().data(), static_cast <int>(s.pitch())).has_value());
            }
            REQUIRE(tex->get_palette());
            CHECK(tex->get_palette().to_vector() == tones(6));
            clear(r, color{0, 0, 0, 255});
            draw(r, *tex, 1, 1);
            check_drawn(shot(r), 1, 1, 4, 4, indices, palette_of(tones(6)));
            // Destroying the surface whose palette a texture shares leaves the palette too.
            std::optional <texture> from_surface;
            {
                surface s = indexed(pixel_format_enum::INDEX8, 4, 4, indices);
                REQUIRE(s.set_palette(palette_of(tones(6))).has_value());
                auto made = texture::create_indexed(r, s);
                REQUIRE(made.has_value());
                from_surface = std::move(*made);
            }
            CHECK(from_surface->get_palette().to_vector() == tones(6));
            clear(r, color{0, 0, 0, 255});
            draw(r, *from_surface, 1, 1);
            check_drawn(shot(r), 1, 1, 4, 4, indices, palette_of(tones(6)));
        }
    }

    TEST_CASE("create_indexed refuses what a palette texture cannot show") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            palette pal = palette_of(tones(4));
            auto rgba = surface::create_rgb(4, 4, pixel_format_enum::RGBA8888);
            REQUIRE(rgba.has_value());
            CHECK_FALSE(texture::create_indexed(r, *rgba).has_value());
            CHECK_FALSE(texture::create_indexed(r, *rgba, pal).has_value());

            // No palette of its own: refused alone, made with one passed.
            surface bare = indexed(pixel_format_enum::INDEX8, 4, 4, pattern(4, 4, 4));
            REQUIRE_FALSE(bare.get_palette());
            CHECK_FALSE(texture::create_indexed(r, bare).has_value());
            CHECK(texture::create_indexed(r, bare, pal).has_value());

            // A colour key, refused both ways.
            surface keyed = indexed(pixel_format_enum::INDEX8, 4, 4, pattern(4, 4, 4));
            REQUIRE(keyed.set_palette(pal).has_value());
            REQUIRE(keyed.set_color_key(0u).has_value());
            CHECK_FALSE(texture::create_indexed(r, keyed).has_value());
            CHECK_FALSE(texture::create_indexed(r, keyed, pal).has_value());

            // An index past the palette's end, refused; the last index, made. The palette is one
            // entry short of what the format's indices reach.
            for (const pixel_format_enum format : {pixel_format_enum::INDEX1LSB, pixel_format_enum::INDEX1MSB,
                                                   pixel_format_enum::INDEX2LSB, pixel_format_enum::INDEX2MSB,
                                                   pixel_format_enum::INDEX4LSB, pixel_format_enum::INDEX4MSB,
                                                   pixel_format_enum::INDEX8}) {
                const std::string format_name = SDL_GetPixelFormatName(static_cast <SDL_PixelFormat>(format));
                CAPTURE(format_name);
                const int reach = 1 << SDL_BITSPERPIXEL(static_cast <SDL_PixelFormat>(format));
                palette short_one = palette_of(tones(reach - 1));
                std::vector <int> past(15, 0);
                past[13] = reach - 1;
                surface beyond = indexed(format, 5, 3, past);
                REQUIRE(beyond.set_palette(palette_of(tones(reach))).has_value());
                CHECK(texture::create_indexed(r, beyond).has_value());
                CHECK_FALSE(texture::create_indexed(r, beyond, short_one).has_value());
                REQUIRE(beyond.set_palette(short_one).has_value());
                CHECK_FALSE(texture::create_indexed(r, beyond).has_value());
                past[13] = reach - 2;
                surface last = indexed(format, 5, 3, past);
                CHECK(texture::create_indexed(r, last, short_one).has_value());
            }
            // A surface without pixels.
            for (const pixel_format_enum format : {pixel_format_enum::INDEX8, pixel_format_enum::INDEX4MSB}) {
                auto empty = surface::create_from_pixels(nullptr, 4, 4, 0, format);
                REQUIRE(empty.has_value());
                CHECK_FALSE(texture::create_indexed(r, *empty, pal).has_value());
            }
            surface small = indexed(pixel_format_enum::INDEX8, 2, 1, {0, 3});
            REQUIRE(small.set_palette(palette_of(tones(3))).has_value());
            CHECK_FALSE(texture::create_indexed(r, small).has_value());

            surface s = indexed(pixel_format_enum::INDEX8, 4, 4, pattern(4, 4, 4));
            CHECK_FALSE(texture::create_indexed(r, s, palette_of(tones(257))).has_value());
            CHECK_FALSE(texture::create_indexed(r, s, palette_ref{}).has_value());
            CHECK_FALSE(texture::create_indexed(r, s, pal, texture_access::target).has_value());
            CHECK_FALSE(texture::create_indexed(renderer{}, s, pal).has_value());
            CHECK_FALSE(texture::create_indexed(r, surface{}, pal).has_value());
            CHECK_FALSE(texture::create_indexed(r, surface{}).has_value());
            auto streaming = texture::create_indexed(r, s, pal, texture_access::streaming);
            REQUIRE(streaming.has_value());
            CHECK(streaming->get_palette().get() == pal.get());
        }
    }

    TEST_CASE("set_palette shares another palette, and refuses one it cannot use") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            palette first = palette_of(tones(4));
            palette second = palette_of({color{9, 0, 0, 255}, color{0, 9, 0, 255}, color{0, 0, 9, 255},
                                         color{9, 9, 9, 255}});
            const std::vector <int> indices = pattern(4, 2, 4);
            surface s = indexed(pixel_format_enum::INDEX8, 4, 2, indices);
            auto tex = texture::create_indexed(r, s, first);
            REQUIRE(tex.has_value());
            REQUIRE(tex->set_palette(second).has_value());
            CHECK(tex->get_palette().get() == second.get());
            clear(r, color{0, 0, 0, 255});
            draw(r, *tex, 0, 0);
            check_drawn(shot(r), 0, 0, 4, 2, indices, second);

            CHECK_FALSE(tex->set_palette(palette_ref{}).has_value());
            palette too_many = palette_of(tones(257));
            CHECK_FALSE(tex->set_palette(too_many).has_value());
            CHECK(tex->get_palette().get() == second.get());

            auto rgba = texture::create(r, pixel_format_enum::RGBA8888, texture_access::static_access, 2, 2);
            REQUIRE(rgba.has_value());
            CHECK_FALSE(rgba->set_palette(first).has_value());
            CHECK_FALSE(rgba->get_palette());
            CHECK_FALSE(std::as_const(*rgba).get_palette());
            texture none;
            CHECK_FALSE(none.set_palette(first).has_value());
            CHECK_FALSE(none.get_palette());
            CHECK_FALSE(std::as_const(none).get_palette());

        }
    }

    TEST_CASE("a texture of an indexed surface needs the surface's palette") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            const std::vector <int> indices = pattern(4, 2, 4);
            for (const pixel_format_enum format : {pixel_format_enum::INDEX8, pixel_format_enum::INDEX4MSB,
                                                   pixel_format_enum::INDEX1LSB}) {
                const std::string format_name = SDL_GetPixelFormatName(static_cast <SDL_PixelFormat>(format));
                CAPTURE(format_name);
                const int reach = 1 << SDL_BITSPERPIXEL(static_cast <SDL_PixelFormat>(format));
                std::vector <int> within;
                for (const int i : indices) {
                    within.push_back(i % reach);
                }
                surface bare = indexed(format, 4, 2, within);
                REQUIRE_FALSE(bare.has_palette());
                const auto refused = texture::create(r, bare);
                REQUIRE_FALSE(refused.has_value());
                CHECK(refused.error().find("without a palette") != std::string::npos);

                palette pal = palette_of(tones(reach));
                REQUIRE(bare.set_palette(pal).has_value());
                auto copied = texture::create(r, bare);
                REQUIRE(copied.has_value());
                clear(r, color{0, 0, 0, 255});
                draw(r, *copied, 0, 0);
                check_drawn(shot(r), 0, 0, 4, 2, within, pal);
            }
            // A surface of colours needs none.
            auto colours = surface::create_rgb(4, 2, pixel_format_enum::RGBA8888);
            REQUIRE(colours.has_value());
            CHECK(texture::create(r, *colours).has_value());
        }
    }

    TEST_CASE("a surface that must be locked is read under its lock") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            renderer& r = st->r;
            const std::vector <int> indices = pattern(6, 3, 4);
            surface s = indexed(pixel_format_enum::INDEX8, 6, 3, indices);
            REQUIRE(s.set_palette(palette_of(tones(4))).has_value());
            // Encoded under a colour key by a blit to its own format and palette, then left
            // without the key: its pixels are only there while it is locked.
            REQUIRE(s.set_color_key(0u).has_value());
            REQUIRE(SDL_SetSurfaceRLE(s.get(), true));
            auto other = surface::create_rgb(6, 3, pixel_format_enum::INDEX8);
            REQUIRE(other.has_value());
            REQUIRE(other->set_palette(s.get_palette()).has_value());
            REQUIRE(SDL_BlitSurface(s.get(), nullptr, other->get(), nullptr));
            REQUIRE(SDL_SetSurfaceColorKey(s.get(), false, 0));
            REQUIRE(SDL_MUSTLOCK(s.get()));
            REQUIRE(s.get()->pixels == nullptr);
            auto tex = texture::create_indexed(r, s);
            REQUIRE(tex.has_value());
            clear(r, color{0, 0, 0, 255});
            draw(r, *tex, 0, 0);
            check_drawn(shot(r), 0, 0, 6, 3, indices, s.get_palette());
        }
    }

    TEST_CASE("the renderers here hold INDEX8 textures themselves") {
        for (auto& st : stages()) {
            CAPTURE(st->name);
            auto formats = st->r.get_texture_formats();
            REQUIRE(formats.has_value());
            CHECK_FALSE(formats->empty());
            CHECK(std::find(formats->begin(), formats->end(), pixel_format_enum::INDEX8) != formats->end());
            CHECK(std::find(formats->begin(), formats->end(), pixel_format_enum::unknown) == formats->end());
        }
        CHECK_FALSE(renderer{}.get_texture_formats().has_value());
    }
}
#endif

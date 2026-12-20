//
// Dashed and dotted lines: the stepping of a pattern (detail/line_pattern.hh), and lengths that
// make no pattern drawing the line solid, through renderer and surface_renderer.
//

#include <doctest/doctest.h>

#include <sdlpp/detail/line_pattern.hh>
#include <sdlpp/video/renderer.hh>
#include <sdlpp/video/surface.hh>
#include <sdlpp/video/surface_renderer.hh>

#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace sdlpp;

namespace {
    constexpr int width = 40;
    constexpr int height = 8;
    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr float not_a_number = std::numeric_limits<float>::quiet_NaN();

    using lit_pixels = std::vector<bool>;

    [[nodiscard]] lit_pixels lit(const surface& s) {
        lit_pixels out;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto c = s.get_pixel(x, y);
                REQUIRE(c.has_value());
                out.push_back(c->r != 0);
            }
        }
        return out;
    }

    [[nodiscard]] bool at(const lit_pixels& pixels, int x, int y) {
        return pixels[static_cast<std::size_t>(y * width + x)];
    }

    // Row @p y of @p pixels: '#' lit, '.' not.
    [[nodiscard]] std::string row(const lit_pixels& pixels, int y) {
        std::string out;
        for (int x = 0; x < width; ++x) {
            out += at(pixels, x, y) ? '#' : '.';
        }
        return out;
    }

    // What @p draw leaves lit, in white on black, through a software renderer.
    [[nodiscard]] lit_pixels by_renderer(const std::function<void(renderer&)>& draw) {
        auto surf = surface::create_rgb(width, height, pixel_format_enum::RGBA8888);
        REQUIRE(surf.has_value());
        auto r = renderer::create_software(surf->get());
        REQUIRE(r.has_value());
        REQUIRE(r->set_draw_color(colors::black).has_value());
        REQUIRE(r->clear().has_value());
        REQUIRE(r->set_draw_color(colors::white).has_value());
        draw(*r);
        auto pixels = r->read_pixels();
        REQUIRE(pixels.has_value());
        return lit(*pixels);
    }

    // What @p draw leaves lit, in white on black, through a surface_renderer.
    [[nodiscard]] lit_pixels by_surface_renderer(const std::function<void(surface_renderer&)>& draw) {
        auto surf = surface::create_rgb(width, height, pixel_format_enum::RGBA8888);
        REQUIRE(surf.has_value());
        {
            surface_renderer r(*surf);
            REQUIRE(r.set_draw_color(colors::black).has_value());
            REQUIRE(r.clear().has_value());
            REQUIRE(r.set_draw_color(colors::white).has_value());
            draw(r);
        }
        return lit(*surf);
    }

    // Styles whose lengths make no pattern: each draws its lines solid.
    [[nodiscard]] std::vector<line_style> no_pattern() {
        return {
            line_style::dashed(1e-30f, 1e-30f), line_style::dashed(0.3f, 0.3f), line_style::dashed(0.0f, 0.0f),
            line_style::dashed(-4.0f, 2.0f), line_style::dashed(infinity, 4.0f), line_style::dashed(4.0f, not_a_number),
            line_style::dotted(1e-30f), line_style::dotted(0.5f), line_style::dotted(0.0f),
            line_style::dotted(-1.0f), line_style::dotted(not_a_number), line_style::dotted(infinity),
        };
    }

    [[nodiscard]] std::string described(const line_style& s) {
        return std::to_string(static_cast<int>(s.type)) + " dash " + std::to_string(s.dash) + " gap "
               + std::to_string(s.gap) + " spacing " + std::to_string(s.spacing) + " offset "
               + std::to_string(s.offset);
    }
}

TEST_SUITE("line pattern") {
    TEST_CASE("dashes and dots are stepped from the start as far as the line goes") {
        std::vector<std::pair<float, float>> dashes;
        auto res = detail::for_each_dash(20.0f, 3.0f, 2.0f, 0.0f, [&](float from, float to) {
            dashes.emplace_back(from, to);
            return expected<void, std::string>{};
        });
        CHECK(res.has_value());
        CHECK(dashes == std::vector<std::pair<float, float>>{{0.0f, 3.0f}, {5.0f, 8.0f}, {10.0f, 13.0f}, {15.0f, 18.0f}});

        dashes.clear();
        (void) detail::for_each_dash(12.0f, 4.0f, 4.0f, 0.0f, [&](float from, float to) {
            dashes.emplace_back(from, to);
            return expected<void, std::string>{};
        });
        CHECK(dashes == std::vector<std::pair<float, float>>{{0.0f, 4.0f}, {8.0f, 12.0f}});   // the last cut at the end

        std::vector<float> dots;
        res = detail::for_each_dot(10.0f, 2.5f, 0.0f, [&](float s) {
            dots.push_back(s);
            return expected<void, std::string>{};
        });
        CHECK(res.has_value());
        CHECK(dots == std::vector<float>{0.0f, 2.5f, 5.0f, 7.5f, 10.0f});                     // both ends
    }

    TEST_CASE("an offset starts the line that far into its pattern") {
        using dashes_t = std::vector<std::pair<float, float>>;
        const auto dashes_of = [](float length, float dash, float gap, float offset) {
            dashes_t out;
            (void) detail::for_each_dash(length, dash, gap, offset, [&](float from, float to) {
                out.emplace_back(from, to);
                return expected<void, std::string>{};
            });
            return out;
        };
        // Inside the first dash: it is cut short, the rest move toward the start.
        CHECK(dashes_of(20.0f, 3.0f, 2.0f, 1.0f) == dashes_t{{0.0f, 2.0f}, {4.0f, 7.0f}, {9.0f, 12.0f}, {14.0f, 17.0f},
                                                             {19.0f, 20.0f}});
        // In the gap: the line starts with what is left of it.
        CHECK(dashes_of(12.0f, 3.0f, 2.0f, 4.0f) == dashes_t{{1.0f, 4.0f}, {6.0f, 9.0f}, {11.0f, 12.0f}});
        // Taken modulo the period, negative too: -1 is 4 into a period of 5.
        CHECK(dashes_of(12.0f, 3.0f, 2.0f, 9.0f) == dashes_of(12.0f, 3.0f, 2.0f, 4.0f));
        CHECK(dashes_of(12.0f, 3.0f, 2.0f, -1.0f) == dashes_of(12.0f, 3.0f, 2.0f, 4.0f));
        CHECK(dashes_of(12.0f, 3.0f, 2.0f, 5.0f) == dashes_of(12.0f, 3.0f, 2.0f, 0.0f));
        // One that is not finite counts as 0.
        CHECK(dashes_of(12.0f, 3.0f, 2.0f, not_a_number) == dashes_of(12.0f, 3.0f, 2.0f, 0.0f));
        CHECK(dashes_of(12.0f, 3.0f, 2.0f, infinity) == dashes_of(12.0f, 3.0f, 2.0f, 0.0f));

        const auto dots_of = [](float length, float spacing, float offset) {
            std::vector<float> out;
            (void) detail::for_each_dot(length, spacing, offset, [&](float at) {
                out.push_back(at);
                return expected<void, std::string>{};
            });
            return out;
        };
        CHECK(dots_of(10.0f, 4.0f, 1.0f) == std::vector<float>{3.0f, 7.0f});
        CHECK(dots_of(10.0f, 4.0f, -1.0f) == std::vector<float>{1.0f, 5.0f, 9.0f});
        CHECK(dots_of(10.0f, 4.0f, 8.0f) == std::vector<float>{0.0f, 4.0f, 8.0f});
        CHECK(dots_of(10.0f, 4.0f, not_a_number) == dots_of(10.0f, 4.0f, 0.0f));
    }

    TEST_CASE("a style's offset moves the dashes and dots of both renderers") {
        // Dashes of 4 every 8, the line from x = 0: offset 2 lights 0-1 and 6-9, not 2-5.
        const auto shifted_dashes = [](const lit_pixels& p) {
            CHECK(at(p, 0, 1));
            CHECK(at(p, 1, 1));
            CHECK_FALSE(at(p, 3, 1));
            CHECK_FALSE(at(p, 4, 1));
            CHECK(at(p, 7, 1));
            CHECK(at(p, 8, 1));
            CHECK_FALSE(at(p, 11, 1));
        };
        // Dots every 4, offset 1: at 3, 7, 11, not at 0 or 4.
        const auto shifted_dots = [](const lit_pixels& p) {
            CHECK(at(p, 3, 1));
            CHECK(at(p, 7, 1));
            CHECK(at(p, 11, 1));
            CHECK_FALSE(at(p, 0, 1));
            CHECK_FALSE(at(p, 4, 1));
        };
        shifted_dashes(by_renderer([](renderer& r) {
            REQUIRE(r.set_line_style(line_style::dashed(4.0f, 4.0f, 2.0f)));
            REQUIRE(r.draw_line(0.0f, 1.0f, 24.0f, 1.0f));
        }));
        shifted_dots(by_renderer([](renderer& r) {
            REQUIRE(r.set_line_style(line_style::dotted(4.0f, 1.0f)));
            REQUIRE(r.draw_line(0.0f, 1.0f, 24.0f, 1.0f));
        }));
        shifted_dashes(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dashed(0.0f, 1.0f, 24.0f, 1.0f, 4.0f, 4.0f, 2.0f)); }));
        shifted_dots(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dotted(0.0f, 1.0f, 24.0f, 1.0f, 4.0f, 1.0f)); }));
        const point_i a{0, 1};
        const point_i b{24, 1};
        shifted_dashes(by_surface_renderer([&](surface_renderer& r) {
            REQUIRE(r.set_line_style(line_style::dashed(4.0f, 4.0f, 2.0f)));
            REQUIRE(r.draw_line(a, b));
        }));
        shifted_dots(by_surface_renderer([&](surface_renderer& r) {
            REQUIRE(r.set_line_style(line_style::dotted(4.0f, 1.0f)));
            REQUIRE(r.draw_line(a, b));
        }));
    }

    TEST_CASE("a one-pixel line lights dash pixels and leaves gap pixels dark, end to end") {
        using dashes_t = std::vector<std::pair<float, float>>;
        const auto pixel_dashes_of = [](float length, float dash, float gap, float offset) {
            dashes_t out;
            (void) detail::for_each_pixel_dash(length, dash, gap, offset, [&](float from, float to) {
                out.emplace_back(from, to);
                return expected<void, std::string>{};
            });
            return out;
        };
        // Pixels 0..22: the pattern over 23 of them, the last dash cut at the last pixel.
        CHECK(pixel_dashes_of(22.0f, 3.0f, 2.0f, 0.0f)
              == dashes_t{{0.0f, 2.0f}, {5.0f, 7.0f}, {10.0f, 12.0f}, {15.0f, 17.0f}, {20.0f, 22.0f}});
        // 2 into dashes of 4 every 8: what is left of the first, then whole ones.
        CHECK(pixel_dashes_of(16.0f, 4.0f, 4.0f, 2.0f) == dashes_t{{0.0f, 1.0f}, {6.0f, 9.0f}, {14.0f, 16.0f}});
        // A dash under a pixel lights none; one cut to a pixel at the end lights that one.
        CHECK(pixel_dashes_of(6.0f, 0.5f, 1.5f, 0.0f).empty());
        CHECK(pixel_dashes_of(5.0f, 3.0f, 2.0f, 0.0f) == dashes_t{{0.0f, 2.0f}, {5.0f, 5.0f}});

        const std::string dashes_3_2 = "###..###..###..###..###.................";
        // The last dash cut to one pixel: drawn as that pixel.
        const std::string dashes_4_4 = "####....####....####....#...............";
        const std::string dashes_4_4_from_2 = "##....####....####......................";
        const auto dashed = [](const line_style& style) {
            return [style](renderer& r) {
                REQUIRE(r.set_line_style(style));
                REQUIRE(r.draw_line(0.0f, 1.0f, 22.0f, 1.0f));
            };
        };
        CHECK(row(by_renderer(dashed(line_style::dashed(3.0f, 2.0f))), 1) == dashes_3_2);
        CHECK(row(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dashed(0.0f, 1.0f, 24.0f, 1.0f, 4.0f, 4.0f)); }), 1)
              == dashes_4_4);
        CHECK(row(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dashed(0.0f, 1.0f, 22.0f, 1.0f, 3.0f, 2.0f)); }), 1)
              == dashes_3_2);
        CHECK(row(by_renderer([](renderer& r) {
                  REQUIRE(r.draw_line_dashed(0.0f, 1.0f, 17.0f, 1.0f, 4.0f, 4.0f, 2.0f));
              }), 1) == dashes_4_4_from_2);
        // Down a column, too.
        const lit_pixels column = by_renderer([](renderer& r) { REQUIRE(r.draw_line_dashed(3.0f, 0.0f, 3.0f, 7.0f, 2.0f, 1.0f)); });
        std::string down;
        for (int y = 0; y < height; ++y) {
            down += at(column, 3, y) ? '#' : '.';
        }
        CHECK(down == "##.##.##");

        const point_i a{0, 1};
        const point_i b{22, 1};
        CHECK(row(by_surface_renderer([&](surface_renderer& r) {
                  REQUIRE(r.set_line_style(line_style::dashed(3.0f, 2.0f)));
                  REQUIRE(r.draw_line(a, b));
              }), 1) == dashes_3_2);
        CHECK(row(by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line_dashed(a, b, 3.0f, 2.0f)); }), 1)
              == dashes_3_2);
        CHECK(row(by_surface_renderer([&](surface_renderer& r) {
                  REQUIRE(r.draw_line_dashed(a, point_i{24, 1}, 4.0f, 4.0f));
              }), 1) == dashes_4_4);
        CHECK(row(by_surface_renderer([&](surface_renderer& r) {
                  REQUIRE(r.draw_line_dashed(a, point_i{17, 1}, 4.0f, 4.0f, 2.0f));
              }), 1) == dashes_4_4_from_2);
    }

    TEST_CASE("a style's offset moves the dashes of thick lines") {
        // A thick dashed line, 3 wide along y = 4, dashes of 4 every 12: offset 2 gives dashes at
        // 0-2 and 10-14, so x = 6 and 17, far from any dash's end, stay dark.
        const auto shifted = [](const lit_pixels& p) {
            CHECK(at(p, 1, 4));
            CHECK_FALSE(at(p, 6, 4));
            CHECK(at(p, 12, 4));
            CHECK_FALSE(at(p, 17, 4));
        };
        shifted(by_renderer([](renderer& r) {
            REQUIRE(r.set_line_style(line_style::dashed(4.0f, 8.0f, 2.0f)));
            REQUIRE(r.draw_line_thick(0.0f, 4.0f, 24.0f, 4.0f, 3.0f));
        }));
        const point_i c{0, 4};
        const point_i d{24, 4};
        shifted(by_surface_renderer([&](surface_renderer& r) {
            REQUIRE(r.set_line_style(line_style::dashed(4.0f, 8.0f, 2.0f)));
            REQUIRE(r.draw_line_thick(c, d, 3.0f));
        }));
    }

    TEST_CASE("stepping stops at the first failure") {
        int calls = 0;
        const auto res = detail::for_each_dot(10.0f, 1.0f, 0.0f, [&](float) -> expected<void, std::string> {
            if (++calls == 2) {
                return make_unexpected(std::string("stop"));
            }
            return {};
        });
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error() == "stop");
        CHECK(calls == 2);
    }

    TEST_CASE("a pattern ends on a line longer than a float can step") {
        // Summed in float, s += 1 stops moving at 2^24, and the loop never ends.
        std::uint64_t count = 0;
        (void) detail::for_each_dash(20'000'000.0f, 0.5f, 0.5f, 0.0f, [&](float, float) {
            ++count;
            return expected<void, std::string>{};
        });
        CHECK(count == 20'000'000u);
    }

    TEST_CASE("which lengths make a pattern") {
        CHECK(detail::makes_dashes(0.5f, 0.5f));
        CHECK(detail::makes_dashes(8.0f, 8.0f));
        CHECK_FALSE(detail::makes_dashes(0.4f, 0.5f));
        CHECK_FALSE(detail::makes_dashes(infinity, 1.0f));
        CHECK_FALSE(detail::makes_dashes(1.0f, not_a_number));
        CHECK(detail::makes_dots(1.0f));
        CHECK_FALSE(detail::makes_dots(0.999f));
        CHECK_FALSE(detail::makes_dots(0.0f));
        CHECK_FALSE(detail::makes_dots(not_a_number));
        CHECK_FALSE(detail::makes_dots(infinity));
    }

    TEST_CASE("renderer: lengths that make no pattern draw the line solid") {
        const lit_pixels solid = by_renderer([](renderer& r) { REQUIRE(r.draw_line(2.0f, 1.0f, 30.0f, 1.0f)); });
        const lit_pixels thick = by_renderer([](renderer& r) {
            REQUIRE(r.draw_line_thick(2.0f, 4.0f, 30.0f, 4.0f, 3.0f));
        });
        for (const line_style& style : no_pattern()) {
            CAPTURE(described(style));
            CHECK(by_renderer([&](renderer& r) {
                REQUIRE(r.set_line_style(style));
                REQUIRE(r.draw_line(2.0f, 1.0f, 30.0f, 1.0f));
            }) == solid);
            CHECK(by_renderer([&](renderer& r) {
                REQUIRE(r.set_line_style(style));
                REQUIRE(r.draw_line_thick(2.0f, 4.0f, 30.0f, 4.0f, 3.0f));
            }) == thick);
        }
        CHECK(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dashed(2.0f, 1.0f, 30.0f, 1.0f, 1e-30f, 1e-30f)); })
              == solid);
        CHECK(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dotted(2.0f, 1.0f, 30.0f, 1.0f, 1e-30f)); }) == solid);
    }

    TEST_CASE("surface_renderer: lengths that make no pattern draw the line solid") {
        const point_i a{2, 1};
        const point_i b{30, 1};
        const point_i c{2, 4};
        const point_i d{30, 4};
        const lit_pixels solid = by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line(a, b)); });
        const lit_pixels thick = by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line_thick(c, d, 3.0f)); });
        for (const line_style& style : no_pattern()) {
            CAPTURE(described(style));
            CHECK(by_surface_renderer([&](surface_renderer& r) {
                REQUIRE(r.set_line_style(style));
                REQUIRE(r.draw_line(a, b));
            }) == solid);
            CHECK(by_surface_renderer([&](surface_renderer& r) {
                REQUIRE(r.set_line_style(style));
                REQUIRE(r.draw_line_thick(c, d, 3.0f));
            }) == thick);
        }
        CHECK(by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line_dashed(a, b, 1e-30f, 1e-30f)); })
              == solid);
        CHECK(by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line_dotted(a, b, 1e-30f)); }) == solid);
    }

    TEST_CASE("dashes and dots are drawn as before") {
        const auto dashed_row = [](const lit_pixels& p) {
            CHECK(at(p, 2, 1));
            CHECK_FALSE(at(p, 6, 1));      // in the first gap
            CHECK(at(p, 10, 1));
            CHECK_FALSE(at(p, 14, 1));
        };
        const auto dotted_row = [](const lit_pixels& p) {
            CHECK(at(p, 4, 1));
            CHECK(at(p, 8, 1));
            CHECK_FALSE(at(p, 2, 1));
            CHECK_FALSE(at(p, 6, 1));
        };
        dashed_row(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dashed(0.0f, 1.0f, 24.0f, 1.0f, 4.0f, 4.0f)); }));
        dotted_row(by_renderer([](renderer& r) { REQUIRE(r.draw_line_dotted(0.0f, 1.0f, 24.0f, 1.0f, 4.0f)); }));
        const point_i a{0, 1};
        const point_i b{24, 1};
        dashed_row(by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line_dashed(a, b, 4.0f, 4.0f)); }));
        dotted_row(by_surface_renderer([&](surface_renderer& r) { REQUIRE(r.draw_line_dotted(a, b, 4.0f)); }));
    }
}

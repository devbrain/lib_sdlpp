#include <doctest/doctest.h>

#include <sdlpp/video/surface.hh>
#include <sdlpp/video/surface_renderer.hh>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <utility>
#include <vector>

using namespace sdlpp;

namespace {
    [[nodiscard]] bool is_locked(const surface& s) {
        return (s.get()->flags & SDL_SURFACE_LOCKED) != 0;
    }

    [[nodiscard]] color pixel(const surface& s, int x, int y) {
        const auto c = s.get_pixel(x, y);
        REQUIRE(c.has_value());
        return *c;
    }

    using pixel_set = std::set<std::pair<int, int>>;

    // A black surface to draw on, and what was drawn.
    struct canvas {
        surface_renderer r;

        canvas(int w, int h)
            : r(w, h, SDL_PIXELFORMAT_ARGB8888) {
            REQUIRE(r.get_surface() != nullptr);
        }

        // Each pixel drawn adds one to red, so a pixel drawn twice shows.
        void count_writes() {
            REQUIRE(r.set_draw_color(color{1, 1, 1, 255}));
            REQUIRE(r.set_draw_blend_mode(blend_mode::add));
        }

        [[nodiscard]] int red(int x, int y) const {
            Uint8 cr, cg, cb, ca;
            REQUIRE(SDL_ReadSurfacePixel(r.get_surface(), x, y, &cr, &cg, &cb, &ca));
            return cr;
        }

        [[nodiscard]] pixel_set lit() const {
            pixel_set out;
            for (int y = 0; y < r.get_surface()->h; ++y) {
                for (int x = 0; x < r.get_surface()->w; ++x) {
                    if (red(x, y) != 0) {
                        out.insert({x, y});
                    }
                }
            }
            return out;
        }

        [[nodiscard]] int most_writes() const {
            int most = 0;
            for (int y = 0; y < r.get_surface()->h; ++y) {
                for (int x = 0; x < r.get_surface()->w; ++x) {
                    most = std::max(most, red(x, y));
                }
            }
            return most;
        }

        void wipe() {
            REQUIRE(SDL_FillSurfaceRect(r.get_surface(), nullptr, 0));
        }
    };

    // The whole number nearest num / den, the larger on a tie.
    [[nodiscard]] long long nearest(long long num, long long den) {
        long long best = 0;
        long long best_dist = -1;
        for (long long c = num / den - 2; c <= num / den + 2; ++c) {
            const long long dist = std::llabs(c * den - num);
            if (best_dist < 0 || dist < best_dist || (dist == best_dist && c > best)) {
                best = c;
                best_dist = dist;
            }
        }
        return best;
    }

    // The pixels of a line between two pixels, worked out directly: along the longer axis,
    // the pixel nearest the line at each step, a tie going down or right.
    [[nodiscard]] pixel_set line_oracle(long long x0, long long y0, long long x1, long long y1, int w, int h) {
        pixel_set out;
        const long long dx = x1 - x0;
        const long long dy = y1 - y0;
        const bool x_major = std::llabs(dx) >= std::llabs(dy);
        const long long steps = x_major ? std::llabs(dx) : std::llabs(dy);
        for (long long k = 0; k <= steps; ++k) {
            long long x = x0;
            long long y = y0;
            if (steps != 0 && x_major) {
                x = x0 + (dx > 0 ? k : -k);
                y = nearest(y0 * dx + (x - x0) * dy, dx); // y on the line, times dx
            } else if (steps != 0) {
                y = y0 + (dy > 0 ? k : -k);
                x = nearest(x0 * dy + (y - y0) * dx, dy);
            }
            if (x >= 0 && y >= 0 && x < w && y < h) {
                out.insert({static_cast<int>(x), static_cast<int>(y)});
            }
        }
        return out;
    }

    // The pixels whose centres lie inside the polygon through @p quarters (x, y in quarter pixels)
    // by the even-odd rule, worked out exactly: a centre is inside when an odd number of edges,
    // each holding the rows from its top end on and its bottom end left out, cross its row at or
    // left of it -- so a centre on an edge is inside where the polygon lies to the right of the
    // edge, or below it on a level edge.
    [[nodiscard]] pixel_set area_oracle(const std::vector<std::pair<long long, long long>>& quarters, int w, int h) {
        pixel_set out;
        const std::size_t n = quarters.size();
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const long long cx = 4LL * x;
                const long long cy = 4LL * y;
                int count = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    const auto [px, py] = quarters[i];
                    const auto [qx, qy] = quarters[(i + 1) % n];
                    if (!((py <= cy && qy > cy) || (qy <= cy && py > cy))) {
                        continue;
                    }
                    // crossing <= cx, as px + (cy - py) (qx - px) / (qy - py) <= cx, times qy - py.
                    const long long lhs = (cy - py) * (qx - px);
                    const long long rhs = (cx - px) * (qy - py);
                    if (qy > py ? lhs <= rhs : lhs >= rhs) {
                        ++count;
                    }
                }
                if (count % 2 == 1) {
                    out.insert({x, y});
                }
            }
        }
        return out;
    }

    // The pixels whose centres lie within thickness / 2 of a segment, an edge centre belonging
    // where the edge faces up or left.
    [[nodiscard]] pixel_set thick_oracle(double x0, double y0, double x1, double y1, double thickness, int w, int h) {
        pixel_set out;
        const double r = std::max(thickness, 1.0) / 2.0;
        const double dx = x1 - x0;
        const double dy = y1 - y0;
        const double len2 = dx * dx + dy * dy;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const double px = x - x0;
                const double py = y - y0;
                double s = len2 > 0.0 ? (px * dx + py * dy) / len2 : 0.0;
                s = std::clamp(s, 0.0, 1.0);
                const double ex = px - s * dx;
                const double ey = py - s * dy;
                const double d2 = ex * ex + ey * ey;
                const bool in = d2 != r * r ? d2 < r * r : (ey < 0.0 || (ey == 0.0 && ex < 0.0));
                if (in) {
                    out.insert({x, y});
                }
            }
        }
        return out;
    }

    // Whether the pixel dx, dy from an ellipse's centre is in its fill: the midpoint of its edge
    // facing the centre, across (|dx| - 1/2, dy) or down (dx, |dy| - 1/2), lies strictly inside.
    [[nodiscard]] bool in_ellipse(long long a, long long b, long long dx, long long dy) {
        dx = std::llabs(dx);
        dy = std::llabs(dy);
        if (dx > a || dy > b) {
            return false;
        }
        const long long across = (2 * dx - 1) * (2 * dx - 1) * b * b;
        const long long down = (2 * dy - 1) * (2 * dy - 1) * a * a;
        return across < 4 * a * a * (b * b - dy * dy) || down < 4 * b * b * (a * a - dx * dx);
    }

    // The ellipse's fill or outline, the outline being the fill's pixels with a side outside it.
    [[nodiscard]] pixel_set ellipse_oracle(int cx, int cy, int a, int b, bool fill, int w, int h) {
        pixel_set out;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const long long dx = x - cx;
                const long long dy = y - cy;
                if (!in_ellipse(a, b, dx, dy)) {
                    continue;
                }
                const bool edge = !in_ellipse(a, b, dx - 1, dy) || !in_ellipse(a, b, dx + 1, dy)
                                  || !in_ellipse(a, b, dx, dy - 1) || !in_ellipse(a, b, dx, dy + 1);
                if (fill || edge) {
                    out.insert({x, y});
                }
            }
        }
        return out;
    }

    [[nodiscard]] bool includes(const pixel_set& outer, const pixel_set& inner) {
        return std::includes(outer.begin(), outer.end(), inner.begin(), inner.end());
    }
}

TEST_SUITE("surface_renderer") {
    TEST_CASE("draws reach a surface that must be locked, and leave it unlocked") {
        auto created = surface::create_rgb(4, 4, pixel_format_enum::RGBA8888);
        REQUIRE(created.has_value());
        auto& surf = *created;
        // Run-length encoded, which SDL does to a surface with a colour key once it is blitted
        // onto its own format: its pixels are only there while it is locked.
        REQUIRE(SDL_SetSurfaceBlendMode(surf.get(), SDL_BLENDMODE_NONE));
        REQUIRE(SDL_SetSurfaceColorKey(surf.get(), true, 0x01020304u));
        REQUIRE(SDL_SetSurfaceRLE(surf.get(), true));
        SDL_Surface* elsewhere = SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_RGBA8888);
        REQUIRE(elsewhere != nullptr);
        REQUIRE(SDL_BlitSurface(surf.get(), nullptr, elsewhere, nullptr));
        REQUIRE(SDL_MUSTLOCK(surf.get()));
        surface_renderer painter(surf);

        REQUIRE(painter.set_draw_color(color{255, 0, 0, 255}).has_value());
        REQUIRE(painter.clear().has_value());
        CHECK(pixel(surf, 3, 3).r == 255);
        CHECK_FALSE(is_locked(surf));

        REQUIRE(SDL_BlitSurface(surf.get(), nullptr, elsewhere, nullptr));
        REQUIRE(painter.set_draw_color(color{0, 0, 255, 255}).has_value());
        REQUIRE(painter.draw_point(point_i{1, 1}).has_value());
        CHECK(pixel(surf, 1, 1).b == 255);
        CHECK_FALSE(is_locked(surf));

        REQUIRE(SDL_BlitSurface(surf.get(), nullptr, elsewhere, nullptr));
        REQUIRE(painter.set_draw_color(color{0, 255, 0, 255}).has_value());
        REQUIRE(painter.fill_rect(rect_i{2, 2, 2, 2}).has_value());
        CHECK(pixel(surf, 3, 3).g == 255);
        CHECK(pixel(surf, 1, 1).b == 255);
        CHECK_FALSE(is_locked(surf));

        // Drawn from too: a source that must be locked is read while locked.
        surface_renderer source(surf);
        surface_renderer target(4, 4, SDL_PIXELFORMAT_ARGB8888);
        REQUIRE(SDL_BlitSurface(surf.get(), nullptr, elsewhere, nullptr));
        REQUIRE(target.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::none));
        Uint8 r, g, b, a;
        REQUIRE(SDL_ReadSurfacePixel(target.get_surface(), 3, 3, &r, &g, &b, &a));
        CHECK(int{g} == 255);
        REQUIRE(SDL_ReadSurfacePixel(target.get_surface(), 1, 1, &r, &g, &b, &a));
        CHECK(int{b} == 255);
        CHECK_FALSE(is_locked(surf));
        SDL_DestroySurface(elsewhere);
    }

    TEST_CASE("a fraction rounds to the nearest pixel, a half rounding up") {
        canvas c(8, 8);
        REQUIRE(c.r.draw_point(point_f{3.4f, 4.5f}));
        REQUIRE(c.r.draw_point(point_f{-0.5f, 0.49f}));
        CHECK(c.lit() == pixel_set{{3, 5}, {0, 0}});

        c.wipe();
        // Position and size round each: x 0, y 1, 2 wide, 2 high.
        REQUIRE(c.r.fill_rect(rect_f{0.4f, 0.6f, 2.4f, 1.5f}));
        CHECK(c.lit() == pixel_set{{0, 1}, {1, 1}, {0, 2}, {1, 2}});
    }

    TEST_CASE("a coordinate that is not finite is refused, and nothing is drawn") {
        canvas c(8, 8);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        CHECK_FALSE(c.r.draw_point(point_f{nan, 1.0f}));
        CHECK_FALSE(c.r.draw_line(point_f{0.0f, 0.0f}, point_f{inf, 3.0f}));
        CHECK_FALSE(c.r.draw_line_thick(point_f{0.0f, 0.0f}, point_f{5.0f, nan}, 3.0f));
        CHECK_FALSE(c.r.fill_rect(rect_f{0.0f, 0.0f, nan, 2.0f}));
        CHECK_FALSE(c.r.fill_polygon(std::vector<point_f>{{0, 0}, {5, 0}, {nan, 5}}));
        CHECK_FALSE(c.r.draw_bezier_quad(point_f{0, 0}, point_f{inf, 0}, point_f{5, 5}));
        CHECK_FALSE(c.r.draw_line_thick(point_f{0, 0}, point_f{5, 5}, nan));
        CHECK_FALSE(c.r.draw_line_thick(point_f{0, 0}, point_f{5, 5}, inf));
        CHECK_FALSE(c.r.draw_line_thick_solid(point_f{0, 0}, point_f{5, 5}, -inf));
        CHECK_FALSE(c.r.draw_arrow(point_i{0, 0}, point_i{5, 5}, inf));
        CHECK_FALSE(c.r.draw_arrow(point_i{0, 0}, point_i{5, 5}, 4.0f, nan));
        CHECK_FALSE(c.r.draw_arrow(point_i{0, 0}, point_i{5, 5}, 4.0f, 30.0f, inf));
        CHECK_FALSE(c.r.draw_cross(point_i{4, 4}, inf));
        CHECK_FALSE(c.r.draw_cross(point_i{4, 4}, 5.0f, nan));
        CHECK(c.lit().empty());
    }

    TEST_CASE("a line wider than the surface covers it, each pixel once") {
        constexpr int w = 30;
        constexpr int h = 20;
        canvas c(w, h);
        c.count_writes();
        const float widest = std::numeric_limits<float>::max();
        for (const line_style& style : {line_style::solid(), line_style::dashed(3.0f, 2.0f),
                                        line_style::dotted(4.0f)}) {
            CAPTURE(static_cast<int>(style.type));
            REQUIRE(c.r.set_line_style(style));
            for (const float width : {1e9f, 1e30f, widest}) {
                CAPTURE(width);
                c.wipe();
                REQUIRE(c.r.draw_line_thick(point_i{2, 3}, point_i{20, 15}, width));
                CHECK(c.lit().size() == static_cast<std::size_t>(w * h));
                CHECK(c.most_writes() == 1);
            }
        }
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a line lights the pixel nearest it at each step, whichever end it starts at") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        std::mt19937 gen(3);
        std::uniform_int_distribution<int> coord(-20, 60);
        for (int i = 0; i < 400; ++i) {
            const int x0 = coord(gen);
            const int y0 = coord(gen);
            const int x1 = coord(gen);
            const int y1 = coord(gen);
            CAPTURE(x0);
            CAPTURE(y0);
            CAPTURE(x1);
            CAPTURE(y1);
            c.wipe();
            REQUIRE(c.r.draw_line(point_i{x0, y0}, point_i{x1, y1}));
            const pixel_set forward = c.lit();
            CHECK(forward == line_oracle(x0, y0, x1, y1, w, h));
            c.wipe();
            REQUIRE(c.r.draw_line(point_i{x1, y1}, point_i{x0, y0}));
            CHECK(c.lit() == forward);
        }
    }

    TEST_CASE("a line far off the surface draws its visible part") {
        constexpr int w = 64;
        constexpr int h = 48;
        canvas c(w, h);
        REQUIRE(c.r.draw_line(point_d{-1e12, 10.0}, point_d{1e12, 10.0}));
        pixel_set row;
        for (int x = 0; x < w; ++x) {
            row.insert({x, 10});
        }
        CHECK(c.lit() == row);

        // Far off, the line is still the one between its ends.
        const double big = std::ldexp(1.0, 40);
        c.wipe();
        REQUIRE(c.r.draw_line(point_d{-big, -big}, point_d{big, big}));
        pixel_set diagonal;
        for (int i = 0; i < h; ++i) {
            diagonal.insert({i, i});
        }
        CHECK(c.lit() == diagonal);
        c.wipe();
        REQUIRE(c.r.draw_line(point_d{-big, -big / 2.0}, point_d{big, big / 2.0}));
        pixel_set half;
        for (int x = 0; x < w; ++x) {
            half.insert({x, static_cast<int>(std::floor(x / 2.0 + 0.5))});
        }
        CHECK(c.lit() == half);

        c.wipe();
        REQUIRE(c.r.draw_line(point_i{-1000, 3}, point_i{1100, 47}));
        CHECK(c.lit() == line_oracle(-1000, 3, 1100, 47, w, h));

        // Exact past 2^53, where a double no longer holds every whole number: the line from
        // (-2^60, 1) to (2^60, 0) is at 1/2 at x = 0, a tie, and under it right of it.
        const double far = std::ldexp(1.0, 60);
        c.wipe();
        REQUIRE(c.r.draw_line(point_d{-far, 1.0}, point_d{far, 0.0}));
        pixel_set step{{0, 1}};
        for (int x = 1; x < w; ++x) {
            step.insert({x, 0});
        }
        CHECK(c.lit() == step);

        // Ends past 2^61 are cut back along the line, which keeps its slope of 1/2.
        const double beyond = std::ldexp(1.0, 70);
        c.wipe();
        REQUIRE(c.r.draw_line(point_d{-beyond, -beyond / 2.0}, point_d{beyond, beyond / 2.0}));
        CHECK(c.lit() == half);
        c.wipe();
        REQUIRE(c.r.draw_line(point_d{-1e30, 10.0}, point_d{1e30, 10.0}));
        CHECK(c.lit() == row);
    }

    TEST_CASE("ends whose difference overflows still make their line") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        // Ends whose difference is half again as much as a double holds.
        const double huge = std::numeric_limits<double>::max() * 0.75;
        pixel_set row;
        for (int x = 0; x < w; ++x) {
            row.insert({x, 5});
        }
        REQUIRE(c.r.draw_line(point_d{-huge, 5.0}, point_d{huge, 5.0}));
        CHECK(c.lit() == row);
        c.wipe();
        REQUIRE(c.r.draw_arrow(point_d{-huge, 5.0}, point_d{huge, 5.0}));
        CHECK(c.lit() == row);
        c.wipe();
        REQUIRE(c.r.draw_line_thick_solid(point_d{-huge, 5.0}, point_d{huge, 5.0}, 3.0f));
        CHECK(c.lit() == thick_oracle(-100.0, 5.0, 100.0, 5.0, 3.0, w, h));
        c.wipe();
        REQUIRE(c.r.draw_line_thick_solid(point_d{20.0, -huge}, point_d{20.0, huge}, 3.0f));
        CHECK(c.lit() == thick_oracle(20.0, -100.0, 20.0, 100.0, 3.0, w, h));
        c.wipe();
        REQUIRE(c.r.draw_line_aa(point_d{-huge, 5.0}, point_d{huge, 5.0}));
        CHECK(c.lit() == row);
    }

    TEST_CASE("a shape reaching past where positions are held keeps the part that is") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        REQUIRE(c.r.fill_rect(rect_d{-1e30, -1e30, 2e30, 2e30}));
        CHECK(c.lit().size() == static_cast<std::size_t>(w * h));
        c.wipe();
        const color red{255, 0, 0, 255};
        REQUIRE(c.r.fill_rect_gradient(rect_d{-1e30, -1e30, 2e30, 2e30}, red, red, red, red));
        CHECK(c.lit().size() == static_cast<std::size_t>(w * h));
        c.wipe();
        REQUIRE(c.r.fill_rect(rect_d{5.0, -1e30, 3.0, 2e30}));
        CHECK(c.lit().size() == static_cast<std::size_t>(3 * h));
        REQUIRE(c.r.set_clip_rect(std::optional<rect_d>{rect_d{-1e30, -1e30, 2e30, 2e30}}));
        CHECK(*c.r.get_clip_rect() == std::optional<rect_i>{rect_i{0, 0, w, h}});
        REQUIRE(c.r.reset_clip_rect());

        // A wedge from (0, 10) whose far corners are past 2^61: its slanted edge keeps its slope
        // of a hair under 1/2, so row y from 10 on starts at x = 2 (y - 10).
        c.wipe();
        REQUIRE(c.r.fill_polygon(std::vector<point_d>{{0.0, 10.0}, {1e30, 10.0}, {1e30, 5e29}}));
        pixel_set slanted;
        for (int y = 10; y < h; ++y) {
            for (int x = 2 * (y - 10); x < w; ++x) {
                slanted.insert({x, y});
            }
        }
        CHECK(c.lit() == slanted);

        // Corners held but past 2^53: the edge of slope 3/4 through the origin is crossed
        // exactly, at x = 4y/3 rounded up, and its outline is the line's nearest pixels.
        c.wipe();
        const double big = std::ldexp(1.0, 60);
        REQUIRE(c.r.fill_polygon(std::vector<point_d>{{-big, -0.75 * big}, {big, 0.75 * big}, {big, -0.75 * big}}));
        pixel_set wedge;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const bool filled = 3 * x >= 4 * y;
                const bool outline = y == static_cast<int>(nearest(3LL * x, 4));
                if (filled || outline) {
                    wedge.insert({x, y});
                }
            }
        }
        CHECK(c.lit() == wedge);

        // A triangle whose every corner is past 2^61: its diagonal edge stays the diagonal.
        c.wipe();
        REQUIRE(c.r.fill_polygon(std::vector<point_d>{{-1e30, -1e30}, {1e30, 1e30}, {1e30, -1e30}}));
        pixel_set right_of_diagonal;
        for (int y = 0; y < h; ++y) {
            for (int x = y; x < w; ++x) {
                right_of_diagonal.insert({x, y});
            }
        }
        CHECK(c.lit() == right_of_diagonal);
    }

    TEST_CASE("a line from a far point to a near one is the line between them, either way round") {
        constexpr int w = 64;
        constexpr int h = 48;
        canvas c(w, h);
        // The line through the origin of slope 41/97: no pixel centre near the surface lies on
        // it, nor halfway between two it passes, so its pixels are clear.
        for (const int power : {70, 900}) {
            CAPTURE(power);
            const point_d far{std::ldexp(97.0, power), std::ldexp(41.0, power)};
            const point_d origin{0.0, 0.0};
            const pixel_set thin = line_oracle(0, 0, 970, 410, w, h);
            const pixel_set thick = thick_oracle(0.0, 0.0, 970.0, 410.0, 4.0, w, h);
            for (const bool outward : {true, false}) {
                CAPTURE(outward);
                const point_d from = outward ? origin : far;
                const point_d to = outward ? far : origin;
                c.wipe();
                REQUIRE(c.r.draw_line(from, to));
                CHECK(c.lit() == thin);
                c.wipe();
                REQUIRE(c.r.draw_line_thick_solid(from, to, 4.0f));
                CHECK(c.lit() == thick);
            }
            // A triangle with that far corner is filled as one with a corner on the same line
            // but within where positions are held: its other far edge passes no pixel centre
            // near enough for the difference to tell.
            const point_d corner{0.0, 47.0};
            const point_d held{std::ldexp(97.0, 54), std::ldexp(41.0, 54)};
            c.wipe();
            REQUIRE(c.r.fill_polygon(std::vector<point_d>{origin, held, corner}));
            const pixel_set filled = c.lit();
            CHECK(filled.size() > 1000);
            c.wipe();
            REQUIRE(c.r.fill_polygon(std::vector<point_d>{origin, far, corner}));
            CHECK(c.lit() == filled);
            c.wipe();
            REQUIRE(c.r.fill_polygon(std::vector<point_d>{corner, far, origin}));
            CHECK(c.lit() == filled);
        }
        // From a near point off the origin to one about 2^56 away, exactly on its line.
        const point_d near_end{16.0, 8.0};
        const point_d far_end{16.0 + std::ldexp(97.0, 49), 8.0 + std::ldexp(41.0, 49)};
        const auto reds = [&] {
            std::vector<int> out;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    out.push_back(c.red(x, y));
                }
            }
            return out;
        };
        c.wipe();
        REQUIRE(c.r.draw_line_aa(near_end, point_d{16.0 + 970.0, 8.0 + 410.0}));
        const std::vector<int> aa = reds();
        for (const bool outward : {true, false}) {
            CAPTURE(outward);
            const point_d from = outward ? near_end : far_end;
            const point_d to = outward ? far_end : near_end;
            c.wipe();
            REQUIRE(c.r.draw_line_thick_solid(from, to, 4.0f));
            CHECK(c.lit() == thick_oracle(16.0, 8.0, 16.0 + 970.0, 8.0 + 410.0, 4.0, w, h));
            c.wipe();
            REQUIRE(c.r.draw_line_aa(from, to));
            CHECK(reds() == aa);
        }
    }

    TEST_CASE("thick and antialiased lines far longer than the surface keep their place across it") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        const double far = std::ldexp(1.0, 70);
        REQUIRE(c.r.draw_line_thick_solid(point_d{-far, -far}, point_d{far, far}, 4.0f));
        CHECK(c.lit() == thick_oracle(-100.0, -100.0, 100.0, 100.0, 4.0, w, h));
        c.wipe();
        REQUIRE(c.r.draw_line_thick_solid(point_d{-far, 7.5}, point_d{far, 7.5}, 3.0f));
        CHECK(c.lit() == thick_oracle(-100.0, 7.5, 100.0, 7.5, 3.0, w, h));

        // Antialiased: the same pixels, and the same coverage, as a line just past the surface.
        const auto drawn = [&](double reach) {
            c.wipe();
            REQUIRE(c.r.draw_line_aa(point_d{-reach, 7.25}, point_d{reach, 7.25}));
            std::vector<int> reds;
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    reds.push_back(c.red(x, y));
                }
            }
            return reds;
        };
        const std::vector<int> near = drawn(100.0);
        CHECK(near != std::vector<int>(static_cast<std::size_t>(w * h), 0));
        CHECK(drawn(far) == near);

        // Dashes and dots too: drawn where the line crosses.
        REQUIRE(c.r.set_line_style(line_style::dashed(6.0f, 2.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_d{-far, 7.5}, point_d{far, 7.5}, 3.0f));
        CHECK(includes(thick_oracle(-100.0, 7.5, 100.0, 7.5, 3.0, w, h), c.lit()));
        CHECK(c.lit().size() > static_cast<std::size_t>(w));
        REQUIRE(c.r.set_line_style(line_style::dotted(5.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_d{-far, 7.5}, point_d{far, 7.5}, 3.0f));
        CHECK_FALSE(c.lit().empty());
        for (const auto& p : c.lit()) {
            CHECK(std::abs(p.second - 7) <= 2);
        }
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("dashes and dots are pixels of the solid line") {
        constexpr int w = 60;
        constexpr int h = 50;
        canvas c(w, h);
        std::mt19937 gen(5);
        std::uniform_int_distribution<int> coord(-5, 64);
        for (int i = 0; i < 60; ++i) {
            const point_i a{coord(gen), coord(gen)};
            const point_i b{coord(gen), coord(gen)};
            c.wipe();
            REQUIRE(c.r.draw_line_solid(a, b));
            const pixel_set solid = c.lit();
            c.wipe();
            REQUIRE(c.r.draw_line_dashed(a, b, 3.0f, 2.0f));
            CHECK(includes(solid, c.lit()));
            c.wipe();
            REQUIRE(c.r.draw_line_dotted(a, b, 3.0f));
            CHECK(includes(solid, c.lit()));
        }
    }

    TEST_CASE("a line of no length is its pixel when its pattern starts in a dash or on a dot") {
        canvas c(10, 10);
        REQUIRE(c.r.draw_line_dashed(point_i{5, 5}, point_i{5, 5}, 4.0f, 2.0f));
        CHECK(c.lit() == pixel_set{{5, 5}});
        c.wipe();
        REQUIRE(c.r.draw_line_dashed(point_i{5, 5}, point_i{5, 5}, 4.0f, 2.0f, 4.5f)); // in the gap
        CHECK(c.lit().empty());
        REQUIRE(c.r.draw_line_dotted(point_i{5, 5}, point_i{5, 5}, 4.0f));
        CHECK(c.lit() == pixel_set{{5, 5}});
        c.wipe();
        REQUIRE(c.r.draw_line_dotted(point_i{5, 5}, point_i{5, 5}, 4.0f, 1.0f)); // its first dot further on
        CHECK(c.lit().empty());
    }

    TEST_CASE("a thick line covers the pixels whose centres lie within half its width") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        std::mt19937 gen(9);
        std::uniform_real_distribution<double> coord(-8.0, 48.0);
        std::uniform_real_distribution<double> width(0.5, 9.0);
        for (int i = 0; i < 80; ++i) {
            const double x0 = coord(gen);
            const double y0 = coord(gen);
            const double x1 = coord(gen);
            const double y1 = coord(gen);
            const auto t = static_cast<float>(width(gen));
            c.wipe();
            REQUIRE(c.r.draw_line_thick_solid(point_d{x0, y0}, point_d{x1, y1}, t));
            CHECK(c.lit() == thick_oracle(x0, y0, x1, y1, static_cast<double>(t), w, h));
        }
        // Level and upright, through pixel centres and between them.
        for (const double t : {1.0, 2.0, 3.0, 4.5, 7.0}) {
            CAPTURE(t);
            for (const auto& [x0, y0, x1, y1] : {std::array{10.0, 5.0, 10.0, 22.0}, std::array{10.5, 22.0, 10.5, 5.0},
                                                 std::array{4.0, 12.0, 33.0, 12.0}, std::array{33.0, 12.5, 4.0, 12.5},
                                                 std::array{7.3, 4.2, 7.3, 4.2}}) {
                c.wipe();
                REQUIRE(c.r.draw_line_thick_solid(point_d{x0, y0}, point_d{x1, y1}, static_cast<float>(t)));
                CHECK(c.lit() == thick_oracle(x0, y0, x1, y1, t, w, h));
            }
        }
        // A whole width across a row: that many pixels, the edge rule taking the one above.
        c.wipe();
        REQUIRE(c.r.draw_line_thick_solid(point_i{5, 10}, point_i{30, 10}, 2.0f));
        CHECK(c.red(12, 9) == 255);
        CHECK(c.red(12, 10) == 255);
        CHECK(c.red(12, 11) == 0);
        // Far off, the visible part only.
        c.wipe();
        REQUIRE(c.r.draw_line_thick_solid(point_d{-1e7, 5.0}, point_d{1e7, 25.0}, 3.0f));
        CHECK(c.lit() == thick_oracle(-1e7, 5.0, 1e7, 25.0, 3.0, w, h));
    }

    TEST_CASE("every shape draws each of its pixels once") {
        canvas c(64, 48);
        c.count_writes();
        const auto once = [&](const char* what, auto&& draw) {
            CAPTURE(what);
            c.wipe();
            REQUIRE(draw());
            CHECK_FALSE(c.lit().empty());
            CHECK(c.most_writes() == 1);
        };
        once("rect", [&] { return c.r.draw_rect(rect_i{3, 4, 6, 4}); });
        once("one-row rect", [&] { return c.r.draw_rect(rect_i{3, 4, 6, 1}); });
        once("one-column rect", [&] { return c.r.draw_rect(rect_i{3, 4, 1, 6}); });
        once("one-pixel rect", [&] { return c.r.draw_rect(rect_i{3, 4, 1, 1}); });
        once("polygon", [&] {
            return c.r.draw_polygon(std::vector<point_i>{{2, 2}, {40, 5}, {20, 40}, {5, 20}});
        });
        once("filled polygon", [&] {
            return c.r.fill_polygon(std::vector<point_i>{{2, 2}, {40, 5}, {20, 40}, {30, 20}, {5, 20}});
        });
        once("arrow", [&] { return c.r.draw_arrow(point_i{5, 5}, point_i{40, 30}, 12.0f); });
        once("thick arrow", [&] { return c.r.draw_arrow(point_i{5, 5}, point_i{40, 30}, 12.0f, 30.0f, 3.0f); });
        once("cross", [&] { return c.r.draw_cross(point_i{20, 20}, 9.0f); });
        once("thick cross", [&] { return c.r.draw_cross(point_i{20, 20}, 9.0f, 3.0f); });
        once("quadratic curve", [&] {
            return c.r.draw_bezier_quad(point_i{2, 40}, point_i{30, -30}, point_i{60, 40});
        });
        once("cubic curve", [&] {
            return c.r.draw_bezier_cubic(point_i{2, 40}, point_i{10, -20}, point_i{50, 60}, point_i{60, 5});
        });
        once("b-spline", [&] {
            return c.r.draw_bspline(std::vector<point_i>{{2, 40}, {10, 2}, {30, 45}, {50, 2}, {60, 40}});
        });
        once("catmull-rom", [&] {
            return c.r.draw_catmull_rom(std::vector<point_i>{{2, 40}, {10, 2}, {30, 45}, {50, 2}, {60, 40}});
        });
        once("curve", [&] {
            return c.r.draw_curve([](float t) {
                return point_f{30.0f + 20.0f * std::cos(t * 6.3f), 24.0f + 20.0f * std::sin(t * 6.3f)};
            }, 0.0f, 1.0f, 200);
        });
        once("dotted line", [&] { return c.r.draw_line_dotted(point_i{2, 3}, point_i{60, 13}, 1.0f); });
        once("circle", [&] { return c.r.draw_circle(point_i{30, 24}, 17); });
        once("filled circle", [&] { return c.r.fill_circle(point_i{30, 24}, 17); });
        once("ellipse", [&] { return c.r.draw_ellipse(point_i{30, 24}, 25, 9); });
        once("filled ellipse", [&] { return c.r.fill_ellipse(point_i{30, 24}, 25, 9); });
        once("arc", [&] { return c.r.draw_ellipse_arc(point_i{30, 24}, 25, 9, 0.5f, 5.0f); });
        once("wrapping arc", [&] { return c.r.draw_ellipse_arc(point_i{30, 24}, 17, 17, 5.0f, 2.0f); });
        once("dashed line", [&] { return c.r.draw_line_dashed(point_i{2, 3}, point_i{60, 40}, 3.0f, 1.0f); });
        once("gradient", [&] {
            const color one{1, 1, 1, 255};
            return c.r.fill_rect_gradient(rect_i{3, 4, 30, 20}, one, one, one, one);
        });
        once("blended surface", [&] {
            surface_renderer source(20, 10, SDL_PIXELFORMAT_ARGB8888);
            REQUIRE(source.set_draw_color(color{1, 1, 1, 255}));
            REQUIRE(source.clear());
            return c.r.blend_surface(source, std::optional<rect_i>{}, point_i{5, 5}, blend_mode::add);
        });
        REQUIRE(c.r.set_line_style(line_style::dashed(4.0f, 0.5f)));
        once("thick dashes that touch", [&] { return c.r.draw_line_thick(point_i{2, 3}, point_i{60, 40}, 5.0f); });
        REQUIRE(c.r.set_line_style(line_style::dotted(2.0f)));
        once("thick dots that overlap", [&] { return c.r.draw_line_thick(point_i{2, 3}, point_i{60, 40}, 7.0f); });
        REQUIRE(c.r.set_line_style(line_style::solid()));

        // Antialiased, a pixel takes at most the whole colour, once.
        REQUIRE(c.r.set_draw_color(color{100, 100, 100, 255}));
        const auto at_most_once = [&](const char* what, auto&& draw) {
            CAPTURE(what);
            c.wipe();
            REQUIRE(draw());
            CHECK_FALSE(c.lit().empty());
            CHECK(c.most_writes() <= 100);
        };
        at_most_once("antialiased line", [&] { return c.r.draw_line_aa(point_f{2.3f, 3.6f}, point_f{60.2f, 40.7f}); });
        at_most_once("antialiased steep line", [&] {
            return c.r.draw_line_aa(point_f{20.3f, 1.6f}, point_f{25.2f, 46.7f});
        });
        at_most_once("antialiased polygon", [&] {
            return c.r.draw_polygon_aa(
                std::vector<point_f>{{2.5f, 2.2f}, {40.1f, 5.7f}, {20.4f, 40.0f}, {5.0f, 20.3f}});
        });
    }

    TEST_CASE("an antialiased polygon covers each pixel by its edges' largest coverage, once") {
        constexpr int w = 48;
        constexpr int h = 44;
        canvas c(w, h);
        REQUIRE(c.r.set_draw_color(color{200, 200, 200, 255}));
        REQUIRE(c.r.set_draw_blend_mode(blend_mode::add));
        const std::vector<point_f> corners{{2.5f, 2.2f}, {40.1f, 5.7f}, {20.4f, 40.0f}, {5.0f, 20.3f}};
        std::vector<int> largest(static_cast<std::size_t>(w * h), 0);
        for (std::size_t i = 0; i < corners.size(); ++i) {
            c.wipe();
            REQUIRE(c.r.draw_line_aa(corners[i], corners[(i + 1) % corners.size()]));
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    int& most = largest[static_cast<std::size_t>(y * w + x)];
                    most = std::max(most, c.red(x, y));
                }
            }
        }
        c.wipe();
        REQUIRE(c.r.draw_polygon_aa(corners));
        std::vector<int> drawn;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                drawn.push_back(c.red(x, y));
            }
        }
        CHECK(drawn == largest);
    }

    TEST_CASE("a filled polygon covers its outline") {
        constexpr int w = 50;
        constexpr int h = 40;
        canvas c(w, h);
        std::mt19937 gen(13);
        std::uniform_int_distribution<int> coord(-6, 55);
        std::uniform_int_distribution<int> corners(3, 7);
        for (int i = 0; i < 60; ++i) {
            std::vector<point_i> vertices;
            const int n = corners(gen);
            for (int k = 0; k < n; ++k) {
                vertices.push_back(point_i{coord(gen), coord(gen)});
            }
            c.wipe();
            REQUIRE(c.r.draw_polygon(vertices));
            const pixel_set outline = c.lit();
            c.wipe();
            REQUIRE(c.r.fill_polygon(vertices));
            CHECK(includes(c.lit(), outline));
        }
        // A rectangle's fill is its outline and the pixels between.
        c.wipe();
        REQUIRE(c.r.draw_rect(rect_i{4, 5, 9, 7}));
        const pixel_set outline = c.lit();
        c.wipe();
        REQUIRE(c.r.fill_rect(rect_i{4, 5, 9, 7}));
        CHECK(includes(c.lit(), outline));
        CHECK(c.lit().size() == 63u);
    }

    TEST_CASE("fill_polygon_area fills the pixels whose centres lie inside, a centre on an edge inside where the "
              "polygon lies right of it or below a level one") {
        constexpr int w = 40;
        constexpr int h = 32;
        canvas c(w, h);
        c.count_writes();
        // A square whose corners lie between pixels, and one whose corners are centres: the same
        // 4 x 4 pixels, its left and top edges in, its right and bottom ones out.
        pixel_set square;
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                square.insert({x + 2, y + 3});
            }
        }
        REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{1.5, 2.5}, {5.5, 2.5}, {5.5, 6.5}, {1.5, 6.5}}));
        CHECK(c.lit() == square);
        c.wipe();
        REQUIRE(c.r.fill_polygon_area(std::vector<point_i>{{2, 3}, {6, 3}, {6, 7}, {2, 7}}));
        CHECK(c.lit() == square);
        // Either winding.
        c.wipe();
        REQUIRE(c.r.fill_polygon_area(std::vector<point_i>{{2, 3}, {2, 7}, {6, 7}, {6, 3}}));
        CHECK(c.lit() == square);

        // Polygons with corners on quarter pixels, convex, concave and crossing themselves, so
        // centres often lie on edges and corners: as the exact even-odd count gives, each pixel
        // once.
        std::mt19937 gen(29);
        std::uniform_int_distribution<long long> coord_x(-24, 4 * (w + 6));
        std::uniform_int_distribution<long long> coord_y(-24, 4 * (h + 6));
        std::uniform_int_distribution<int> corners(3, 8);
        std::uniform_int_distribution<int> grid(0, 2);
        for (int i = 0; i < 300; ++i) {
            // Corners on whole pixels, half pixels or quarter pixels.
            const long long step = grid(gen) == 0 ? 4 : (grid(gen) == 0 ? 2 : 1);
            std::vector<std::pair<long long, long long>> quarters;
            std::vector<point_d> vertices;
            const int n = corners(gen);
            for (int k = 0; k < n; ++k) {
                const long long qx = coord_x(gen) / step * step;
                const long long qy = coord_y(gen) / step * step;
                quarters.emplace_back(qx, qy);
                vertices.push_back(point_d{static_cast<double>(qx) / 4.0, static_cast<double>(qy) / 4.0});
            }
            CAPTURE(i);
            c.wipe();
            REQUIRE(c.r.fill_polygon_area(vertices));
            CHECK(c.lit() == area_oracle(quarters, w, h));
            CHECK(c.most_writes() <= 1);
        }

        // Polygons that share an edge share no pixel: a fan of triangles from a centre covers
        // what the whole does, each pixel once.
        c.wipe();
        const std::vector<point_d> ring{{3.0, 2.0}, {30.25, 4.5}, {36.0, 20.0}, {20.5, 29.0}, {5.0, 22.75}};
        for (std::size_t k = 0; k < ring.size(); ++k) {
            REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{18.0, 14.0}, ring[k], ring[(k + 1) % ring.size()]}));
        }
        const pixel_set fanned = c.lit();
        CHECK(c.most_writes() == 1);
        c.wipe();
        REQUIRE(c.r.fill_polygon_area(ring));
        CHECK(c.lit() == fanned);

        // Corners anywhere: an edge two polygons share, walked one way by each, crosses each row
        // at one place, so a fan from any point covers what the whole does, each pixel once.
        c.wipe();
        REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{11.9, 21.1}, {0.6, 32.4}, {0.0, 21.1}}));
        REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{0.6, 32.4}, {11.9, 21.1}, {11.9, 32.4}}));
        CHECK(c.most_writes() == 1);
        {
            const pixel_set halves = c.lit();
            c.wipe();
            REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{0.0, 21.1}, {11.9, 21.1}, {11.9, 32.4}, {0.6, 32.4}}));
            CHECK(c.lit() == halves);
        }
        std::uniform_real_distribution<double> real_x(-3.0, w + 3.0);
        std::uniform_real_distribution<double> real_y(-3.0, h + 3.0);
        // A sixth of a turn each, jittered, so two corners in a row are well under half a turn
        // and well over nothing apart: the polygon is star-shaped about the centre, which the
        // fan's triangles share, and stays so with every point moved to the nearest third of a
        // pixel. Thirds are not doubles, so crossings fall a hair either side of whole numbers,
        // where an edge worked out from either end would round two ways.
        constexpr double sixth = 6.283185307179586 / 6.0;
        std::uniform_real_distribution<double> jitter(0.2 * sixth, 0.8 * sixth);
        std::uniform_real_distribution<double> reach(4.0, 25.0);
        const auto thirds = [](double v) { return std::round(v * 3.0) / 3.0; };
        for (int i = 0; i < 200; ++i) {
            CAPTURE(i);
            const point_d centre{thirds(real_x(gen)), thirds(real_y(gen))};
            std::vector<point_d> around;
            for (int k = 0; k < 6; ++k) {
                const double a = sixth * k + jitter(gen);
                const double r = reach(gen);
                around.push_back(point_d{thirds(centre.x + r * std::cos(a)), thirds(centre.y + r * std::sin(a))});
            }
            c.wipe();
            for (std::size_t k = 0; k < around.size(); ++k) {
                const point_d& next = around[(k + 1) % around.size()];
                REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{centre, around[k], next}));
            }
            const pixel_set fan = c.lit();
            CHECK(c.most_writes() <= 1);
            c.wipe();
            REQUIRE(c.r.fill_polygon_area(around));
            CHECK(c.lit() == fan);
        }

        // No outline: a sliver less than a pixel wide between centres fills nothing, where
        // fill_polygon draws its outline.
        c.wipe();
        REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{2.0, 5.2}, {30.0, 5.2}, {30.0, 5.8}, {2.0, 5.8}}));
        CHECK(c.lit().empty());

        // Too few corners, or one not finite, is refused.
        const double nan = std::numeric_limits<double>::quiet_NaN();
        CHECK_FALSE(c.r.fill_polygon_area(std::vector<point_d>{{0, 0}, {5, 0}}));
        CHECK_FALSE(c.r.fill_polygon_area(std::vector<point_d>{{0, 0}, {5, 0}, {nan, 5}}));
    }

    TEST_CASE("fill_polygon_area keeps to the clip rectangle, and a polygon far off draws what shows") {
        constexpr int w = 30;
        constexpr int h = 20;
        canvas c(w, h);
        c.count_writes();
        REQUIRE(c.r.set_clip_rect(std::optional<rect_i>{rect_i{5, 4, 10, 6}}));
        REQUIRE(c.r.fill_polygon_area(std::vector<point_i>{{-10, -10}, {50, -10}, {50, 50}, {-10, 50}}));
        CHECK(c.lit().size() == 60u);
        CHECK(c.lit().count({5, 4}) == 1u);
        CHECK(c.lit().count({14, 9}) == 1u);
        REQUIRE(c.r.reset_clip_rect());

        // A triangle whose corners are past 2^61: the pixels right of its diagonal, give or take
        // the diagonal's own.
        c.wipe();
        REQUIRE(c.r.fill_polygon_area(std::vector<point_d>{{-1e30, -1e30}, {1e30, 1e30}, {1e30, -1e30}}));
        const pixel_set lit = c.lit();
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (x > y) {
                    CHECK(lit.count({x, y}) == 1u);
                } else if (x < y) {
                    CHECK(lit.count({x, y}) == 0u);
                }
            }
        }
        CHECK(c.most_writes() == 1);
    }

    TEST_CASE("a circle or ellipse fills the pixels whose edge facing the centre is inside, its outline the "
              "ones with a side outside") {
        constexpr int w = 90;
        constexpr int h = 70;
        canvas c(w, h);
        std::mt19937 gen(17);
        std::uniform_int_distribution<int> axis(1, 45);
        std::uniform_int_distribution<int> xs(-10, w + 10);
        std::uniform_int_distribution<int> ys(-10, h + 10);
        for (int i = 0; i < 120; ++i) {
            const int a = axis(gen);
            const int b = i % 2 == 0 ? a : axis(gen);
            const int cx = xs(gen);
            const int cy = ys(gen);
            CAPTURE(a);
            CAPTURE(b);
            CAPTURE(cx);
            CAPTURE(cy);
            c.wipe();
            if (a == b) {
                REQUIRE(c.r.draw_circle(point_i{cx, cy}, a));
            } else {
                REQUIRE(c.r.draw_ellipse(point_i{cx, cy}, a, b));
            }
            const pixel_set outline = c.lit();
            CHECK(outline == ellipse_oracle(cx, cy, a, b, false, w, h));
            c.wipe();
            if (a == b) {
                REQUIRE(c.r.fill_circle(point_i{cx, cy}, a));
            } else {
                REQUIRE(c.r.fill_ellipse(point_i{cx, cy}, a, b));
            }
            CHECK(c.lit() == ellipse_oracle(cx, cy, a, b, true, w, h));
            CHECK(includes(c.lit(), outline));
        }
        // The centre rounds as a point does.
        c.wipe();
        REQUIRE(c.r.fill_circle(point_f{20.5f, 19.4f}, 6));
        CHECK(c.lit() == ellipse_oracle(21, 19, 6, 6, true, w, h));
    }

    TEST_CASE("a radius of 0 is the centre pixel, a zero semi-axis the line along the other, as on a renderer") {
        canvas c(40, 30);
        const auto drawn = [&](auto&& draw) {
            c.wipe();
            REQUIRE(draw());
            return c.lit();
        };
        const pixel_set centre{{10, 10}};
        CHECK(drawn([&] { return c.r.draw_circle(point_i{10, 10}, 0); }) == centre);
        CHECK(drawn([&] { return c.r.fill_circle(point_i{10, 10}, 0); }) == centre);
        CHECK(drawn([&] { return c.r.draw_ellipse(point_i{10, 10}, 0, 0); }) == centre);
        CHECK(drawn([&] { return c.r.fill_ellipse(point_i{10, 10}, 0, 0); }) == centre);
        // Whatever the angles: a point has none.
        CHECK(drawn([&] { return c.r.draw_ellipse_arc(point_i{10, 10}, 0, 0, 1.0f, 2.0f); }) == centre);
        CHECK(drawn([&] { return c.r.draw_circle(point_i{-1, 10}, 0); }).empty());

        pixel_set across;
        pixel_set down;
        for (int i = -3; i <= 3; ++i) {
            across.insert({10 + i, 10});
            down.insert({10, 10 + i});
        }
        CHECK(drawn([&] { return c.r.draw_ellipse(point_i{10, 10}, 3, 0); }) == across);
        CHECK(drawn([&] { return c.r.fill_ellipse(point_i{10, 10}, 3, 0); }) == across);
        CHECK(drawn([&] { return c.r.draw_ellipse(point_i{10, 10}, 0, 3); }) == down);
        CHECK(drawn([&] { return c.r.fill_ellipse(point_i{10, 10}, 0, 3); }) == down);
        CHECK(drawn([&] { return c.r.draw_ellipse_arc(point_i{10, 10}, 3, 0, 0.0f, 7.0f); }) == across);
    }

    TEST_CASE("a circle's radius is not negative; one far off or larger than the surface draws what shows") {
        canvas c(40, 30);
        CHECK_FALSE(c.r.draw_circle(point_i{10, 10}, -1));
        CHECK_FALSE(c.r.fill_circle(point_i{10, 10}, -3));
        CHECK_FALSE(c.r.draw_ellipse(point_i{10, 10}, 5, -1));
        CHECK_FALSE(c.r.fill_ellipse(point_i{10, 10}, -1, 5));
        CHECK_FALSE(c.r.fill_circle(point_f{std::numeric_limits<float>::quiet_NaN(), 1.0f}, 3));
        CHECK(c.lit().empty());

        REQUIRE(c.r.fill_circle(point_d{-1e15, 10.0}, 1000));
        REQUIRE(c.r.draw_ellipse(point_d{10.0, 1e15}, 1000, 2000));
        CHECK(c.lit().empty());

        constexpr int huge = std::numeric_limits<int>::max();
        REQUIRE(c.r.fill_circle(point_i{20, 15}, huge));
        CHECK(c.lit().size() == 1200u);
        c.wipe();
        REQUIRE(c.r.draw_circle(point_i{20, 15}, huge));
        CHECK(c.lit().empty());
        // The outline of a circle whose top row is the surface's.
        REQUIRE(c.r.draw_circle(point_i{20, huge / 2}, huge / 2));
        CHECK(c.red(20, 0) == 255);
        CHECK(c.red(20, 1) == 0);
    }

    TEST_CASE("an arc is the outline's pixels whose angle from the centre lies within it") {
        constexpr int w = 80;
        constexpr int h = 60;
        constexpr float pi = 3.14159265358979f;
        canvas c(w, h);
        const auto arc = [&](int a, int b, float start, float end) {
            c.wipe();
            REQUIRE(c.r.draw_ellipse_arc(point_i{40, 30}, a, b, start, end));
            return c.lit();
        };
        for (const auto& [a, b] : {std::pair{20, 20}, std::pair{33, 12}, std::pair{9, 25}}) {
            CAPTURE(a);
            CAPTURE(b);
            const pixel_set outline = ellipse_oracle(40, 30, a, b, false, w, h);
            // A full turn, however its end rounds, is the whole outline.
            CHECK(arc(a, b, 0.0f, 2.0f * pi) == outline);
            CHECK(arc(a, b, 1.0f, 1.0f + 2.0f * pi) == outline);
            CHECK(arc(a, b, -7.0f, 30.0f) == outline);
            // Two arcs meeting at their ends make the outline between them.
            for (const float split : {0.3f, 1.0f, 2.5f, 4.0f}) {
                const pixel_set one = arc(a, b, split, split + 2.0f);
                const pixel_set other = arc(a, b, split + 2.0f, split + 2.0f * pi);
                CHECK(includes(outline, one));
                CHECK(includes(outline, other));
                pixel_set both = one;
                both.insert(other.begin(), other.end());
                CHECK(both == outline);
            }
            // Angles turn from +x towards +y, which is down.
            const pixel_set quarter = arc(a, b, 0.0f, pi / 2.0f);
            for (const auto& [x, y] : outline) {
                const bool inside = x > 40 && y > 30;
                const bool beyond = x < 40 || y < 30;
                if (inside) {
                    CHECK(quarter.count({x, y}) == 1u);
                }
                if (beyond) {
                    CHECK(quarter.count({x, y}) == 0u);
                }
            }
            // From straight up through +x to straight down: the right half, wrapping through 0.
            const pixel_set right = arc(a, b, 3.0f * pi / 2.0f, pi / 2.0f);
            for (const auto& [x, y] : outline) {
                if (x > 40) {
                    CHECK(right.count({x, y}) == 1u);
                }
                if (x < 40) {
                    CHECK(right.count({x, y}) == 0u);
                }
            }
        }
        // A huge angle is worked out, not stepped through.
        c.wipe();
        REQUIRE(c.r.draw_ellipse_arc(point_i{40, 30}, 20, 20, 1e30f, 2e30f)); // more than a turn
        CHECK(c.lit() == ellipse_oracle(40, 30, 20, 20, false, w, h));
    }

    TEST_CASE("an arc's radii are not negative, its angles finite; a huge one draws what shows") {
        canvas c(40, 30);
        CHECK_FALSE(c.r.draw_ellipse_arc(point_i{20, 15}, -1, 5, 0.0f, 1.0f));
        CHECK_FALSE(c.r.draw_ellipse_arc(point_i{20, 15}, 5, -5, 0.0f, 1.0f));
        CHECK_FALSE(c.r.draw_ellipse_arc(point_i{20, 15}, 5, 5, std::numeric_limits<float>::quiet_NaN(), 1.0f));
        CHECK_FALSE(c.r.draw_ellipse_arc(point_i{20, 15}, 5, 5, 0.0f, std::numeric_limits<float>::infinity()));
        CHECK(c.lit().empty());

        constexpr int huge = std::numeric_limits<int>::max() / 2;
        constexpr float pi = 3.14159265358979f;
        // The circle's top row is the surface's; the upper half holds it, the lower does not.
        REQUIRE(c.r.draw_ellipse_arc(point_i{20, huge}, huge, huge, 0.0f, pi));
        CHECK(c.lit().empty());
        REQUIRE(c.r.draw_ellipse_arc(point_i{20, huge}, huge, huge, pi, 2.0f * pi - 0.5f));
        CHECK(c.red(20, 0) == 255);
        CHECK(c.red(20, 1) == 0);
        c.wipe();
        REQUIRE(c.r.draw_ellipse_arc(point_d{-1e15, 15.0}, 1000, 1000, 0.0f, 1.0f));
        CHECK(c.lit().empty());
    }

    TEST_CASE("a thick dotted line's dots are thick lines of no length at their places") {
        canvas c(60, 30);
        REQUIRE(c.r.set_line_style(line_style::dotted(20.0f)));
        REQUIRE(c.r.draw_line_thick(point_i{5, 15}, point_i{55, 15}, 6.0f));
        pixel_set expected;
        for (const int x : {5, 25, 45}) {
            const pixel_set dot = thick_oracle(x, 15, x, 15, 6.0, 60, 30);
            expected.insert(dot.begin(), dot.end());
        }
        CHECK(c.lit() == expected);
        // At a fraction of a pixel, and slanted.
        c.wipe();
        REQUIRE(c.r.set_line_style(line_style::dotted(15.0f, 3.0f)));
        REQUIRE(c.r.draw_line_thick(point_d{4.3, 3.6}, point_d{50.2, 26.1}, 4.5f));
        expected.clear();
        const double length = std::hypot(50.2 - 4.3, 26.1 - 3.6);
        for (double at = 12.0; at <= length; at += 15.0) {
            const double x = 4.3 + (50.2 - 4.3) * at / length;
            const double y = 3.6 + (26.1 - 3.6) * at / length;
            const pixel_set dot = thick_oracle(x, y, x, y, 4.5, 60, 30);
            expected.insert(dot.begin(), dot.end());
        }
        CHECK(c.lit() == expected);
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a thick line of no length is a dot or a dash where its pattern starts with one") {
        canvas c(20, 20);
        const pixel_set dot = thick_oracle(10, 10, 10, 10, 5.0, 20, 20);
        const auto drawn = [&](const line_style& style) {
            REQUIRE(c.r.set_line_style(style));
            c.wipe();
            REQUIRE(c.r.draw_line_thick(point_i{10, 10}, point_i{10, 10}, 5.0f));
            return c.lit();
        };
        CHECK(drawn(line_style::dashed(4.0f, 2.0f)) == dot);
        CHECK(drawn(line_style::dashed(4.0f, 2.0f, 3.5f)) == dot);
        CHECK(drawn(line_style::dashed(4.0f, 2.0f, 4.5f)).empty()); // in the gap
        CHECK(drawn(line_style::dotted(4.0f)) == dot);
        CHECK(drawn(line_style::dotted(4.0f, 1.0f)).empty()); // its first dot further on
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a thick dashed or dotted line far wider than the surface costs its visible pixels") {
        // A level line whose lower edge is 5 rows down the surface, half a billion pixels wide:
        // its dashes and dots, a pixel apart, fill the rows above the edge.
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        c.count_writes();
        const double r = 5e8;
        pixel_set above;
        for (int y = 0; y < 5; ++y) {
            for (int x = 0; x < w; ++x) {
                above.insert({x, y});
            }
        }
        for (const line_style& style : {line_style::dashed(1.0f, 1.0f), line_style::dotted(1.0f)}) {
            CAPTURE(static_cast<int>(style.type));
            REQUIRE(c.r.set_line_style(style));
            c.wipe();
            REQUIRE(c.r.draw_line_thick(point_d{-4.0 * r, 5.0 - r}, point_d{4.0 * r, 5.0 - r},
                                        static_cast<float>(2.0 * r)));
            CHECK(c.lit() == above);
            CHECK(c.most_writes() == 1);
        }
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a thick dashed or dotted line as wide as floats go covers the surface once") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        c.count_writes();
        struct wide {
            double reach;
            float width;
        };
        for (const wide line : {wide{1e17, 1e17f}, wide{1e20, 1e30f}, wide{1e30, std::numeric_limits<float>::max()}}) {
            CAPTURE(line.reach);
            for (const line_style& style : {line_style::dashed(3.0f, 2.0f), line_style::dotted(4.0f)}) {
                CAPTURE(static_cast<int>(style.type));
                REQUIRE(c.r.set_line_style(style));
                c.wipe();
                REQUIRE(c.r.draw_line_thick(point_d{-line.reach, 5.0}, point_d{line.reach, 5.0}, line.width));
                CHECK(c.lit().size() == static_cast<std::size_t>(w * h));
                CHECK(c.most_writes() == 1);
            }
        }
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a thick dash cut to nothing at the line's end leaves the one before it whole") {
        // Dashes of 4 every 5 from x = 5; the third starts where the line ends and is nothing,
        // while the second's round end reaches past it.
        canvas c(30, 20);
        REQUIRE(c.r.set_line_style(line_style::dashed(4.0f, 1.0f)));
        REQUIRE(c.r.draw_line_thick(point_i{5, 10}, point_i{15, 10}, 6.0f));
        pixel_set expected = thick_oracle(5.0, 10.0, 9.0, 10.0, 6.0, 30, 20);
        const pixel_set second = thick_oracle(10.0, 10.0, 14.0, 10.0, 6.0, 30, 20);
        expected.insert(second.begin(), second.end());
        CHECK(c.lit() == expected);
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a thick dash or dot at the line's end ends where the line does") {
        constexpr int w = 50;
        constexpr int h = 50;
        canvas c(w, h);
        // (45, 14) is exactly a half width above the end, on an edge that faces up.
        REQUIRE(c.r.draw_line_thick_solid(point_i{13, 45}, point_i{45, 15}, 2.0f));
        const pixel_set solid = c.lit();
        REQUIRE(solid.count({45, 14}) == 1);
        REQUIRE(c.r.set_line_style(line_style::dashed(1000.0f, 1.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_i{13, 45}, point_i{45, 15}, 2.0f));
        CHECK(c.lit() == solid);
        REQUIRE(c.r.set_line_style(line_style::dashed(4.0f, 4.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_i{13, 45}, point_i{45, 15}, 2.0f));
        CHECK(c.lit().count({45, 14}) == 1);
        // A line 25 long along (24, 7), its second dot on its end: 25 times the unit vector is
        // not quite (24, 7).
        REQUIRE(c.r.set_line_style(line_style::dotted(25.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_i{5, 5}, point_i{29, 12}, 2.0f));
        pixel_set dots = thick_oracle(5.0, 5.0, 5.0, 5.0, 2.0, w, h);
        const pixel_set end = thick_oracle(29.0, 12.0, 29.0, 12.0, 2.0, w, h);
        REQUIRE(end.count({29, 11}) == 1);
        dots.insert(end.begin(), end.end());
        CHECK(c.lit() == dots);
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("a pattern on a line far longer than the surface is drawn where it crosses") {
        constexpr int w = 40;
        constexpr int h = 30;
        canvas c(w, h);
        // Dots 4 apart from x = -10^15, which is a multiple of 4.
        REQUIRE(c.r.draw_line_dotted(point_d{-1e15, 5.0}, point_d{1e15, 5.0}, 4.0f));
        pixel_set dots;
        for (int x = 0; x < w; x += 4) {
            dots.insert({x, 5});
        }
        CHECK(c.lit() == dots);
        // Dashes of 4 every 8 from x = -10^12, a multiple of 8, as thick lines of their own.
        REQUIRE(c.r.set_line_style(line_style::dashed(4.0f, 4.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_d{-1e12, 15.0}, point_d{1e12, 15.0}, 3.0f));
        pixel_set dashes;
        for (int x = -8; x < w + 8; x += 8) {
            const pixel_set one = thick_oracle(x, 15.0, x + 4.0, 15.0, 3.0, w, h);
            dashes.insert(one.begin(), one.end());
        }
        CHECK(c.lit() == dashes);
        REQUIRE(c.r.set_line_style(line_style::dotted(5.0f)));
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_d{-1e12, 15.0}, point_d{1e12, 15.0}, 3.0f));
        pixel_set thick_dots;
        for (int x = 0; x < w + 5; x += 5) {
            const pixel_set one = thick_oracle(x, 15.0, x, 15.0, 3.0, w, h);
            thick_dots.insert(one.begin(), one.end());
        }
        CHECK(c.lit() == thick_dots);
        REQUIRE(c.r.set_line_style(line_style::solid()));
    }

    TEST_CASE("drawing keeps to the clip rectangle") {
        canvas c(60, 50);
        REQUIRE(c.r.set_clip_rect(std::optional<rect_i>{rect_i{10, 12, 20, 15}}));
        const auto inside = [](const pixel_set& pixels) {
            return std::all_of(pixels.begin(), pixels.end(), [](const auto& p) {
                return p.first >= 10 && p.first < 30 && p.second >= 12 && p.second < 27;
            });
        };
        REQUIRE(c.r.fill_polygon(std::vector<point_i>{{-100, -100}, {200, -50}, {30, 300}}));
        CHECK(inside(c.lit()));
        CHECK(c.lit().size() == 300u);
        c.wipe();
        REQUIRE(c.r.fill_rect(rect_i{-5, -5, 100, 100}));
        CHECK(c.lit().size() == 300u);
        c.wipe();
        REQUIRE(c.r.fill_rect_gradient(rect_i{0, 0, 60, 50}, color{255, 0, 0, 255}, color{255, 0, 0, 255},
                                       color{255, 0, 0, 255}, color{255, 0, 0, 255}));
        CHECK(c.lit().size() == 300u);
        c.wipe();
        REQUIRE(c.r.draw_line_thick(point_i{0, 0}, point_i{59, 49}, 9.0f));
        CHECK(inside(c.lit()));
        CHECK_FALSE(c.lit().empty());
        c.wipe();
        REQUIRE(c.r.fill_circle(point_i{20, 20}, 30));
        CHECK(c.lit().size() == 300u);
        c.wipe();
        REQUIRE(c.r.fill_ellipse(point_i{20, 40}, 8, 16));
        CHECK(inside(c.lit()));
        CHECK(c.lit() == [&] {
            pixel_set clipped;
            for (const auto& p : ellipse_oracle(20, 40, 8, 16, true, 60, 50)) {
                if (p.first >= 10 && p.first < 30 && p.second >= 12 && p.second < 27) {
                    clipped.insert(p);
                }
            }
            return clipped;
        }());
    }

    TEST_CASE("the clip rectangle is kept as its part of the surface") {
        surface_renderer r(50, 40, SDL_PIXELFORMAT_ARGB8888);
        REQUIRE(r.set_clip_rect(std::optional<rect_i>{rect_i{-10, -10, 1000, 1000}}));
        CHECK(*r.get_clip_rect() == std::optional<rect_i>{rect_i{0, 0, 50, 40}});
        REQUIRE(r.set_clip_rect(std::optional<rect_i>{rect_i{60, 0, 10, 10}}));
        CHECK(*r.get_clip_rect() == std::optional<rect_i>{rect_i{0, 0, 0, 0}});
        constexpr int big = std::numeric_limits<int>::max();
        REQUIRE(r.set_clip_rect(std::optional<rect_i>{rect_i{big - 5, big - 5, big, big}}));
        CHECK(*r.get_clip_rect() == std::optional<rect_i>{rect_i{0, 0, 0, 0}});
        REQUIRE(r.set_clip_rect(std::optional<rect_i>{rect_i{-big, -big, big, big}}));
        CHECK(*r.get_clip_rect() == std::optional<rect_i>{rect_i{0, 0, 0, 0}});
        REQUIRE(r.set_clip_rect(std::optional<rect_f>{rect_f{2.5f, 3.4f, 10.4f, 5.5f}}));
        CHECK(*r.get_clip_rect() == std::optional<rect_i>{rect_i{3, 3, 10, 6}});
        REQUIRE(r.reset_clip_rect());
        CHECK_FALSE(r.get_clip_rect()->has_value());
    }

    TEST_CASE("a renderer moved onto another keeps drawing on its own surface") {
        surface_renderer wide(4, 4, SDL_PIXELFORMAT_ARGB8888);
        surface_renderer narrow(4, 4, SDL_PIXELFORMAT_RGB24);
        SDL_Surface* target = narrow.get_surface();
        REQUIRE(target != nullptr);
        REQUIRE(narrow.set_line_style(line_style::dashed(2.0f, 1.0f)));
        REQUIRE(narrow.set_draw_color(color{10, 20, 30, 255}));
        REQUIRE(wide.draw_point(point_i{0, 0})); // the wide surface's format, before the move
        wide = std::move(narrow);
        CHECK(wide.get_surface() == target);
        CHECK(narrow.get_surface() == nullptr); // NOLINT(bugprone-use-after-move)
        CHECK(wide.get_line_style()->type == line_style_type::dashed);
        REQUIRE(wide.draw_point(point_i{3, 3}));
        Uint8 r, g, b, a;
        REQUIRE(SDL_ReadSurfacePixel(target, 3, 3, &r, &g, &b, &a));
        CHECK(int{r} == 10);
        CHECK(int{g} == 20);
        CHECK(int{b} == 30);
        CHECK_FALSE(narrow.draw_point(point_i{0, 0})); // NOLINT(bugprone-use-after-move)

        surface_renderer moved(std::move(wide));
        CHECK(moved.get_surface() == target);
        REQUIRE(moved.draw_point(point_i{2, 2}));
    }

    TEST_CASE("a gradient mixes its corners over the whole rectangle") {
        canvas c(10, 4);
        const color red{255, 0, 0, 255};
        const color blue{0, 0, 255, 255};
        REQUIRE(c.r.fill_rect_gradient(rect_i{1, 1, 1, 1}, red, blue, blue, blue));
        CHECK(c.red(1, 1) == 255); // one pixel: the top-left colour
        c.wipe();
        REQUIRE(c.r.fill_rect_gradient(rect_i{0, 0, 3, 1}, red, blue, blue, red));
        CHECK(c.red(0, 0) == 255);
        CHECK(c.red(1, 0) == 128);
        CHECK(c.red(2, 0) == 0);
        // Clipped, the pixels left keep the colours they had.
        c.wipe();
        REQUIRE(c.r.set_clip_rect(std::optional<rect_i>{rect_i{1, 0, 1, 1}}));
        REQUIRE(c.r.fill_rect_gradient(rect_i{0, 0, 3, 1}, red, blue, blue, red));
        CHECK(c.red(1, 0) == 128);
        CHECK(c.red(0, 0) == 0);
        REQUIRE(c.r.reset_clip_rect());
        // A translucent gradient blends once, as a translucent fill does.
        c.wipe();
        REQUIRE(c.r.set_draw_blend_mode(blend_mode::blend));
        const color half{255, 0, 0, 128};
        REQUIRE(c.r.fill_rect_gradient(rect_i{0, 0, 2, 2}, half, half, half, half));
        REQUIRE(c.r.set_draw_color(half));
        REQUIRE(c.r.fill_rect(rect_i{2, 0, 2, 2}));
        CHECK(c.red(0, 0) == c.red(2, 0));
        CHECK(c.red(0, 0) == 128);
    }

    TEST_CASE("blend_surface draws the part of the source area within the source, read in its own format") {
        surface_renderer source(4, 4, SDL_PIXELFORMAT_RGB565);
        SDL_Surface* src = source.get_surface();
        REQUIRE(src != nullptr);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                REQUIRE(SDL_WriteSurfacePixel(src, x, y, static_cast<Uint8>(x * 80), static_cast<Uint8>(y * 80), 255,
                                              255));
            }
        }
        canvas c(20, 20);
        REQUIRE(c.r.blend_surface(source, std::optional<rect_i>{rect_i{-2, -1, 4, 4}}, point_i{10, 10},
                                  blend_mode::none));
        // Source columns 0-1 and rows 0-2 remain, landing two right and one down of (10, 10).
        pixel_set drawn;
        for (int y = 0; y < 20; ++y) {
            for (int x = 0; x < 20; ++x) {
                Uint8 r, g, b, a;
                REQUIRE(SDL_ReadSurfacePixel(c.r.get_surface(), x, y, &r, &g, &b, &a));
                if (b != 0) {
                    drawn.insert({x, y});
                }
            }
        }
        CHECK(drawn == pixel_set{{12, 11}, {13, 11}, {12, 12}, {13, 12}, {12, 13}, {13, 13}});
        Uint8 sr, sg, sb, sa;
        REQUIRE(SDL_ReadSurfacePixel(src, 1, 2, &sr, &sg, &sb, &sa));
        Uint8 dr, dg, db, da;
        REQUIRE(SDL_ReadSurfacePixel(c.r.get_surface(), 13, 13, &dr, &dg, &db, &da));
        CHECK(int{dr} == int{sr});
        CHECK(int{dg} == int{sg});
        CHECK(int{db} == int{sb});
    }

    TEST_CASE("a curve with its control points far off draws what shows") {
        canvas c(40, 30);
        REQUIRE(c.r.draw_bezier_quad(point_d{-1e9, 15.0}, point_d{20.0, 15.0}, point_d{1e9, 15.0}));
        CHECK(c.lit().size() == 40u);
        c.wipe();
        REQUIRE(c.r.draw_bezier_cubic(point_d{-1e9, -1e9}, point_d{0.0, 0.0}, point_d{40.0, 30.0},
                                      point_d{1e9, 1e9}));
        CHECK_FALSE(c.lit().empty());
        c.wipe();
        REQUIRE(c.r.draw_bezier_cubic(point_d{-1e9, 15.0}, point_d{0.0, 15.0}, point_d{40.0, 15.0},
                                      point_d{1e9, 15.0}));
        CHECK(c.lit().size() == 40u);
        // A parabola from far off whose vertex touches row 0 at x = 10, and flat there: the row.
        c.wipe();
        REQUIRE(c.r.draw_bspline(std::vector<point_d>{{-1e9, 1e9}, {20.0, -1e9}, {1e9, 1e9}}, 2));
        pixel_set top;
        for (int x = 0; x < 40; ++x) {
            top.insert({x, 0});
        }
        CHECK(c.lit() == top);
    }

    TEST_CASE("a B-spline follows its curve where it turns back on itself") {
        // From x = 0 out to 66 2/3 and back to 50, along row 5.
        canvas c(80, 10);
        REQUIRE(c.r.draw_bspline(std::vector<point_i>{{0, 5}, {100, 5}, {50, 5}}, 2));
        for (int x = 0; x <= 66; ++x) {
            CHECK(c.red(x, 5) == 255);
        }
        for (int x = 68; x < 80; ++x) {
            CHECK(c.red(x, 5) == 0);
        }
        for (const auto& p : c.lit()) {
            CHECK(p.second == 5);
        }
    }

    TEST_CASE("a B-spline's degree is at least 1, with that many control points and one more") {
        canvas c(10, 10);
        const std::vector<point_i> points{{0, 0}, {5, 9}, {9, 0}};
        CHECK_FALSE(c.r.draw_bspline(points, 0));
        CHECK_FALSE(c.r.draw_bspline(points, 3));
        REQUIRE(c.r.draw_bspline(points, 2));
        CHECK(c.red(0, 0) == 255); // clamped: from the first control point
        CHECK(c.red(9, 0) == 255); // to the last
    }

    TEST_CASE("a renderer drawn onto itself reads its source before drawing over it") {
        canvas c(12, 2);
        for (int x = 0; x < 12; ++x) {
            REQUIRE(SDL_WriteSurfacePixel(c.r.get_surface(), x, 0, static_cast<Uint8>(10 * x + 5), 0, 0, 255));
        }
        // One pixel right, over itself.
        REQUIRE(c.r.blend_surface(c.r, std::optional<rect_i>{rect_i{0, 0, 10, 1}}, point_i{1, 0}, blend_mode::none));
        CHECK(c.red(0, 0) == 5);
        for (int x = 1; x <= 10; ++x) {
            CAPTURE(x);
            CHECK(c.red(x, 0) == 10 * (x - 1) + 5);
        }
        CHECK(c.red(11, 0) == 115);
    }

    TEST_CASE("an invalid blend mode is refused") {
        surface_renderer r(2, 2, SDL_PIXELFORMAT_ARGB8888);
        CHECK_FALSE(r.set_draw_blend_mode(blend_mode::invalid));
        CHECK_FALSE(r.set_draw_blend_mode(static_cast<blend_mode>(0x1234)));
        CHECK(*r.get_draw_blend_mode() == blend_mode::none);
        surface_renderer source(2, 2, SDL_PIXELFORMAT_ARGB8888);
        CHECK_FALSE(r.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, blend_mode::invalid));
        CHECK_FALSE(r.blend_surface(source, std::optional<rect_i>{}, point_i{0, 0}, static_cast<blend_mode>(0x1234)));
    }
}

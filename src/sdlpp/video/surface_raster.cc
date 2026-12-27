/**
 * @file surface_raster.cc
 * @brief surface_renderer's shapes.
 */

#include "surface_raster.hh"

#include <algorithm>
#include <cmath>
#include <limits>

namespace sdlpp::detail {
    namespace raster_detail {
        namespace {
            struct wide {
                std::uint64_t hi;
                std::uint64_t lo;
            };

            [[nodiscard]] wide multiply(std::uint64_t u, std::uint64_t v) noexcept {
                constexpr std::uint64_t low = 0xFFFFFFFFu;
                const std::uint64_t ll = (u & low) * (v & low);
                const std::uint64_t lh = (u & low) * (v >> 32u);
                const std::uint64_t hl = (u >> 32u) * (v & low);
                const std::uint64_t hh = (u >> 32u) * (v >> 32u);
                const std::uint64_t mid = (ll >> 32u) + (lh & low) + (hl & low);
                return {hh + (lh >> 32u) + (hl >> 32u) + (mid >> 32u), (mid << 32u) | (ll & low)};
            }

            // @p n / @p d and the rest, for n.hi < d, a bit at a time.
            void divide(wide n, std::uint64_t d, std::uint64_t& q, std::uint64_t& rest) noexcept {
                std::uint64_t r = n.hi;
                std::uint64_t out = 0;
                for (int i = 63; i >= 0; --i) {
                    const bool carry = (r >> 63u) != 0;
                    r = (r << 1u) | ((n.lo >> static_cast <unsigned>(i)) & 1u);
                    if (carry || r >= d) {
                        r -= d;
                        out |= std::uint64_t{1} << static_cast <unsigned>(i);
                    }
                }
                q = out;
                rest = r;
            }

            [[nodiscard]] std::uint64_t magnitude(std::int64_t v) noexcept {
                return v < 0 ? std::uint64_t{0} - static_cast <std::uint64_t>(v) : static_cast <std::uint64_t>(v);
            }
        }

        quotient mul_div_floor(std::int64_t a, std::int64_t b, std::int64_t c) noexcept {
            const bool negative = (a < 0) != (b < 0) && a != 0 && b != 0;
            const std::uint64_t ua = magnitude(a);
            const std::uint64_t ub = magnitude(b);
            const auto uc = static_cast <std::uint64_t>(c);
            std::uint64_t q;
            std::uint64_t rest;
            if (ub == 0 || ua <= std::numeric_limits <std::uint64_t>::max() / ub) {
                const std::uint64_t product = ua * ub;
                q = product / uc;
                rest = product % uc;
            } else {
                divide(multiply(ua, ub), uc, q, rest);
            }
            if (!negative) {
                return {static_cast <std::int64_t>(q), static_cast <std::int64_t>(rest)};
            }
            if (rest == 0) {
                return {-static_cast <std::int64_t>(q), 0};
            }
            return {-static_cast <std::int64_t>(q) - 1, static_cast <std::int64_t>(uc - rest)};
        }
    }

    namespace {
        [[nodiscard]] double frac(double v) noexcept {
            return v - std::floor(v);
        }

        [[nodiscard]] double wrap(double v, double period) noexcept {
            double out = std::fmod(v, period);
            if (out < 0.0) {
                out += period;
            }
            return out < period ? out : 0.0;
        }
    }

    namespace {
        // A line as the point of it nearest some place, its direction, and where the segment it
        // came from starts and ends along it from that point.
        struct seen_line {
            double x;
            double y;
            double ux; // a unit vector from the start to the end
            double uy;
            double start;
            double end;
        };

        // The line through (x0, y0) and (x1, y1) seen from (cx, cy). Its point nearest them is
        // found from the end nearer them and then again from where that landed, so it is on the
        // line to a few units in the last place of that end's coordinates and as near (cx, cy) as
        // numbers that small allow. Ends so large that sums of them overflow are worked out at a
        // scale a power of two smaller. False when the two points are the same.
        [[nodiscard]] bool see_line(double cx, double cy, double x0, double y0, double x1, double y1,
                                    seen_line& out) noexcept {
            const double largest = std::max({std::abs(x0), std::abs(y0), std::abs(x1), std::abs(y1), std::abs(cx),
                                             std::abs(cy)});
            const double scale = largest > 0x1p500 ? 0x1p-520 : 1.0;
            x0 *= scale;
            y0 *= scale;
            x1 *= scale;
            y1 *= scale;
            cx *= scale;
            cy *= scale;
            const double dx = x1 - x0;
            const double dy = y1 - y0;
            const double length = std::hypot(dx, dy);
            if (!(length > 0.0)) {
                return false;
            }
            const double ux = dx / length;
            const double uy = dy / length;
            const bool from_end = std::hypot(cx - x1, cy - y1) < std::hypot(cx - x0, cy - y0);
            const double ax = from_end ? x1 : x0;
            const double ay = from_end ? y1 : y0;
            const double along = (cx - ax) * ux + (cy - ay) * uy;
            const double px = ax + along * ux;
            const double py = ay + along * uy;
            const double again = (cx - px) * ux + (cy - py) * uy;
            // How far along the line, from the point, the end it was found from lies.
            const double anchor = -along - again;
            const double start = from_end ? anchor - length : anchor;
            out = {(px + again * ux) / scale, (py + again * uy) / scale, ux, uy, start / scale,
                   (start + length) / scale};
            return true;
        }
    }

    namespace {
        // The segment cut to the square positions are held in, along the line from its point
        // nearest the origin, its ends kept where they are not cut: false when it misses.
        [[nodiscard]] bool cut_to_held(double& x0, double& y0, double& x1, double& y1, double* start_moved) noexcept {
            seen_line line{};
            if (!see_line(0.0, 0.0, x0, y0, x1, y1, line)) {
                return held(x0) && held(y0);
            }
            const auto side = static_cast <double>(pixel_limit);
            double lo = line.start;
            double hi = line.end;
            // Where the line is within the square across each axis.
            const auto within = [&](double at, double step) {
                if (step == 0.0) {
                    return at >= -side && at <= side;
                }
                const double a = (-side - at) / step;
                const double b = (side - at) / step;
                lo = std::max(lo, std::min(a, b));
                hi = std::min(hi, std::max(a, b));
                return true;
            };
            if (!within(line.x, line.ux) || !within(line.y, line.uy) || !(lo <= hi)) {
                return false;
            }
            if (hi < line.end) {
                x1 = line.x + hi * line.ux;
                y1 = line.y + hi * line.uy;
            }
            if (lo > line.start) {
                *start_moved = lo - line.start;
                x0 = line.x + lo * line.ux;
                y0 = line.y + lo * line.uy;
            }
            return true;
        }

        // A line's ends as pixels, cut back along the line first when one is past where
        // positions are held; false when nothing of it is held. @p start_moved is how far the
        // start moved.
        [[nodiscard]] bool line_ends(double x0, double y0, double x1, double y1, pixel_pos& a, pixel_pos& b,
                                     double& start_moved) noexcept {
            start_moved = 0.0;
            if (!(held(x0) && held(y0) && held(x1) && held(y1)) && !cut_to_held(x0, y0, x1, y1, &start_moved)) {
                return false;
            }
            a = {to_pixel(x0), to_pixel(y0)};
            b = {to_pixel(x1), to_pixel(y1)};
            return true;
        }
    }

    bool cut_near(const pixel_box& box, double margin, double& x0, double& y0, double& x1, double& y1,
                  double* start_moved) noexcept {
        if (start_moved != nullptr) {
            *start_moved = 0.0;
        }
        const double cx = (static_cast <double>(box.x0) + static_cast <double>(box.x1)) / 2.0;
        const double cy = (static_cast <double>(box.y0) + static_cast <double>(box.y1)) / 2.0;
        // Every place within the margin of the box is within this of its centre.
        const double reach = std::hypot(static_cast <double>(box.x1 - box.x0) / 2.0 + margin,
                                        static_cast <double>(box.y1 - box.y0) / 2.0 + margin);
        seen_line line{};
        if (!see_line(cx, cy, x0, y0, x1, y1, line)) {
            return std::hypot(x0 - cx, y0 - cy) <= reach;
        }
        if (!(std::hypot(line.x - cx, line.y - cy) <= reach)) {
            return false;
        }
        const double lo = std::max(line.start, -reach);
        const double hi = std::min(line.end, reach);
        if (!(lo <= hi)) {
            return false;
        }
        if (hi < line.end) {
            x1 = line.x + hi * line.ux;
            y1 = line.y + hi * line.uy;
        }
        if (lo > line.start) {
            if (start_moved != nullptr) {
                *start_moved = lo - line.start;
            }
            x0 = line.x + lo * line.ux;
            y0 = line.y + lo * line.uy;
        }
        return true;
    }

    // --- line_raster ---

    line_raster::line_raster(const pixel_box& box, pixel_pos start, pixel_pos end) noexcept
        : m_box(box) {
        const std::int64_t dx = end.x - start.x;
        const std::int64_t dy = end.y - start.y;
        m_x_major = (dx < 0 ? -dx : dx) >= (dy < 0 ? -dy : dy);
        const std::int64_t major_d = m_x_major ? dx : dy;
        const std::int64_t minor_d = m_x_major ? dy : dx;
        m_start_major = m_x_major ? start.x : start.y;
        const std::int64_t start_minor = m_x_major ? start.y : start.x;
        m_dir = major_d > 0 ? 1 : (major_d < 0 ? -1 : 0);
        m_steps = major_d < 0 ? -major_d : major_d;
        m_length = std::hypot(static_cast <double>(dx), static_cast <double>(dy));
        if (major_d >= 0) {
            m_lo = m_start_major;
            m_lo_minor = start_minor;
            m_major_span = major_d;
            m_minor_span = minor_d;
        } else {
            m_lo = m_start_major + major_d;
            m_lo_minor = start_minor + minor_d;
            m_major_span = -major_d;
            m_minor_span = -minor_d;
        }

        const std::int64_t box_major_lo = m_x_major ? box.x0 : box.y0;
        const std::int64_t box_major_hi = m_x_major ? box.x1 : box.y1;
        const std::int64_t box_minor_lo = m_x_major ? box.y0 : box.x0;
        const std::int64_t box_minor_hi = m_x_major ? box.y1 : box.x1;
        if (box.empty()) {
            return;
        }
        m_vlo = std::max(m_lo, box_major_lo);
        m_vhi = std::min(m_lo + m_major_span, box_major_hi);
        if (m_minor_span == 0) {
            if (m_lo_minor < box_minor_lo || m_lo_minor > box_minor_hi) {
                m_vhi = m_vlo - 1;
            }
        } else {
            // Where the line is a pixel or two beyond the box's minor edges, worked out in
            // doubles and widened by their error.
            const double per_minor = static_cast <double>(m_major_span) / static_cast <double>(m_minor_span);
            const double a = static_cast <double>(m_lo)
                             + static_cast <double>(box_minor_lo - 1 - m_lo_minor) * per_minor;
            const double b = static_cast <double>(m_lo)
                             + static_cast <double>(box_minor_hi + 1 - m_lo_minor) * per_minor;
            const double margin = 2.0 + std::ldexp(static_cast <double>(m_major_span), -50);
            m_vlo = std::max(m_vlo, floor_held(std::min(a, b) - margin));
            m_vhi = std::min(m_vhi, floor_held(std::ceil(std::max(a, b) + margin)));
        }
        if (m_vlo <= m_vhi) {
            const std::int64_t k0 = steps_to(m_vlo);
            const std::int64_t k1 = steps_to(m_vhi);
            m_first = std::min(k0, k1);
            m_last = std::max(k0, k1);
        }
    }

    std::int64_t line_raster::minor_at(std::int64_t major) const noexcept {
        if (m_major_span == 0) {
            return m_lo_minor;
        }
        const auto [q, rest] = raster_detail::mul_div_floor(major - m_lo, m_minor_span, m_major_span);
        return m_lo_minor + q + (2 * rest >= m_major_span ? 1 : 0);
    }

    pixel_pos line_raster::at(std::int64_t k) const noexcept {
        const std::int64_t major = m_start_major + m_dir * k;
        const std::int64_t minor = minor_at(major);
        return m_x_major ? pixel_pos{major, minor} : pixel_pos{minor, major};
    }

    void raster_line(pixel_sink& sink, pixel_pos a, pixel_pos b) {
        const line_raster line(sink.box(), a, b);
        line.for_each([&](std::int64_t x, std::int64_t y, std::int64_t) { sink.plot(x, y); });
    }

    void raster_line(pixel_sink& sink, double x0, double y0, double x1, double y1) {
        pixel_pos a;
        pixel_pos b;
        double moved;
        if (line_ends(x0, y0, x1, y1, a, b, moved)) {
            raster_line(sink, a, b);
        }
    }

    void raster_line_dashed(pixel_sink& sink, double x0, double y0, double x1, double y1, double dash, double gap,
                            double phase) {
        pixel_pos a;
        pixel_pos b;
        double moved;
        if (!line_ends(x0, y0, x1, y1, a, b, moved)) {
            return;
        }
        const double period = dash + gap;
        phase = wrap(phase + moved, period);
        const line_raster line(sink.box(), a, b);
        // The pattern runs from the outer edge of the first pixel, half a pixel before its
        // centre, to the outer edge of the last: length + 1.
        const double total = line.length() + 1.0;
        const double first = -phase;
        const double per_step = line.steps() > 0 ? line.length() / static_cast <double>(line.steps()) : 0.0;
        line.for_each([&](std::int64_t x, std::int64_t y, std::int64_t k) {
            const double c = static_cast <double>(k) * per_step + 0.5;
            const double j = std::floor((c - first) / period);
            double from = first + j * period;
            if (c < from) {
                from -= period;
            } else if (c >= from + period) {
                from += period;
            }
            const double to = from + dash;
            if (c >= to) {
                return;
            }
            if (std::min(to, total) - std::max(from, 0.0) < 1.0) {
                return; // a dash the ends cut under a pixel long
            }
            sink.plot(x, y);
        });
    }

    void raster_line_dotted(pixel_sink& sink, double x0, double y0, double x1, double y1, double spacing,
                            double phase) {
        pixel_pos a;
        pixel_pos b;
        double moved;
        if (!line_ends(x0, y0, x1, y1, a, b, moved)) {
            return;
        }
        const double period = spacing;
        phase = wrap(phase + moved, period);
        const double first = phase > 0.0 ? period - phase : 0.0;
        const line_raster line(sink.box(), a, b);
        if (line.steps() == 0) {
            if (first <= 0.0) {
                sink.plot(a.x, a.y); // the one dot a line of no length has
            }
            return;
        }
        const auto [k_first, k_last] = line.visible();
        if (k_first > k_last) {
            return;
        }
        const double length = line.length();
        const double per_step = length / static_cast <double>(line.steps());
        // Only the dots whose pixels can be visible, counted rather than summed: past 2^53 a
        // sum stops growing.
        const double at_lo = std::max(0.0, (static_cast <double>(k_first) - 0.5) * per_step);
        const double at_hi = std::min(length, (static_cast <double>(k_last) + 0.5) * per_step);
        const double base = first + period * std::max(0.0, std::ceil((at_lo - first) / period));
        std::int64_t last_k = -1;
        for (std::uint64_t n = 0;; ++n) {
            const double at = base + period * static_cast <double>(n);
            if (!(at <= at_hi) || !(at <= length)) {
                break;
            }
            const std::int64_t k = std::clamp <std::int64_t>(to_pixel(at / per_step), 0, line.steps());
            if (k == last_k) {
                continue;
            }
            last_k = k;
            const pixel_pos p = line.at(k);
            sink.plot(p.x, p.y);
        }
    }

    void raster_line_aa(pixel_sink& sink, double x0, double y0, double x1, double y1) {
        // Only the part within reach of the box, so its maths keeps to numbers near it.
        if (!cut_near(sink.box(), 3.0, x0, y0, x1, y1)) {
            return;
        }
        const bool steep = std::abs(y1 - y0) > std::abs(x1 - x0);
        if (steep) {
            std::swap(x0, y0);
            std::swap(x1, y1);
        }
        if (x0 > x1) {
            std::swap(x0, x1);
            std::swap(y0, y1);
        }
        const double dx = x1 - x0;
        const double dy = y1 - y0;
        const double gradient = dx == 0.0 ? 1.0 : dy / dx;
        const auto cover = [&](std::int64_t major, std::int64_t minor, double coverage) {
            if (steep) {
                sink.cover(minor, major, static_cast <float>(coverage));
            } else {
                sink.cover(major, minor, static_cast <float>(coverage));
            }
        };
        const auto end_pixels = [&](double x, double y, double gap) {
            const std::int64_t xe = to_pixel(x);
            const double ye = y + gradient * (static_cast <double>(xe) - x);
            const std::int64_t yp = floor_held(ye);
            cover(xe, yp, (1.0 - frac(ye)) * gap);
            cover(xe, yp + 1, frac(ye) * gap);
            return xe;
        };
        const std::int64_t xp0 = end_pixels(x0, y0, 1.0 - frac(x0 + 0.5));
        const std::int64_t xp1 = end_pixels(x1, y1, frac(x1 + 0.5));

        const pixel_box& box = sink.box();
        const std::int64_t box_major_lo = steep ? box.y0 : box.x0;
        const std::int64_t box_major_hi = steep ? box.y1 : box.x1;
        const std::int64_t box_minor_lo = steep ? box.x0 : box.y0;
        const std::int64_t box_minor_hi = steep ? box.x1 : box.y1;
        std::int64_t from = std::max(xp0 + 1, box_major_lo);
        std::int64_t to = std::min(xp1 - 1, box_major_hi);
        if (gradient != 0.0) {
            const double a = x0 + (static_cast <double>(box_minor_lo) - 2.0 - y0) / gradient;
            const double b = x0 + (static_cast <double>(box_minor_hi) + 2.0 - y0) / gradient;
            from = std::max(from, floor_held(std::min(a, b) - 2.0));
            to = std::min(to, floor_held(std::ceil(std::max(a, b) + 2.0)));
        } else if (y0 < static_cast <double>(box_minor_lo) - 2.0 || y0 > static_cast <double>(box_minor_hi) + 2.0) {
            return;
        }
        for (std::int64_t x = from; x <= to; ++x) {
            const double y = y0 + gradient * (static_cast <double>(x) - x0);
            const std::int64_t yp = floor_held(y);
            cover(x, yp, 1.0 - frac(y));
            cover(x, yp + 1, frac(y));
        }
    }

    // --- thick lines ---

    namespace {
        // Whether a pixel centre @p (px, py) from a segment's start lies within the distance
        // whose square is @p r2 of the segment along @p (dx, dy): a centre on the edge belongs
        // where the edge faces up or left.
        [[nodiscard]] bool segment_covers(double px, double py, double dx, double dy, double r2) noexcept {
            const double len2 = dx * dx + dy * dy;
            double s = len2 > 0.0 ? (px * dx + py * dy) / len2 : 0.0;
            s = s < 0.0 ? 0.0 : (s > 1.0 ? 1.0 : s);
            const double ex = px - s * dx;
            const double ey = py - s * dy;
            const double d2 = ex * ex + ey * ey;
            if (d2 != r2) {
                return d2 < r2;
            }
            return ey < 0.0 || (ey == 0.0 && ex < 0.0);
        }

        // The pixels within r of a segment, an edge centre belonging where the edge faces up or
        // left.
        class capsule {
            public:
                capsule(double x0, double y0, double x1, double y1, double thickness) noexcept
                    : m_ax(x0), m_ay(y0), m_dx(x1 - x0), m_dy(y1 - y0), m_len2(m_dx * m_dx + m_dy * m_dy),
                      m_len(std::sqrt(m_len2)), m_r((thickness >= 1.0 ? thickness : 1.0) / 2.0), m_r2(m_r * m_r) {
                }

                [[nodiscard]] double radius() const noexcept {
                    return m_r;
                }

                [[nodiscard]] double top() const noexcept {
                    return std::min(m_ay, m_ay + m_dy) - m_r;
                }

                [[nodiscard]] double bottom() const noexcept {
                    return std::max(m_ay, m_ay + m_dy) + m_r;
                }

                [[nodiscard]] bool covers(std::int64_t x, std::int64_t y) const noexcept {
                    return segment_covers(static_cast <double>(x) - m_ax, static_cast <double>(y) - m_ay, m_dx, m_dy,
                                          m_r2);
                }

                // The run row @p y holds, as reals: lo > hi when none.
                [[nodiscard]] std::pair <double, double> row(double y) const noexcept {
                    constexpr double inf = std::numeric_limits <double>::infinity();
                    double lo = inf;
                    double hi = -inf;
                    if (m_dy == 0.0 && y - m_ay >= m_r) {
                        return {lo, hi}; // along the bottom edge of a level line: an edge that does not belong
                    }
                    const auto disc = [&](double cx, double cy) {
                        const double h = y - cy;
                        if (h * h <= m_r2) {
                            const double w = std::sqrt(m_r2 - h * h);
                            lo = std::min(lo, cx - w);
                            hi = std::max(hi, cx + w);
                        }
                    };
                    disc(m_ax, m_ay);
                    disc(m_ax + m_dx, m_ay + m_dy);
                    if (m_len2 > 0.0) {
                        // Within r of the line, and between the ends' perpendiculars.
                        double band_lo = -inf;
                        double band_hi = inf;
                        const double h = y - m_ay;
                        bool none = false;
                        if (m_dy != 0.0) {
                            const double c0 = m_ax + (h * m_dx - m_r * m_len) / m_dy;
                            const double c1 = m_ax + (h * m_dx + m_r * m_len) / m_dy;
                            band_lo = std::min(c0, c1);
                            band_hi = std::max(c0, c1);
                        } else if (std::abs(h) > m_r) {
                            none = true;
                        }
                        if (m_dx != 0.0) {
                            const double s0 = m_ax + (0.0 - h * m_dy) / m_dx;
                            const double s1 = m_ax + (m_len2 - h * m_dy) / m_dx;
                            band_lo = std::max(band_lo, std::min(s0, s1));
                            band_hi = std::min(band_hi, std::max(s0, s1));
                        } else {
                            const double s = h * m_dy / m_len2;
                            none = none || s < 0.0 || s > 1.0;
                        }
                        if (!none && band_lo <= band_hi) {
                            lo = std::min(lo, band_lo);
                            hi = std::max(hi, band_hi);
                        }
                    }
                    return {lo, hi};
                }

            private:
                double m_ax;
                double m_ay;
                double m_dx;
                double m_dy;
                double m_len2;
                double m_len;
                double m_r;
                double m_r2;
        };
    }

    namespace {
        // Calls @p row(y, lo, hi) for each run of the pixels of @p shape in @p box.
        template <typename F>
        void thick_rows(const pixel_box& box, const capsule& shape, F&& row) {
            const std::int64_t y_from = std::max(box.y0, floor_held(std::ceil(shape.top())));
            const std::int64_t y_to = std::min(box.y1, floor_held(shape.bottom()));
            for (std::int64_t y = y_from; y <= y_to; ++y) {
                const auto [lo_r, hi_r] = shape.row(static_cast <double>(y));
                if (!(lo_r <= hi_r)) {
                    continue;
                }
                // The reals bound the run but for the rule on the edge and rounding: settle each
                // end by the rule itself, a pixel or two either way, and only within reach of the
                // box.
                std::int64_t lo = std::clamp(floor_held(std::ceil(lo_r)), box.x0 - 2, box.x1 + 2);
                std::int64_t hi = std::clamp(floor_held(hi_r), box.x0 - 2, box.x1 + 2);
                for (int i = 0; i < 2 && lo > box.x0 - 2 && shape.covers(lo - 1, y); ++i) {
                    --lo;
                }
                for (int i = 0; i < 2 && lo <= hi && !shape.covers(lo, y); ++i) {
                    ++lo;
                }
                for (int i = 0; i < 2 && hi < box.x1 + 2 && shape.covers(hi + 1, y); ++i) {
                    ++hi;
                }
                for (int i = 0; i < 2 && hi >= lo && !shape.covers(hi, y); ++i) {
                    --hi;
                }
                if (lo <= hi) {
                    row(y, lo, hi);
                }
            }
        }

        // The pieces of a thick line's pattern along a part of it: piece k starts base + k
        // periods along and is length long, none for dots; pieces first to last may meet the
        // part.
        struct pattern_pieces {
            double base;
            double period;
            double length;
            double first;
            double last;
            bool dots;
        };

        // The part of a thick line that can reach a box, cut out of it, in the pieces of its
        // pattern, each a thick line of its own: @p make_pieces is given how far the part's
        // start is from the line's, and the part's length. A piece ending at an end of the part
        // ends at it exactly. Each piece is drawn by its rows, the sink keeping a pixel two
        // pieces share to write once; when the pieces' rows would outnumber the box's pixels,
        // as for a line far wider than the box, each pixel of the solid line is tested instead
        // against the pieces nearest it.
        template <typename F>
        void raster_thick_pattern(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness,
                                  F&& make_pieces) {
            const pixel_box& box = sink.box();
            const double r = std::max(thickness, 1.0) / 2.0;
            double moved = 0.0;
            if (!cut_near(box, r + 2.0, x0, y0, x1, y1, &moved)) {
                return;
            }
            const double part = std::hypot(x1 - x0, y1 - y0);
            const double ux = part > 0.0 ? (x1 - x0) / part : 0.0;
            const double uy = part > 0.0 ? (y1 - y0) / part : 0.0;
            const pattern_pieces pieces = make_pieces(moved, part);
            if (!(pieces.first <= pieces.last)) {
                return;
            }
            const auto at = [&](double along, double& x, double& y) {
                if (along == 0.0) {
                    x = x0;
                    y = y0;
                } else if (along == part) {
                    x = x1;
                    y = y1;
                } else {
                    x = x0 + along * ux;
                    y = y0 + along * uy;
                }
            };
            // Where piece k lies, cut to the part; false when it does not meet the part. Whether
            // a dash meets it is told from where the dash starts: so far along that adding its
            // length leaves a number where it is, a dash is drawn as a dot rather than lost. A
            // line of no length is a dash where its pattern starts in one.
            const auto piece = [&](double k, double& sx, double& sy, double& ex, double& ey) {
                const double from = pieces.base + k * pieces.period;
                if (!pieces.dots && !(from + pieces.length > 0.0 && (from < part || (part == 0.0 && from <= 0.0)))) {
                    return false;
                }
                at(std::max(from, 0.0), sx, sy);
                at(std::min(from + pieces.length, part), ex, ey);
                return true;
            };
            const double count = pieces.last - pieces.first + 1.0;
            const double box_w = static_cast <double>(box.x1 - box.x0) + 1.0;
            const double box_h = static_cast <double>(box.y1 - box.y0) + 1.0;
            const double piece_rows = std::min(box_h, pieces.length * std::abs(uy) + 2.0 * r + 2.0);
            if (count * piece_rows <= box_w * box_h) {
                const auto n = static_cast <std::int64_t>(count);
                for (std::int64_t d = 0; d < n; ++d) {
                    double sx, sy, ex, ey;
                    if (piece(pieces.first + static_cast <double>(d), sx, sy, ex, ey)) {
                        thick_rows(box, capsule(sx, sy, ex, ey, thickness),
                                   [&](std::int64_t y, std::int64_t lo, std::int64_t hi) { sink.span(y, lo, hi); });
                    }
                }
                return;
            }
            const double r2 = r * r;
            const auto lit = [&](std::int64_t x, std::int64_t y) {
                const double px = static_cast <double>(x);
                const double py = static_cast <double>(y);
                // The pieces nearest the pixel along the line; one of them is nearest it of all,
                // and covers it if any does. Counted apart from j, which past 2^53 a step of one
                // leaves where it is.
                const double q = std::clamp((px - x0) * ux + (py - y0) * uy, 0.0, part);
                const double j = std::floor((q - pieces.base) / pieces.period);
                for (int d = -1; d <= 1; ++d) {
                    double sx, sy, ex, ey;
                    const double k = std::clamp(j + d, pieces.first, pieces.last);
                    if (piece(k, sx, sy, ex, ey) && segment_covers(px - sx, py - sy, ex - sx, ey - sy, r2)) {
                        return true;
                    }
                }
                return false;
            };
            thick_rows(box, capsule(x0, y0, x1, y1, thickness), [&](std::int64_t y, std::int64_t lo, std::int64_t hi) {
                std::int64_t run = lo;
                for (std::int64_t x = lo; x <= hi; ++x) {
                    if (!lit(x, y)) {
                        if (run < x) {
                            sink.span(y, run, x - 1);
                        }
                        run = x + 1;
                    }
                }
                if (run <= hi) {
                    sink.span(y, run, hi);
                }
            });
        }
    }

    void raster_thick_line(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness) {
        // Only the part whose pixels can reach the box: its ends a radius and more beyond the
        // box add nothing, and the maths keeps to numbers near the box.
        const double reach = std::max(thickness, 1.0) / 2.0 + 2.0;
        if (!cut_near(sink.box(), reach, x0, y0, x1, y1)) {
            return;
        }
        const capsule shape(x0, y0, x1, y1, thickness);
        thick_rows(sink.box(), shape, [&](std::int64_t y, std::int64_t lo, std::int64_t hi) { sink.span(y, lo, hi); });
    }

    void raster_thick_line_dashed(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness,
                                  double dash, double gap, double phase) {
        const double period = dash + gap;
        raster_thick_pattern(sink, x0, y0, x1, y1, thickness, [&](double moved, double part) {
            // Along the part, the period its start falls in starts here.
            const double base = -wrap(moved + phase, period);
            return pattern_pieces{base, period, dash, 0.0, std::floor((part - base) / period), false};
        });
    }

    void raster_thick_line_dotted(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness,
                                  double spacing, double phase) {
        const double period = spacing;
        const double first = phase > 0.0 ? period - phase : 0.0;
        raster_thick_pattern(sink, x0, y0, x1, y1, thickness, [&](double moved, double part) {
            // Along the part, the first dot at or after its start; dots come from the line's
            // first one on, and the part starts no earlier than the line.
            const double behind = wrap(moved - first, period);
            const double base = moved < first ? first - moved : (behind > 0.0 ? period - behind : 0.0);
            const double last = base <= part ? std::floor((part - base) / period) : -1.0;
            return pattern_pieces{base, period, 0.0, 0.0, last, true};
        });
    }

    // --- polygons ---

    namespace {
        // ceil of the x where the edge from @p p to @p q crosses row @p y, exactly; the row
        // lies from p.y (included) to q.y or the other way.
        [[nodiscard]] std::int64_t crossing(pixel_pos p, pixel_pos q, std::int64_t y) noexcept {
            const pixel_pos& top = p.y < q.y ? p : q;
            const pixel_pos& bottom = p.y < q.y ? q : p;
            // x = top.x + (y - top.y) * dx / dy; ceil(x) = top.x - floor((y - top.y) * -dx / dy)
            const auto [q_part, rest] = raster_detail::mul_div_floor(y - top.y, -(bottom.x - top.x), bottom.y - top.y);
            static_cast <void>(rest);
            return top.x - q_part;
        }

        // The same for an edge with an end past where positions are held, from its reals: from
        // the point of its line nearest the box's centre, so the edge is straight near the box
        // however far off its ends are.
        [[nodiscard]] std::int64_t crossing(const pixel_box& box, double px, double py, double qx, double qy,
                                            std::int64_t y) noexcept {
            seen_line line{};
            const double cx = (static_cast <double>(box.x0) + static_cast <double>(box.x1)) / 2.0;
            const double cy = (static_cast <double>(box.y0) + static_cast <double>(box.y1)) / 2.0;
            if (!see_line(cx, cy, px, py, qx, qy, line) || line.uy == 0.0) {
                return floor_held(std::ceil(px)); // a level edge that rounds onto two rows
            }
            return floor_held(std::ceil(line.x + (static_cast <double>(y) - line.y) * (line.ux / line.uy)));
        }
    }

    void raster_polygon_fill(pixel_sink& sink, std::span <const double> xy, std::vector <pixel_pos>& vertices,
                             std::vector <std::int64_t>& crossings) {
        const std::size_t n = xy.size() / 2;
        if (n == 0) {
            return;
        }
        const auto x_of = [&](std::size_t i) { return xy[2 * i]; };
        const auto y_of = [&](std::size_t i) { return xy[2 * i + 1]; };
        const auto is_held = [&](std::size_t i) { return held(x_of(i)) && held(y_of(i)); };
        vertices.clear();
        for (std::size_t i = 0; i < n; ++i) {
            vertices.push_back({to_pixel(x_of(i)), to_pixel(y_of(i))});
        }
        const pixel_box& box = sink.box();
        std::int64_t y_min = vertices[0].y;
        std::int64_t y_max = vertices[0].y;
        for (const pixel_pos& v : vertices) {
            y_min = std::min(y_min, v.y);
            y_max = std::max(y_max, v.y);
        }
        const std::int64_t y_from = std::max(y_min, box.y0);
        const std::int64_t y_to = std::min(y_max, box.y1);
        // A row's crossings matter between the box's edges; past them only their count does.
        const std::int64_t x_lo = box.x0 - 1;
        const std::int64_t x_hi = box.x1 + 2;
        for (std::int64_t y = y_from; y <= y_to; ++y) {
            crossings.clear();
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t j = (i + 1) % n;
                const pixel_pos& p = vertices[i];
                const pixel_pos& q = vertices[j];
                if ((p.y <= y && q.y > y) || (q.y <= y && p.y > y)) {
                    const std::int64_t c = is_held(i) && is_held(j)
                                               ? crossing(p, q, y)
                                               : crossing(box, is_held(i) ? static_cast <double>(p.x) : x_of(i),
                                                          is_held(i) ? static_cast <double>(p.y) : y_of(i),
                                                          is_held(j) ? static_cast <double>(q.x) : x_of(j),
                                                          is_held(j) ? static_cast <double>(q.y) : y_of(j), y);
                    crossings.push_back(std::clamp(c, x_lo, x_hi));
                }
            }
            std::sort(crossings.begin(), crossings.end());
            // The centres from each crossing up to the next one, that one left out.
            for (std::size_t i = 0; i + 1 < crossings.size(); i += 2) {
                if (crossings[i] <= crossings[i + 1] - 1) {
                    sink.span(y, crossings[i], crossings[i + 1] - 1);
                }
            }
        }
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t j = (i + 1) % n;
            raster_line(sink, x_of(i), y_of(i), x_of(j), y_of(j));
        }
    }

    void raster_polygon_area(pixel_sink& sink, std::span <const double> xy, std::vector <std::int64_t>& crossings) {
        const std::size_t n = xy.size() / 2;
        if (n == 0) {
            return;
        }
        const auto x_of = [&](std::size_t i) { return xy[2 * i]; };
        const auto y_of = [&](std::size_t i) { return xy[2 * i + 1]; };
        double y_min = y_of(0);
        double y_max = y_of(0);
        for (std::size_t i = 1; i < n; ++i) {
            y_min = std::min(y_min, y_of(i));
            y_max = std::max(y_max, y_of(i));
        }
        const pixel_box& box = sink.box();
        // The rows whose centres lie from the top (included) to the bottom (left out).
        const std::int64_t y_from = std::max(box.y0, floor_held(std::ceil(y_min)));
        const std::int64_t y_to = std::min(box.y1, floor_held(std::ceil(y_max)) - 1);
        // A row's crossings matter between the box's edges; past them only their count does.
        const std::int64_t x_lo = box.x0 - 1;
        const std::int64_t x_hi = box.x1 + 2;
        for (std::int64_t y = y_from; y <= y_to; ++y) {
            const auto row = static_cast <double>(y);
            crossings.clear();
            for (std::size_t i = 0; i < n; ++i) {
                const std::size_t j = (i + 1) % n;
                const double px = x_of(i);
                const double py = y_of(i);
                const double qx = x_of(j);
                const double qy = y_of(j);
                // An edge holds the rows from its top end on, its bottom end left out, so a
                // vertex on a row counts once and a level edge never.
                if (!((py <= row && qy > row) || (qy <= row && py > row))) {
                    continue;
                }
                // ceil of where the edge crosses the row, so a centre on an edge the row comes
                // in by is inside and one on an edge it leaves by is not. From the top end when
                // the ends are held, so an edge shared by two polygons, or walked both ways in
                // one, crosses at the same place whichever way it runs; the product first, so a
                // crossing on a whole number is found exactly for corners on halves or quarters
                // of a pixel within reach. From the point of the line nearest the box otherwise.
                const bool down = py < qy;
                const double tx = down ? px : qx;
                const double ty = down ? py : qy;
                const double bx = down ? qx : px;
                const double by = down ? qy : py;
                const std::int64_t c = held(px) && held(py) && held(qx) && held(qy)
                                           ? floor_held(std::ceil(tx + (row - ty) * (bx - tx) / (by - ty)))
                                           : crossing(box, tx, ty, bx, by, y);
                crossings.push_back(std::clamp(c, x_lo, x_hi));
            }
            std::sort(crossings.begin(), crossings.end());
            // The centres from each crossing up to the next one, that one left out.
            for (std::size_t i = 0; i + 1 < crossings.size(); i += 2) {
                if (crossings[i] <= crossings[i + 1] - 1) {
                    sink.span(y, crossings[i], crossings[i + 1] - 1);
                }
            }
        }
    }

    // --- curves ---

    void polyline::line_to(double x, double y) {
        if (!m_started) {
            move_to(x, y);
            return;
        }
        if (held(m_x) && held(m_y) && held(x) && held(y)) {
            const pixel_pos a{to_pixel(m_x), to_pixel(m_y)};
            const pixel_pos b{to_pixel(x), to_pixel(y)};
            if (a != b) {
                raster_line(m_sink, a, b);
            }
        } else {
            raster_line(m_sink, m_x, m_y, x, y);
        }
        m_x = x;
        m_y = y;
    }

    void polyline::move_to(double x, double y) {
        m_x = x;
        m_y = y;
        m_sink.plot(to_pixel(x), to_pixel(y));
        m_started = true;
    }

    namespace {
        constexpr double flatness = 0.25;
        constexpr int max_depth = 40;

        // Whether the points' bounding box comes within a pixel of the box.
        [[nodiscard]] bool near_box(const pixel_box& box, const double* xy, std::size_t count) noexcept {
            double x0 = xy[0];
            double x1 = xy[0];
            double y0 = xy[1];
            double y1 = xy[1];
            for (std::size_t i = 1; i < count; ++i) {
                x0 = std::min(x0, xy[2 * i]);
                x1 = std::max(x1, xy[2 * i]);
                y0 = std::min(y0, xy[2 * i + 1]);
                y1 = std::max(y1, xy[2 * i + 1]);
            }
            return x1 >= static_cast <double>(box.x0) - 1.0 && x0 <= static_cast <double>(box.x1) + 1.0
                   && y1 >= static_cast <double>(box.y0) - 1.0 && y0 <= static_cast <double>(box.y1) + 1.0;
        }

        void flatten_cubic_at(polyline& out, const pixel_box& box, const std::array <double, 8>& c, int depth) {
            if (!near_box(box, c.data(), 4)) {
                out.move_to(c[6], c[7]);
                return;
            }
            // The curve keeps within 3/4 of its control polygon's largest second difference of
            // the line that follows it.
            const double ax = c[0] - 2.0 * c[2] + c[4];
            const double ay = c[1] - 2.0 * c[3] + c[5];
            const double bx = c[2] - 2.0 * c[4] + c[6];
            const double by = c[3] - 2.0 * c[5] + c[7];
            const double bend = 0.75 * std::sqrt(std::max(ax * ax + ay * ay, bx * bx + by * by));
            if (bend <= flatness || depth >= max_depth) {
                out.line_to(c[6], c[7]);
                return;
            }
            // De Casteljau at a half.
            std::array <double, 8> left{};
            std::array <double, 8> right{};
            for (std::size_t k = 0; k < 2; ++k) {
                const double p0 = c[0 + k];
                const double p1 = c[2 + k];
                const double p2 = c[4 + k];
                const double p3 = c[6 + k];
                const double p01 = (p0 + p1) / 2.0;
                const double p12 = (p1 + p2) / 2.0;
                const double p23 = (p2 + p3) / 2.0;
                const double p012 = (p01 + p12) / 2.0;
                const double p123 = (p12 + p23) / 2.0;
                const double mid = (p012 + p123) / 2.0;
                left[0 + k] = p0;
                left[2 + k] = p01;
                left[4 + k] = p012;
                left[6 + k] = mid;
                right[0 + k] = mid;
                right[2 + k] = p123;
                right[4 + k] = p23;
                right[6 + k] = p3;
            }
            flatten_cubic_at(out, box, left, depth + 1);
            flatten_cubic_at(out, box, right, depth + 1);
        }
    }

    void flatten_cubic(polyline& out, const pixel_box& box, const std::array <double, 8>& c) {
        flatten_cubic_at(out, box, c, 0);
    }

    void flatten_quad(polyline& out, const pixel_box& box, const std::array <double, 6>& c) {
        // The same curve as a cubic.
        flatten_cubic(out, box, {c[0], c[1], c[0] + 2.0 / 3.0 * (c[2] - c[0]), c[1] + 2.0 / 3.0 * (c[3] - c[1]),
                                 c[4] + 2.0 / 3.0 * (c[2] - c[4]), c[5] + 2.0 / 3.0 * (c[3] - c[5]), c[4], c[5]});
    }

    namespace {
        // A Bézier curve of any degree as lines, split in halves until each half keeps within
        // a quarter pixel of its chord; the halves whose control points lie off the box are
        // skipped. Depth d's control points live in slot d of the work room.
        class bezier_flattener {
            public:
                bezier_flattener(polyline& out, const pixel_box& box, std::size_t degree, double* slots,
                                 double* scratch) noexcept
                    : m_out(out), m_box(box), m_n(degree), m_slots(slots), m_scratch(scratch) {
                }

                // The slots hold (max_depth + 2) curves, the scratch one.
                [[nodiscard]] static std::size_t room(std::size_t degree) noexcept {
                    return (static_cast <std::size_t>(max_depth) + 3) * 2 * (degree + 1);
                }

                [[nodiscard]] double* slot(int depth) const noexcept {
                    return m_slots + static_cast <std::size_t>(depth) * 2 * (m_n + 1);
                }

                void flatten(int depth) {
                    const double* p = slot(depth);
                    const std::size_t n = m_n;
                    if (!near_box(m_box, p, n + 1)) {
                        m_out.move_to(p[2 * n], p[2 * n + 1]);
                        return;
                    }
                    // A curve of degree n keeps within n (n - 1) / 8 of its largest second
                    // difference of its chord.
                    double most = 0.0;
                    for (std::size_t i = 0; i + 2 <= n; ++i) {
                        const double ax = p[2 * i] - 2.0 * p[2 * i + 2] + p[2 * i + 4];
                        const double ay = p[2 * i + 1] - 2.0 * p[2 * i + 3] + p[2 * i + 5];
                        most = std::max(most, ax * ax + ay * ay);
                    }
                    const double bend = static_cast <double>(n * (n - 1)) / 8.0 * std::sqrt(most);
                    if (bend <= flatness || depth >= max_depth) {
                        m_out.line_to(p[2 * n], p[2 * n + 1]);
                        return;
                    }
                    split(depth, true);
                    flatten(depth + 1);
                    split(depth, false);
                    flatten(depth + 1);
                }

            private:
                // De Casteljau at a half, the left or the right half into the next slot.
                void split(int depth, bool left) noexcept {
                    const double* p = slot(depth);
                    double* half = slot(depth + 1);
                    const std::size_t n = m_n;
                    std::copy(p, p + 2 * (n + 1), m_scratch);
                    const auto keep = [&](std::size_t to, std::size_t from) {
                        half[2 * to] = m_scratch[2 * from];
                        half[2 * to + 1] = m_scratch[2 * from + 1];
                    };
                    if (left) {
                        keep(0, 0);
                    } else {
                        keep(n, n);
                    }
                    for (std::size_t r = 1; r <= n; ++r) {
                        for (std::size_t i = 0; i + r <= n; ++i) {
                            m_scratch[2 * i] = (m_scratch[2 * i] + m_scratch[2 * i + 2]) / 2.0;
                            m_scratch[2 * i + 1] = (m_scratch[2 * i + 1] + m_scratch[2 * i + 3]) / 2.0;
                        }
                        if (left) {
                            keep(r, 0);
                        } else {
                            keep(n - r, n - r);
                        }
                    }
                }

                polyline& m_out;
                const pixel_box& m_box;
                std::size_t m_n;
                double* m_slots;
                double* m_scratch;
        };

        // Knot i of the clamped uniform knot vector of @p count control points.
        [[nodiscard]] double knot(int i, int count, int degree) noexcept {
            if (i <= degree) {
                return 0.0;
            }
            if (i >= count) {
                return 1.0;
            }
            return static_cast <double>(i - degree) / static_cast <double>(count - degree);
        }
    }

    void flatten_bspline(polyline& out, const pixel_box& box, std::span <const double> points, int degree,
                         std::vector <double>& work) {
        const int count = static_cast <int>(points.size() / 2);
        const auto n = static_cast <std::size_t>(degree);
        const std::size_t stride = 2 * (n + 1);
        work.resize(bezier_flattener::room(n) + stride);
        double* deboor = work.data() + bezier_flattener::room(n);
        double* scratch = deboor - stride;
        bezier_flattener bezier(out, box, n, work.data(), scratch);
        double* control = bezier.slot(0);
        for (int s = degree; s < count; ++s) {
            const double t0 = knot(s, count, degree);
            const double t1 = knot(s + 1, count, degree);
            if (!(t1 > t0)) {
                continue;
            }
            const double* span_points = points.data() + 2 * static_cast <std::size_t>(s - degree);
            // The span as a Bézier curve: control point k is the blossom of the span's
            // polynomial at t0 taken degree - k times and t1 taken k times, by de Boor with a
            // parameter of its own at each level.
            for (std::size_t k = 0; k <= n; ++k) {
                std::copy(span_points, span_points + stride, deboor);
                for (int r = 1; r <= degree; ++r) {
                    const double t = static_cast <std::size_t>(r) <= n - k ? t0 : t1;
                    for (int j = degree; j >= r; --j) {
                        const double k0 = knot(j + s - degree, count, degree);
                        const double k1 = knot(j + 1 + s - r, count, degree);
                        const double alpha = k1 > k0 ? (t - k0) / (k1 - k0) : 0.0;
                        const auto a = 2 * static_cast <std::size_t>(j);
                        const auto b = 2 * static_cast <std::size_t>(j - 1);
                        deboor[a] = (1.0 - alpha) * deboor[b] + alpha * deboor[a];
                        deboor[a + 1] = (1.0 - alpha) * deboor[b + 1] + alpha * deboor[a + 1];
                    }
                }
                control[2 * k] = deboor[2 * n];
                control[2 * k + 1] = deboor[2 * n + 1];
            }
            bezier.flatten(0);
        }
    }

    void flatten_catmull_rom(polyline& out, const pixel_box& box, std::span <const double> points, double tension) {
        const std::size_t n = points.size() / 2;
        const auto x = [&](std::size_t i) { return points[2 * i]; };
        const auto y = [&](std::size_t i) { return points[2 * i + 1]; };
        for (std::size_t i = 0; i + 1 < n; ++i) {
            const std::size_t i0 = i > 0 ? i - 1 : 0;
            const std::size_t i3 = i + 2 < n ? i + 2 : n - 1;
            // The cubic from point i to i + 1 with tangents tension * (p[i+1] - p[i-1]) and
            // tension * (p[i+2] - p[i]), in Bezier form.
            const double k = tension / 3.0;
            flatten_cubic(out, box, {x(i), y(i), x(i) + k * (x(i + 1) - x(i0)), y(i) + k * (y(i + 1) - y(i0)),
                                     x(i + 1) - k * (x(i3) - x(i)), y(i + 1) - k * (y(i3) - y(i)), x(i + 1), y(i + 1)});
        }
    }
}

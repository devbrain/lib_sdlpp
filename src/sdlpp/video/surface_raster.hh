/**
 * @file surface_raster.hh
 * @brief surface_renderer's shapes: which pixels each one covers.
 *
 * Internal. A pixel's centre sits at its whole coordinates, so a point at (3.4, 4.6) is the
 * pixel (3, 5). Each shape is worked out only where it meets the sink's box, so a shape
 * reaching far off the surface costs no more than its visible part. Pixel positions are held
 * within ±2^61; a line or polygon reaching further is cut back along its own edges, so it
 * keeps its slope, and then lies where it would for ends a few units in their last place
 * away, as doubles that large allow.
 */
#pragma once

#include "surface_pixels.hh"

#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace sdlpp::detail {
    /// A pixel position.
    struct pixel_pos {
        std::int64_t x = 0;
        std::int64_t y = 0;

        bool operator==(const pixel_pos&) const = default;
    };

    /// The furthest a position is held from 0: 2^61, so two positions are always a difference
    /// apart that fits.
    inline constexpr std::int64_t pixel_limit = std::int64_t{1} << 61;

    /// Whether @p v lies within ±pixel_limit, where to_pixel() keeps its place.
    [[nodiscard]] inline bool held(double v) noexcept {
        constexpr auto limit = static_cast <double>(pixel_limit);
        return v >= -limit && v <= limit;
    }

    /// The largest whole number not above @p v, held within ±pixel_limit. Below 2^53 a double
    /// converts to a whole number exactly, and above it every double is one.
    [[nodiscard]] inline std::int64_t floor_held(double v) noexcept {
        constexpr auto limit = static_cast <double>(pixel_limit);
        if (!(v > -limit)) {
            return -pixel_limit;
        }
        if (!(v < limit)) {
            return pixel_limit;
        }
        auto down = static_cast <std::int64_t>(v); // toward zero
        if (static_cast <double>(down) > v) {
            --down;
        }
        return down;
    }

    /// @p v rounded to the nearest whole number, a half rounding up, held within ±pixel_limit.
    /// @pre @p v is finite.
    [[nodiscard]] inline std::int64_t to_pixel(double v) noexcept {
        const std::int64_t down = floor_held(v);
        return down < pixel_limit && v - static_cast <double>(down) >= 0.5 ? down + 1 : down;
    }

    /// @p v rounded as to_pixel() rounds it, but not held: for working out where a shape ends
    /// before its ends are held.
    [[nodiscard]] inline double rounded(double v) noexcept {
        const double down = std::floor(v);
        return v - down >= 0.5 ? down + 1.0 : down;
    }

    /// Whether every one of @p values is finite.
    [[nodiscard]] inline bool all_finite(std::initializer_list <double> values) noexcept {
        for (const double v : values) {
            if (!std::isfinite(v)) {
                return false;
            }
        }
        return true;
    }

    /// Cuts the segment from (@p x0, @p y0) to (@p x1, @p y1) down to the part of it that can
    /// come within @p margin of @p box: false when none can. An end within reach stays where it
    /// is; a cut end is worked out from the point of the line nearest the box, so the part keeps
    /// its place near the box however far off the ends are. @p start_moved, when given, is how
    /// far along the line the start moved.
    [[nodiscard]] bool cut_near(const pixel_box& box, double margin, double& x0, double& y0, double& x1, double& y1,
                                double* start_moved = nullptr) noexcept;

    /**
     * @brief The pixels of a one-pixel line between two pixels, both included.
     *
     * Along the axis the line runs further on, each step holds the pixel nearest the line
     * between the two centres; a tie goes down or right, whichever end the line starts at.
     * Exact for any two held positions.
     */
    class line_raster {
        public:
            line_raster(const pixel_box& box, pixel_pos start, pixel_pos end) noexcept;

            /// The steps from the start, along the longer axis: 0 to steps(), both included.
            [[nodiscard]] std::int64_t steps() const noexcept {
                return m_steps;
            }

            /// The distance between the two centres.
            [[nodiscard]] double length() const noexcept {
                return m_length;
            }

            /// The first and the last step whose pixel may lie in the box; first > last for none.
            [[nodiscard]] std::pair <std::int64_t, std::int64_t> visible() const noexcept {
                return {m_first, m_last};
            }

            /// The pixel @p k steps from the start.
            [[nodiscard]] pixel_pos at(std::int64_t k) const noexcept;

            /// Calls @p f(x, y, k) for each pixel in the box, @p k its steps from the start.
            template <typename F>
            void for_each(F&& f) const;

        private:
            [[nodiscard]] std::int64_t minor_at(std::int64_t major) const noexcept;

            [[nodiscard]] std::int64_t steps_to(std::int64_t major) const noexcept {
                return m_dir >= 0 ? major - m_start_major : m_start_major - major;
            }

            [[nodiscard]] bool in_minor_box(std::int64_t minor) const noexcept {
                return m_x_major ? (minor >= m_box.y0 && minor <= m_box.y1) : (minor >= m_box.x0 && minor <= m_box.x1);
            }

            pixel_box m_box;
            bool m_x_major = true;
            std::int64_t m_start_major = 0;
            std::int64_t m_dir = 0;         // +1 or -1 along the major axis from the start, 0 for a point
            std::int64_t m_steps = 0;
            double m_length = 0.0;
            // The line from its lower major end: minor = lo_minor + (major - lo) * minor_span / major_span,
            // rounded.
            std::int64_t m_lo = 0;          // that end's major coordinate
            std::int64_t m_lo_minor = 0;    // and its minor one
            std::int64_t m_major_span = 0;  // >= 0
            std::int64_t m_minor_span = 0;  // signed; |minor| <= major
            // The visible part, as major coordinates and as steps from the start.
            std::int64_t m_vlo = 0;
            std::int64_t m_vhi = -1;
            std::int64_t m_first = 0;
            std::int64_t m_last = -1;
    };

    /// A one-pixel line from @p a to @p b.
    void raster_line(pixel_sink& sink, pixel_pos a, pixel_pos b);

    /// A one-pixel line from (@p x0, @p y0) to (@p x1, @p y1), each end rounded to its pixel.
    void raster_line(pixel_sink& sink, double x0, double y0, double x1, double y1);

    /// A one-pixel line in dashes, laid from the outer edge of its first pixel to the outer
    /// edge of its last, starting @p phase into the pattern: a pixel is lit when its centre
    /// falls in a dash, and a dash the line's ends cut under a pixel long lights none.
    /// @pre makes_dashes(@p dash, @p gap) and 0 <= @p phase < @p dash + @p gap
    void raster_line_dashed(pixel_sink& sink, double x0, double y0, double x1, double y1, double dash, double gap,
                            double phase);

    /// A one-pixel line in dots, the first @p spacing less @p phase from its start: each dot the
    /// line's pixel nearest it.
    /// @pre makes_dots(@p spacing) and 0 <= @p phase < @p spacing
    void raster_line_dotted(pixel_sink& sink, double x0, double y0, double x1, double y1, double spacing,
                            double phase);

    /// An antialiased line from (@p x0, @p y0) to (@p x1, @p y1), Wu's way: each column (or
    /// row) covers the two pixels nearest the line by how near each is.
    void raster_line_aa(pixel_sink& sink, double x0, double y0, double x1, double y1);

    /// A line @p thickness wide with round ends: the pixels whose centres lie within
    /// @p thickness / 2 of the segment, an edge centre belonging where the edge faces up or
    /// left, so a line of whole thickness t covers t pixels across it.
    /// @pre @p thickness > 0 and finite
    void raster_thick_line(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness);

    /// A thick line in dashes, starting @p phase into the pattern: each dash, cut to the line,
    /// a thick line of its own; a line of no length is one where its pattern starts in a dash.
    /// @pre @p thickness > 0 and finite, makes_dashes(@p dash, @p gap), 0 <= @p phase < @p dash + @p gap
    void raster_thick_line_dashed(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness,
                                  double dash, double gap, double phase);

    /// A thick line in dots, the first @p spacing less @p phase from its start: each dot a thick
    /// line of no length at its place.
    /// @pre @p thickness > 0 and finite, makes_dots(@p spacing), 0 <= @p phase < @p spacing
    void raster_thick_line_dotted(pixel_sink& sink, double x0, double y0, double x1, double y1, double thickness,
                                  double spacing, double phase);

    /// The inside of the polygon through @p xy (x, y pairs), each vertex rounded to its pixel,
    /// by the even-odd rule on the pixels' centres, and its outline: the fill covers the pixels
    /// draw_polygon lights. @p vertices and @p crossings are room to work in.
    void raster_polygon_fill(pixel_sink& sink, std::span <const double> xy, std::vector <pixel_pos>& vertices,
                             std::vector <std::int64_t>& crossings);

    /// The area the polygon through @p xy (x, y pairs) encloses, its vertices where they are:
    /// the pixels whose centres lie inside it by the even-odd rule, a centre on an edge inside
    /// where the polygon lies to the right of the edge, or below it on a level edge, so polygons
    /// that share an edge share no pixel; no outline. Each pixel once. @p crossings is room to
    /// work in.
    void raster_polygon_area(pixel_sink& sink, std::span <const double> xy, std::vector <std::int64_t>& crossings);

    /// Lines joining points, each point rounded to its pixel; a point the shape skips starts a
    /// new run of lines.
    class polyline {
        public:
            explicit polyline(pixel_sink& sink) noexcept
                : m_sink(sink) {
            }

            /// Line on to (@p x, @p y).
            void line_to(double x, double y);

            /// Start again at (@p x, @p y), with no line to it.
            void move_to(double x, double y);

        private:
            pixel_sink& m_sink;
            double m_x = 0.0;
            double m_y = 0.0;
            bool m_started = false;
    };

    /// A cubic Bézier curve as lines, within a quarter pixel of the curve; the parts whose
    /// control points lie off the box are skipped.
    void flatten_cubic(polyline& out, const pixel_box& box, const std::array <double, 8>& c);

    /// A quadratic Bézier curve as lines.
    void flatten_quad(polyline& out, const pixel_box& box, const std::array <double, 6>& c);

    /// A clamped uniform B-spline of @p degree through @p points (x, y pairs) as lines, within a
    /// quarter pixel of the curve; the parts whose control points lie off the box are skipped.
    /// @p work is room to work in.
    /// @pre @p degree >= 1 and points hold at least @p degree + 1 control points
    void flatten_bspline(polyline& out, const pixel_box& box, std::span <const double> points, int degree,
                         std::vector <double>& work);

    /// A Catmull-Rom spline through @p points (x, y pairs) as lines: each segment the cubic
    /// with tangents @p tension times the chord around it, the end points doubled.
    void flatten_catmull_rom(polyline& out, const pixel_box& box, std::span <const double> points, double tension);

    namespace raster_detail {
        /// floor(@p a * @p b / @p c) and what is left over, 0 <= rest < @p c, for |a|, |b|, c
        /// below 2^63 with a quotient that fits; worked out exactly, past 64 bits too.
        struct quotient {
            std::int64_t q;
            std::int64_t rest;
        };

        [[nodiscard]] quotient mul_div_floor(std::int64_t a, std::int64_t b, std::int64_t c) noexcept;
    }

    template <typename F>
    void line_raster::for_each(F&& f) const {
        if (m_vlo > m_vhi) {
            return;
        }
        const auto emit = [&](std::int64_t major, std::int64_t minor) {
            if (!in_minor_box(minor)) {
                return;
            }
            if (m_x_major) {
                f(major, minor, steps_to(major));
            } else {
                f(minor, major, steps_to(major));
            }
        };
        if (m_major_span == 0) {
            emit(m_lo, m_lo_minor);
            return;
        }
        // minor = lo_minor + q, plus one where the rest is half the span or more; the rest grows
        // by minor_span a step, |minor_span| <= major_span.
        auto [q, rest] = raster_detail::mul_div_floor(m_vlo - m_lo, m_minor_span, m_major_span);
        for (std::int64_t m = m_vlo; m <= m_vhi; ++m) {
            emit(m, m_lo_minor + q + (2 * rest >= m_major_span ? 1 : 0));
            rest += m_minor_span;
            if (rest >= m_major_span) {
                rest -= m_major_span;
                ++q;
            } else if (rest < 0) {
                rest += m_major_span;
                --q;
            }
        }
    }
}

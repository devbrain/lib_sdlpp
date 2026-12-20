#pragma once

/**
 * @file line_pattern.hh
 * @brief The stepping of dashed and dotted lines, shared by renderer and surface_renderer.
 *
 * A pattern is drawn a dash or a dot at a time. One whose period is under a pixel would cover
 * every pixel anyway, and one with a length that is not finite has no period, so neither makes
 * a pattern: the line is drawn solid. The steps are counted, not summed, so a pattern always
 * ends, however long the line.
 */

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <type_traits>

namespace sdlpp::detail {
    /**
     * @brief Whether dashes of @p dash pixels every @p dash + @p gap pixels make a pattern:
     *        both lengths finite and the period at least one pixel.
     */
    [[nodiscard]] inline bool makes_dashes(float dash, float gap) noexcept {
        return std::isfinite(dash) && std::isfinite(gap)
               && static_cast<double>(dash) + static_cast<double>(gap) >= 1.0;
    }

    /**
     * @brief Whether dots every @p spacing pixels make a pattern: @p spacing finite and at
     *        least one pixel.
     */
    [[nodiscard]] inline bool makes_dots(float spacing) noexcept {
        return std::isfinite(spacing) && spacing >= 1.0f;
    }

    /**
     * @brief Where in its pattern a line starts: @p offset wrapped into [0, @p period). An
     *        offset that is not finite counts as 0.
     * @pre @p period is finite and at least one pixel.
     */
    [[nodiscard]] inline double pattern_phase(float offset, double period) noexcept {
        if (!std::isfinite(offset)) {
            return 0.0;
        }
        double phase = std::fmod(static_cast<double>(offset), period);
        if (phase < 0.0) {
            phase += period;
        }
        return phase < period ? phase : 0.0;   // -tiny + period rounds to period
    }

    /**
     * @brief Calls @p fn(from, to) for each dash along a line @p length pixels long, distances
     *        from its start, until @p fn returns a failure. The line starts @p offset pixels
     *        into the pattern, so its first dash may be cut short, or the line start in a gap.
     * @pre makes_dashes(@p dash, @p gap)
     * @return The last result of @p fn; success when there was no dash.
     */
    template<typename F>
    auto for_each_dash(float length, float dash, float gap, float offset, F&& fn)
        -> std::invoke_result_t<F&, float, float> {
        std::invoke_result_t<F&, float, float> res{};
        const double total = static_cast<double>(length);
        const double period = static_cast<double>(dash) + static_cast<double>(gap);
        // Where the dash the line starts in, or the one before the gap it starts in, begins.
        const double first = -pattern_phase(offset, period);
        for (std::uint64_t k = 0;; ++k) {
            const double from = first + period * static_cast<double>(k);
            if (!(from < total)) {
                break;
            }
            const double start = std::max(from, 0.0);
            const double to = std::min(from + static_cast<double>(dash), total);
            if (!(to > start)) {
                continue;                      // the dash before the line ends where it starts
            }
            res = fn(static_cast<float>(start), static_cast<float>(to));
            if (!res) {
                return res;
            }
        }
        return res;
    }

    /**
     * @brief Calls @p fn(from, to) for each dash of a one-pixel line, with the distances of the
     *        first and the last pixel it lights from the line's first pixel, until @p fn returns
     *        a failure.
     *
     * The line's end pixels are @p length apart, centre to centre. Its pattern is laid from the
     * outer edge of its first pixel to the outer edge of its last, @p length + 1 pixels, as
     * for_each_dash() lays one, and a dash lights from where it starts to a pixel short of
     * where it ends: a dash of n pixels lights n along a row or a column, and a gap of n
     * leaves n dark. A dash under a pixel long lights none; one that lights a single pixel
     * comes as @p from equal to @p to, to be drawn as a point, as a line of no length may draw
     * nothing.
     * @pre makes_dashes(@p dash, @p gap)
     * @return The last result of @p fn; success when there was no dash.
     */
    template<typename F>
    auto for_each_pixel_dash(float length, float dash, float gap, float offset, F&& fn)
        -> std::invoke_result_t<F&, float, float> {
        using result = std::invoke_result_t<F&, float, float>;
        return for_each_dash(length + 1.0f, dash, gap, offset, [&](float from, float to) -> result {
            const float last = to - 1.0f;
            if (last < from) {
                return result{};
            }
            return fn(from, last);
        });
    }

    /**
     * @brief Calls @p fn(at) for each dot along a line @p length pixels long, both ends
     *        included, at its distance from the start, until @p fn returns a failure. The line
     *        starts @p offset pixels into the pattern, so the first dot is @p spacing minus
     *        that from the start (on the start itself when the offset is a whole period).
     * @pre makes_dots(@p spacing)
     * @return The last result of @p fn; success when there was no dot.
     */
    template<typename F>
    auto for_each_dot(float length, float spacing, float offset, F&& fn) -> std::invoke_result_t<F&, float> {
        std::invoke_result_t<F&, float> res{};
        const double total = static_cast<double>(length);
        const double period = static_cast<double>(spacing);
        const double phase = pattern_phase(offset, period);
        const double first = phase > 0.0 ? period - phase : 0.0;
        for (std::uint64_t k = 0;; ++k) {
            const double at = first + period * static_cast<double>(k);
            if (!(at <= total)) {
                break;
            }
            res = fn(static_cast<float>(at));
            if (!res) {
                return res;
            }
        }
        return res;
    }
}

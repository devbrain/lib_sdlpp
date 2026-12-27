/**
 * @file surface_renderer.cc
 * @brief Core surface renderer implementation
 */

#include <sdlpp/video/surface_renderer.hh>
#include <sdlpp/detail/line_pattern.hh>

#include <euler/dda/arc_range.hh>
#include <euler/dda/circle_iterator.hh>
#include <euler/dda/ellipse_iterator.hh>

#include "surface_pixels.hh"
#include "surface_raster.hh"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <string>
#include <utility>

namespace sdlpp {

namespace detail {
    /// What a renderer keeps between draws: buffers, and its surface's codec.
    struct surface_scratch {
        pixel_scratch pixels;
        std::vector<pixel_pos> vertices;
        std::vector<std::int64_t> crossings;
        std::vector<double> work;
        std::vector<channels> source;
        std::vector<std::uint32_t> source_value;
        bool drawing = false; // a draw is under way, its draw function perhaps calling back
        std::optional<pixel_codec> codec;
        const SDL_Surface* codec_surface = nullptr;
        const SDL_Palette* codec_palette = nullptr;
    };
}

namespace {
    using detail::pixel_pos;
    using detail::pixel_sink;
    using detail::to_pixel;

    constexpr const char* not_finite = "Coordinates must be finite";
    constexpr const char* sizes_not_finite = "Sizes must be finite";

    // A rectangle's first and last pixel along one axis, from its position and size, each
    // rounded: worked out before they are held, so a rectangle reaching past where positions
    // are held keeps the part that is held. Empty (last < first) when the size rounds to 0
    // or less.
    [[nodiscard]] std::pair<std::int64_t, std::int64_t> pixel_extent(double at, double size) noexcept {
        const double first = detail::rounded(at);
        const double count = detail::rounded(size);
        if (!(count > 0.0)) {
            return {0, -1};
        }
        return {detail::floor_held(first), detail::floor_held(first + count - 1.0)};
    }

    [[nodiscard]] bool finite_span(std::span<const double> values) noexcept {
        return std::all_of(values.begin(), values.end(), [](double v) { return std::isfinite(v); });
    }

    // The codec for @p s, made once and kept while its surface and palette stay.
    [[nodiscard]] inline expected<const detail::pixel_codec*, std::string> codec_of(detail::surface_scratch& scratch,
                                                                              SDL_Surface* s) {
        const SDL_Palette* palette = SDL_GetSurfacePalette(s);
        if (!scratch.codec || scratch.codec_surface != s || scratch.codec_palette != palette) {
            auto made = detail::pixel_codec::create(s);
            if (!made) {
                scratch.codec.reset();
                return make_unexpectedf(made.error());
            }
            scratch.codec = *made;
            scratch.codec_surface = s;
            scratch.codec_palette = palette;
        }
        return &*scratch.codec;
    }

    // Runs @p draw on a sink for one draw on @p s.
    template<typename F>
    expected<void, std::string> with_sink(SDL_Surface* s, detail::surface_scratch& scratch,
                                          const detail::pixel_box& box, const detail::draw_state& state,
                                          bool may_repeat, F&& draw) {
        if (s == nullptr) {
            return make_unexpectedf("Invalid surface");
        }
        auto codec = codec_of(scratch, s);
        if (!codec) {
            return make_unexpectedf(codec.error());
        }
        pixel_sink sink(s, **codec, box, state, scratch.pixels, may_repeat);
        if (!sink.ready()) {
            return make_unexpectedf(sink.error());
        }
        struct under_way {
            bool& drawing;
            ~under_way() { drawing = false; }
        } mark{scratch.drawing};
        scratch.drawing = true;
        draw(sink);
        sink.finish();
        return {};
    }

    void raster_styled_line(pixel_sink& sink, double x0, double y0, double x1, double y1, const line_style& style) {
        if (style.type == line_style_type::dashed && detail::makes_dashes(style.dash, style.gap)) {
            const double dash = static_cast<double>(style.dash);
            const double gap = static_cast<double>(style.gap);
            detail::raster_line_dashed(sink, x0, y0, x1, y1, dash, gap,
                                       detail::pattern_phase(style.offset, dash + gap));
        } else if (style.type == line_style_type::dotted && detail::makes_dots(style.spacing)) {
            const double spacing = static_cast<double>(style.spacing);
            detail::raster_line_dotted(sink, x0, y0, x1, y1, spacing, detail::pattern_phase(style.offset, spacing));
        } else {
            detail::raster_line(sink, x0, y0, x1, y1);
        }
    }

    // Whether a styled line may name a pixel twice.
    [[nodiscard]] bool styled_repeats(const line_style& style) noexcept {
        return style.type != line_style_type::solid;
    }

    // The rows of the ellipse about @p cx, @p cy with semi-axes @p a across and @p b down that
    // lie within the box: @p row(y, dy) for each.
    template<typename F>
    void for_each_conic_row(const detail::pixel_box& box, std::int64_t cy, int b, F&& row) {
        const std::int64_t from = std::max(cy - b, box.y0);
        const std::int64_t to = std::min(cy + b, box.y1);
        for (std::int64_t y = from; y <= to; ++y) {
            row(y, static_cast<int>(y - cy));
        }
    }

    // The fill of the ellipse (a circle when @p circle): one run a row.
    void raster_conic_fill(pixel_sink& sink, std::int64_t cx, std::int64_t cy, int a, int b, bool circle) {
        for_each_conic_row(sink.box(), cy, b, [&](std::int64_t y, int dy) {
            const int w = circle ? euler::dda::circle_row_half_width(a, dy)
                                 : euler::dda::ellipse_row_half_width(a, b, dy);
            if (w >= 0) {
                sink.span(y, cx - w, cx + w);
            }
        });
    }

    // The outline of the ellipse (a circle when @p circle): the fill's pixels with a side
    // outside it, a run each side of the centre on each row, one when they meet.
    void raster_conic_outline(pixel_sink& sink, std::int64_t cx, std::int64_t cy, int a, int b, bool circle) {
        for_each_conic_row(sink.box(), cy, b, [&](std::int64_t y, int dy) {
            const euler::dda::span run = circle ? euler::dda::circle_row_outline(a, dy)
                                                : euler::dda::ellipse_row_outline(a, b, dy);
            if (run.x_start > run.x_end) {
                return;
            }
            if (run.x_start == 0) {
                sink.span(y, cx - run.x_end, cx + run.x_end);
                return;
            }
            sink.span(y, cx + run.x_start, cx + run.x_end);
            sink.span(y, cx - run.x_end, cx - run.x_start);
        });
    }

    void raster_styled_thick_line(pixel_sink& sink, double x0, double y0, double x1, double y1, double width,
                                  const line_style& style) {
        if (style.type == line_style_type::dashed && detail::makes_dashes(style.dash, style.gap)) {
            const double dash = static_cast<double>(style.dash);
            const double gap = static_cast<double>(style.gap);
            detail::raster_thick_line_dashed(sink, x0, y0, x1, y1, width, dash, gap,
                                             detail::pattern_phase(style.offset, dash + gap));
        } else if (style.type == line_style_type::dotted && detail::makes_dots(style.spacing)) {
            const double spacing = static_cast<double>(style.spacing);
            detail::raster_thick_line_dotted(sink, x0, y0, x1, y1, width, spacing,
                                             detail::pattern_phase(style.offset, spacing));
        } else {
            detail::raster_thick_line(sink, x0, y0, x1, y1, width);
        }
    }
}

// Surface renderer implementation
surface_renderer::surface_renderer(const surface& surface)
    : surface_(surface.get())
    , owns_surface_(false) {
}

surface_renderer::surface_renderer(int width, int height, SDL_PixelFormat format)
    : surface_(SDL_CreateSurface(width, height, format))
    , owns_surface_(true) {
}

surface_renderer::~surface_renderer() {
    if (owns_surface_ && surface_) {
        SDL_DestroySurface(surface_);
    }
}

surface_renderer::surface_renderer(surface_renderer&& other) noexcept
    : surface_(std::exchange(other.surface_, nullptr))
    , owns_surface_(std::exchange(other.owns_surface_, false))
    , draw_color_(other.draw_color_)
    , blend_mode_(other.blend_mode_)
    , clip_rect_(other.clip_rect_)
    , line_style_(other.line_style_)
    , alpha_test_(other.alpha_test_)
    , draw_alpha_mod_(other.draw_alpha_mod_)
    , draw_function_(std::move(other.draw_function_))
    , draw_index_(other.draw_index_)
    , draw_index_table_(std::move(other.draw_index_table_))
    , points_(std::move(other.points_))
    , scratch_(std::move(other.scratch_)) {
}

surface_renderer& surface_renderer::operator=(surface_renderer&& other) noexcept {
    if (this != &other) {
        if (owns_surface_ && surface_) {
            SDL_DestroySurface(surface_);
        }
        surface_ = std::exchange(other.surface_, nullptr);
        owns_surface_ = std::exchange(other.owns_surface_, false);
        draw_color_ = other.draw_color_;
        blend_mode_ = other.blend_mode_;
        clip_rect_ = other.clip_rect_;
        line_style_ = other.line_style_;
        alpha_test_ = other.alpha_test_;
        draw_alpha_mod_ = other.draw_alpha_mod_;
        draw_function_ = std::move(other.draw_function_);
        draw_index_ = other.draw_index_;
        draw_index_table_ = std::move(other.draw_index_table_);
        points_ = std::move(other.points_);
        scratch_ = std::move(other.scratch_);
    }
    return *this;
}

detail::surface_scratch& surface_renderer::scratch() {
    if (!scratch_) {
        scratch_ = std::make_unique<detail::surface_scratch>();
    }
    return *scratch_;
}

expected<void, std::string> surface_renderer::not_drawing() const {
    if (scratch_ && scratch_->drawing) {
        return make_unexpectedf("The renderer is in the middle of a draw: its draw function cannot draw with it, "
                                "or change its draw function, index table or line style");
    }
    return {};
}

detail::draw_state surface_renderer::state_for(blend_mode mode) const {
    detail::draw_state state;
    state.source = draw_color_;
    state.mode = mode;
    state.alpha_test = alpha_test_;
    state.alpha_mod = draw_alpha_mod_;
    state.function = draw_function_ ? &draw_function_ : nullptr;
    state.index = draw_index_ ? *draw_index_ : -1;
    state.table = draw_index_table_ ? draw_index_table_->data() : nullptr;
    return state;
}

expected<void, std::string> surface_renderer::clear() {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }
    const detail::pixel_box whole = detail::clip_box(surface_, std::nullopt);
    detail::draw_state state;
    state.source = draw_color_;
    state.index = draw_index_ ? *draw_index_ : -1;
    return with_sink(surface_, scratch(), whole, state, false, [&](pixel_sink& sink) {
        for (std::int64_t y = whole.y0; y <= whole.y1; ++y) {
            sink.span(y, whole.x0, whole.x1);
        }
    });
}

expected<void, std::string> surface_renderer::set_draw_color(const color& c) {
    draw_color_ = c;
    draw_index_.reset();
    return {};
}

expected<color, std::string> surface_renderer::get_draw_color() const {
    return draw_color_;
}

expected<void, std::string> surface_renderer::set_draw_blend_mode(blend_mode mode) {
    if (!detail::known_blend_mode(mode)) {
        return make_unexpectedf("Invalid blend mode");
    }
    blend_mode_ = mode;
    return {};
}

expected<blend_mode, std::string> surface_renderer::get_draw_blend_mode() const {
    return blend_mode_;
}

expected<void, std::string> surface_renderer::set_alpha_test(bool on) {
    alpha_test_ = on;
    return {};
}

expected<bool, std::string> surface_renderer::get_alpha_test() const {
    return alpha_test_;
}

expected<void, std::string> surface_renderer::set_draw_alpha_mod(uint8_t alpha) {
    draw_alpha_mod_ = alpha;
    return {};
}

expected<uint8_t, std::string> surface_renderer::get_draw_alpha_mod() const {
    return draw_alpha_mod_;
}

expected<void, std::string> surface_renderer::set_draw_function(draw_function f) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    draw_function_ = std::move(f);
    return {};
}

namespace {
    // The number of palette indices @p s's format holds, or why it holds none.
    [[nodiscard]] expected<unsigned, std::string> index_count(const SDL_Surface* s) {
        if (s == nullptr) {
            return make_unexpectedf("Invalid surface");
        }
        if (!SDL_ISPIXELFORMAT_INDEXED(s->format)) {
            return make_unexpectedf("Only an indexed surface draws palette indices");
        }
        return 1u << SDL_BITSPERPIXEL(s->format);
    }
}

expected<void, std::string> surface_renderer::set_draw_index(uint8_t index) {
    auto count = index_count(surface_);
    if (!count) {
        return make_unexpectedf(count.error());
    }
    if (index >= *count) {
        return make_unexpectedf("The surface's format holds no index " + std::to_string(index));
    }
    draw_index_ = index;
    return {};
}

expected<std::optional<uint8_t>, std::string> surface_renderer::get_draw_index() const {
    return draw_index_;
}

expected<void, std::string> surface_renderer::set_draw_index_table(std::optional<index_table> table) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (table) {
        auto count = index_count(surface_);
        if (!count) {
            return make_unexpectedf(count.error());
        }
        // Only the indices the format holds are looked up; what they give must be held too.
        for (unsigned source = 0; source < *count; ++source) {
            for (unsigned destination = 0; destination < *count; ++destination) {
                const uint8_t made = (*table)(static_cast<uint8_t>(source), static_cast<uint8_t>(destination));
                if (made >= *count) {
                    return make_unexpectedf("The table gives index " + std::to_string(made)
                                            + ", which the surface's format does not hold");
                }
            }
        }
    }
    draw_index_table_ = table ? std::make_unique<const index_table>(*table) : nullptr;
    return {};
}

expected<std::optional<rect<int>>, std::string> surface_renderer::get_clip_rect() const {
    return clip_rect_;
}

expected<void, std::string> surface_renderer::set_clip_rect_impl(double x, double y, double w, double h) {
    if (!detail::all_finite({x, y, w, h})) {
        return make_unexpectedf(not_finite);
    }
    const auto [x0, x_last] = pixel_extent(x, w);
    const auto [y0, y_last] = pixel_extent(y, h);
    if (x_last < x0 || y_last < y0) {
        clip_rect_ = rect<int>{0, 0, 0, 0};
        return {};
    }
    std::int64_t x1 = x_last + 1;
    std::int64_t y1 = y_last + 1;
    std::int64_t left = x0;
    std::int64_t top = y0;
    if (surface_) {
        left = std::max<std::int64_t>(left, 0);
        top = std::max<std::int64_t>(top, 0);
        x1 = std::min<std::int64_t>(x1, surface_->w);
        y1 = std::min<std::int64_t>(y1, surface_->h);
    } else {
        constexpr std::int64_t lo = std::numeric_limits<int>::min();
        constexpr std::int64_t hi = std::numeric_limits<int>::max();
        left = std::clamp(left, lo, hi);
        top = std::clamp(top, lo, hi);
        x1 = std::clamp(x1, left, std::min(hi, left + hi));
        y1 = std::clamp(y1, top, std::min(hi, top + hi));
    }
    if (x1 <= left || y1 <= top) {
        clip_rect_ = rect<int>{0, 0, 0, 0};
    } else {
        clip_rect_ = rect<int>{static_cast<int>(left), static_cast<int>(top), static_cast<int>(x1 - left),
                               static_cast<int>(y1 - top)};
    }
    return {};
}

expected<void, std::string> surface_renderer::point_impl(double x, double y) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x, y})) {
        return make_unexpectedf(not_finite);
    }
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) { sink.plot(to_pixel(x), to_pixel(y)); });
}

expected<void, std::string> surface_renderer::line_impl(double x0, double y0, double x1, double y1,
                                                        const line_style& style) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x0, y0, x1, y1})) {
        return make_unexpectedf(not_finite);
    }
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) { raster_styled_line(sink, x0, y0, x1, y1, style); });
}

expected<void, std::string> surface_renderer::line_aa_impl(double x0, double y0, double x1, double y1) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x0, y0, x1, y1})) {
        return make_unexpectedf(not_finite);
    }
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) { detail::raster_line_aa(sink, x0, y0, x1, y1); });
}

expected<void, std::string> surface_renderer::thick_line_impl(double x0, double y0, double x1, double y1, float width,
                                                              const line_style& style) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x0, y0, x1, y1})) {
        return make_unexpectedf(not_finite);
    }
    if (!(width > 0.0f) || !std::isfinite(width)) {
        return make_unexpectedf("Line width must be positive and finite");
    }
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_),
                     styled_repeats(style), [&](pixel_sink& sink) {
                         raster_styled_thick_line(sink, x0, y0, x1, y1, static_cast<double>(width), style);
                     });
}

expected<void, std::string> surface_renderer::rect_impl(double x, double y, double w, double h, bool fill) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x, y, w, h})) {
        return make_unexpectedf(not_finite);
    }
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }
    const auto [left, right] = pixel_extent(x, w);
    const auto [top, bottom] = pixel_extent(y, h);
    if (right < left || bottom < top) {
        return {};
    }
    const detail::pixel_box box = detail::clip_box(surface_, clip_rect_);
    return with_sink(surface_, scratch(), box, state_for(blend_mode_), false, [&](pixel_sink& sink) {
        if (fill) {
            for (std::int64_t row = std::max(top, box.y0); row <= std::min(bottom, box.y1); ++row) {
                sink.span(row, left, right);
            }
            return;
        }
        sink.span(top, left, right);
        if (bottom > top) {
            sink.span(bottom, left, right);
        }
        for (std::int64_t row = std::max(top + 1, box.y0); row <= std::min(bottom - 1, box.y1); ++row) {
            sink.plot(left, row);
            if (right > left) {
                sink.plot(right, row);
            }
        }
    });
}

expected<void, std::string> surface_renderer::arrow_impl(double x0, double y0, double x1, double y1, float head_size,
                                                         float head_angle, float thickness) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x0, y0, x1, y1})) {
        return make_unexpectedf(not_finite);
    }
    if (!std::isfinite(head_size) || !std::isfinite(head_angle) || !std::isfinite(thickness)) {
        return make_unexpectedf(sizes_not_finite);
    }
    // The direction at a quarter of the scale when the ends are so far apart that their
    // difference overflows; it is the same direction.
    const double scale = std::isfinite(x1 - x0) && std::isfinite(y1 - y0) ? 1.0 : 0.25;
    const double dx = x1 * scale - x0 * scale;
    const double dy = y1 * scale - y0 * scale;
    const double len = std::hypot(dx, dy);
    const bool head = len > 0.0 && head_size > 0.0f;
    double w1x = 0.0;
    double w1y = 0.0;
    double w2x = 0.0;
    double w2y = 0.0;
    if (head) {
        const double ux = dx / len;
        const double uy = dy / len;
        const double rad = static_cast<double>(head_angle) * std::numbers::pi / 180.0;
        const double cos_a = std::cos(rad);
        const double sin_a = std::sin(rad);
        const double size = static_cast<double>(head_size);
        w1x = x1 + size * (-ux * cos_a + uy * sin_a);
        w1y = y1 + size * (-ux * sin_a - uy * cos_a);
        w2x = x1 + size * (-ux * cos_a - uy * sin_a);
        w2y = y1 + size * (ux * sin_a - uy * cos_a);
        if (!detail::all_finite({w1x, w1y, w2x, w2y})) {
            return make_unexpectedf(not_finite);
        }
    }
    const bool thick = thickness > 1.0f;
    const line_style style = line_style_;
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), true,
                     [&](pixel_sink& sink) {
                         const auto line = [&](double ax, double ay, double bx, double by) {
                             if (thick) {
                                 raster_styled_thick_line(sink, ax, ay, bx, by, static_cast<double>(thickness), style);
                             } else {
                                 raster_styled_line(sink, ax, ay, bx, by, style);
                             }
                         };
                         line(x0, y0, x1, y1);
                         if (head) {
                             line(x1, y1, w1x, w1y);
                             line(x1, y1, w2x, w2y);
                         }
                     });
}

expected<void, std::string> surface_renderer::cross_impl(double cx, double cy, float size, float thickness) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({cx, cy})) {
        return make_unexpectedf(not_finite);
    }
    if (!std::isfinite(size) || !std::isfinite(thickness)) {
        return make_unexpectedf(sizes_not_finite);
    }
    const double h = static_cast<double>(size) / 2.0;
    if (!detail::all_finite({cx - h, cy - h, cx + h, cy + h})) {
        return make_unexpectedf(not_finite);
    }
    const bool thick = thickness > 1.0f;
    const line_style style = line_style_;
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), true,
                     [&](pixel_sink& sink) {
                         const auto line = [&](double ax, double ay, double bx, double by) {
                             if (thick) {
                                 raster_styled_thick_line(sink, ax, ay, bx, by, static_cast<double>(thickness), style);
                             } else {
                                 raster_styled_line(sink, ax, ay, bx, by, style);
                             }
                         };
                         line(cx - h, cy - h, cx + h, cy + h);
                         line(cx - h, cy + h, cx + h, cy - h);
                     });
}

expected<void, std::string> surface_renderer::ellipse_impl(double cx, double cy, int rx, int ry, bool fill,
                                                           bool circle) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({cx, cy})) {
        return make_unexpectedf(not_finite);
    }
    if (rx < 0 || ry < 0) {
        return make_unexpectedf(circle ? "Circle radius must be non-negative" : "Ellipse radii must be non-negative");
    }
    const std::int64_t x = to_pixel(cx);
    const std::int64_t y = to_pixel(cy);
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) {
                         if (fill) {
                             raster_conic_fill(sink, x, y, rx, ry, circle);
                         } else {
                             raster_conic_outline(sink, x, y, rx, ry, circle);
                         }
                     });
}

expected<void, std::string> surface_renderer::ellipse_arc_impl(double cx, double cy, int rx, int ry, float start,
                                                               float end) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({cx, cy})) {
        return make_unexpectedf(not_finite);
    }
    if (!std::isfinite(start) || !std::isfinite(end)) {
        return make_unexpectedf("Angles must be finite");
    }
    if (rx < 0 || ry < 0) {
        return make_unexpectedf("Ellipse radii must be non-negative");
    }
    const std::int64_t x = to_pixel(cx);
    const std::int64_t y = to_pixel(cy);
    const euler::dda::arc_range<float> arc(start, end);
    const bool circle = rx == ry;
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) {
                         // A point has no angle: the arc of one is the point, whatever the angles.
                         if (arc.is_full() || (rx == 0 && ry == 0)) {
                             raster_conic_outline(sink, x, y, rx, ry, circle);
                             return;
                         }
                         const detail::pixel_box& box = sink.box();
                         for_each_conic_row(box, y, ry, [&](std::int64_t row, int dy) {
                             const euler::dda::span run = circle ? euler::dda::circle_row_outline(rx, dy)
                                                                 : euler::dda::ellipse_row_outline(rx, ry, dy);
                             // The run's pixels right of the centre, then their mirror images left
                             // of it, the centre's column once; only those within the box.
                             const auto side = [&](std::int64_t sign, std::int64_t lo, std::int64_t hi) {
                                 for (std::int64_t dx = lo; dx <= hi; ++dx) {
                                     const auto offset = static_cast<int>(sign * dx);
                                     const float angle = circle
                                                             ? euler::dda::circle_pixel_angle<float>(offset, dy)
                                                             : euler::dda::ellipse_pixel_angle<float>(rx, ry, offset,
                                                                                                      dy);
                                     if (arc.contains(angle)) {
                                         sink.plot(x + sign * dx, row);
                                     }
                                 }
                             };
                             const std::int64_t first = run.x_start;
                             const std::int64_t last = run.x_end;
                             side(1, std::max(first, box.x0 - x), std::min(last, box.x1 - x));
                             side(-1, std::max({first, std::int64_t{1}, x - box.x1}), std::min(last, x - box.x0));
                         });
                     });
}

expected<void, std::string> surface_renderer::bezier_impl(std::span<const double> control) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!finite_span(control)) {
        return make_unexpectedf(not_finite);
    }
    const detail::pixel_box box = detail::clip_box(surface_, clip_rect_);
    return with_sink(surface_, scratch(), box, state_for(blend_mode_), true, [&](pixel_sink& sink) {
        detail::polyline out(sink);
        out.move_to(control[0], control[1]);
        if (control.size() == 6) {
            detail::flatten_quad(out, box, {control[0], control[1], control[2], control[3], control[4], control[5]});
        } else {
            detail::flatten_cubic(out, box, {control[0], control[1], control[2], control[3], control[4], control[5],
                                             control[6], control[7]});
        }
    });
}

expected<void, std::string> surface_renderer::bspline_impl(int degree) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (degree < 1) {
        return make_unexpectedf("B-spline degree must be at least 1");
    }
    const std::size_t count = points_.size() / 2;
    if (count < static_cast<std::size_t>(degree) + 1) {
        return make_unexpectedf("Not enough control points for specified degree");
    }
    if (!finite_span(points_)) {
        return make_unexpectedf(not_finite);
    }
    const detail::pixel_box box = detail::clip_box(surface_, clip_rect_);
    auto& kept = scratch();
    return with_sink(surface_, kept, box, state_for(blend_mode_), true, [&](pixel_sink& sink) {
        detail::polyline out(sink);
        out.move_to(points_[0], points_[1]);
        detail::flatten_bspline(out, box, points_, degree, kept.work);
    });
}

expected<void, std::string> surface_renderer::catmull_rom_impl(float tension) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (points_.size() / 2 < 2) {
        return make_unexpectedf("Need at least 2 points for Catmull-Rom spline");
    }
    if (!finite_span(points_)) {
        return make_unexpectedf(not_finite);
    }
    if (!std::isfinite(tension)) {
        return make_unexpectedf("Tension must be finite");
    }
    const detail::pixel_box box = detail::clip_box(surface_, clip_rect_);
    return with_sink(surface_, scratch(), box, state_for(blend_mode_), true, [&](pixel_sink& sink) {
        detail::polyline out(sink);
        out.move_to(points_[0], points_[1]);
        detail::flatten_catmull_rom(out, box, points_, static_cast<double>(tension));
    });
}

expected<void, std::string> surface_renderer::polygon_impl(bool close) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    const std::size_t count = points_.size() / 2;
    if (count < 2) {
        return make_unexpectedf("Polygon needs at least 2 vertices");
    }
    if (!finite_span(points_)) {
        return make_unexpectedf(not_finite);
    }
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), true,
                     [&](pixel_sink& sink) {
                         detail::polyline out(sink);
                         for (std::size_t i = 0; i < count; ++i) {
                             out.line_to(points_[2 * i], points_[2 * i + 1]);
                         }
                         if (close && count > 2) {
                             out.line_to(points_[0], points_[1]);
                         }
                     });
}

expected<void, std::string> surface_renderer::fill_polygon_impl() {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    const std::size_t count = points_.size() / 2;
    if (count < 3) {
        return make_unexpectedf("Polygon needs at least 3 vertices to fill");
    }
    if (!finite_span(points_)) {
        return make_unexpectedf(not_finite);
    }
    auto& kept = scratch();
    return with_sink(surface_, kept, detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), true,
                     [&](pixel_sink& sink) {
                         detail::raster_polygon_fill(sink, points_, kept.vertices, kept.crossings);
                     });
}

expected<void, std::string> surface_renderer::fill_polygon_area_impl() {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    const std::size_t count = points_.size() / 2;
    if (count < 3) {
        return make_unexpectedf("Polygon needs at least 3 vertices to fill");
    }
    if (!finite_span(points_)) {
        return make_unexpectedf(not_finite);
    }
    auto& kept = scratch();
    return with_sink(surface_, kept, detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) { detail::raster_polygon_area(sink, points_, kept.crossings); });
}

expected<void, std::string> surface_renderer::polygon_aa_impl(bool close) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    const std::size_t count = points_.size() / 2;
    if (count < 2) {
        return make_unexpectedf("Polygon needs at least 2 vertices");
    }
    if (!finite_span(points_)) {
        return make_unexpectedf(not_finite);
    }
    return with_sink(surface_, scratch(), detail::clip_box(surface_, clip_rect_), state_for(blend_mode_), false,
                     [&](pixel_sink& sink) {
                         for (std::size_t i = 0; i + 1 < count; ++i) {
                             detail::raster_line_aa(sink, points_[2 * i], points_[2 * i + 1], points_[2 * i + 2],
                                                    points_[2 * i + 3]);
                         }
                         if (close && count > 2) {
                             detail::raster_line_aa(sink, points_[2 * count - 2], points_[2 * count - 1], points_[0],
                                                    points_[1]);
                         }
                     });
}

expected<void, std::string> surface_renderer::blend_surface_impl(const surface_renderer& src,
                                                                 const std::optional<rect<double>>& src_rect,
                                                                 const point<int>& dst_pos, blend_mode mode,
                                                                 bool by_indices) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }
    if (!src.surface_) {
        return make_unexpectedf("Invalid source surface");
    }
    if (!detail::known_blend_mode(mode)) {
        return make_unexpectedf("Invalid blend mode");
    }
    if (by_indices
        && (!SDL_ISPIXELFORMAT_INDEXED(src.surface_->format) || !SDL_ISPIXELFORMAT_INDEXED(surface_->format))) {
        return make_unexpectedf("blend_surface_indices draws an indexed surface onto an indexed one");
    }
    SDL_Surface* from = src.surface_;
    // The source area, cut to the source; what remains lands where it would have.
    std::int64_t sx0 = 0;
    std::int64_t sy0 = 0;
    std::int64_t sx1 = from->w;
    std::int64_t sy1 = from->h;
    std::int64_t ox = dst_pos.x;
    std::int64_t oy = dst_pos.y;
    if (src_rect) {
        if (!detail::all_finite({src_rect->x, src_rect->y, src_rect->w, src_rect->h})) {
            return make_unexpectedf(not_finite);
        }
        const auto [x, x_last] = pixel_extent(src_rect->x, src_rect->w);
        const auto [y, y_last] = pixel_extent(src_rect->y, src_rect->h);
        if (x_last < x || y_last < y) {
            return {};
        }
        sx0 = std::max<std::int64_t>(x, 0);
        sy0 = std::max<std::int64_t>(y, 0);
        sx1 = std::min<std::int64_t>(x_last + 1, from->w);
        sy1 = std::min<std::int64_t>(y_last + 1, from->h);
        ox += sx0 - x;
        oy += sy0 - y;
    }
    if (sx1 <= sx0 || sy1 <= sy0) {
        return {};
    }
    auto codec = detail::pixel_codec::create(from);
    if (!codec) {
        return make_unexpectedf(codec.error());
    }
    if (!SDL_LockSurface(from)) {
        return make_unexpectedf(get_error());
    }
    struct unlock {
        SDL_Surface* s;
        ~unlock() { SDL_UnlockSurface(s); }
    } unlock_source{from};

    const detail::pixel_box box = detail::clip_box(surface_, clip_rect_);
    const auto* pixels = static_cast<const std::uint8_t*>(from->pixels);
    const std::int64_t x_from = std::max(ox, box.x0);
    const std::int64_t x_to = std::min(ox + (sx1 - sx0) - 1, box.x1);
    const std::int64_t y_from = std::max(oy, box.y0);
    const std::int64_t y_to = std::min(oy + (sy1 - sy0) - 1, box.y1);
    if (x_from > x_to || y_from > y_to) {
        return {};
    }
    const auto value = [&](std::int64_t x, std::int64_t y) {
        const std::uint8_t* row = pixels + (sy0 + (y - oy)) * from->pitch;
        return codec->load(row, sx0 + (x - ox));
    };
    // An indexed source's pixels are drawn with their indices, which an index table looks up.
    const bool indexed = codec->indexed();
    // Drawn by its indices, a source goes as through the default index table when no table is
    // set: its indices are written as they are. So does an indexed source with this surface's
    // palette (its colours begin this palette, as SDL's blit has it).
    const bool keeps_indices = by_indices || [&] {
        const SDL_Palette* own = SDL_GetSurfacePalette(surface_);
        const SDL_Palette* theirs = SDL_GetSurfacePalette(from);
        if (!indexed || !SDL_ISPIXELFORMAT_INDEXED(surface_->format) || own == nullptr || theirs == nullptr) {
            return false;
        }
        return own == theirs
               || (theirs->ncolors <= own->ncolors
                   && std::memcmp(theirs->colors, own->colors,
                                  static_cast<std::size_t>(theirs->ncolors) * sizeof(SDL_Color)) == 0);
    }();
    // The source's colour key: its pixels of that value are left out, as SDL's blit leaves them.
    // A direct colour key matches the colour bits alone.
    std::optional<std::uint32_t> key;
    std::uint32_t key_bits = ~std::uint32_t{0};
    const SDL_PixelFormatDetails* key_format = nullptr;
    if (SDL_SurfaceHasColorKey(from)) {
        Uint32 k = 0;
        if (!SDL_GetSurfaceColorKey(from, &k)) {
            return make_unexpectedf(get_error());
        }
        if (!indexed) {
            key_format = SDL_GetPixelFormatDetails(from->format);
            if (key_format == nullptr) {
                return make_unexpectedf(get_error());
            }
            key_bits = key_format->Rmask | key_format->Gmask | key_format->Bmask;
        }
        key = k & key_bits;
    }
    // A pixel's value as a colour key holds it: what is stored, but for a 24-bit pixel, which
    // SDL builds from its channels by the format's shifts whatever the byte order.
    const bool key_by_channels = key_format != nullptr && key_format->bytes_per_pixel == 3;
    const auto keyed = [&](std::uint32_t v, const detail::channels& c) {
        if (!key) {
            return false;
        }
        const std::uint32_t as_key = key_by_channels
                                         ? (c.r << key_format->Rshift) | (c.g << key_format->Gshift)
                                               | (c.b << key_format->Bshift)
                                         : v;
        return (as_key & key_bits) == *key;
    };
    // Drawn onto its own surface, the source is read before any of it is written over.
    auto& kept = scratch();
    const bool onto_itself = from == surface_;
    kept.source.clear();
    kept.source_value.clear();
    if (onto_itself) {
        for (std::int64_t y = y_from; y <= y_to; ++y) {
            for (std::int64_t x = x_from; x <= x_to; ++x) {
                const std::uint32_t v = value(x, y);
                kept.source.push_back(codec->unmap(v));
                kept.source_value.push_back(v);
            }
        }
    }
    detail::draw_state state = state_for(mode);
    if (keeps_indices && state.table == nullptr) {
        // Never destroyed: a draw from a static object's destructor may still need it.
        static const index_table* const copies_indices = new index_table;
        state.table = copies_indices->data();
    }
    return with_sink(surface_, kept, box, state, false, [&](pixel_sink& sink) {
        std::size_t next = 0;
        for (std::int64_t y = y_from; y <= y_to; ++y) {
            for (std::int64_t x = x_from; x <= x_to; ++x) {
                std::uint32_t v = 0;
                detail::channels c{};
                if (onto_itself) {
                    c = kept.source[next];
                    v = kept.source_value[next];
                    ++next;
                } else {
                    v = value(x, y);
                    c = codec->unmap(v);
                }
                if (keyed(v, c)) {
                    continue;
                }
                const color as_color{static_cast<uint8_t>(c.r), static_cast<uint8_t>(c.g),
                                     static_cast<uint8_t>(c.b), static_cast<uint8_t>(c.a)};
                if (indexed) {
                    sink.plot_indexed(x, y, as_color, static_cast<std::uint8_t>(v));
                } else {
                    sink.plot_color(x, y, as_color);
                }
            }
        }
    });
}

expected<void, std::string> surface_renderer::gradient_impl(double x, double y, double w, double h, const color& c1,
                                                            const color& c2, const color& c3, const color& c4) {
    if (auto idle = not_drawing(); !idle) {
        return idle;
    }
    if (!detail::all_finite({x, y, w, h})) {
        return make_unexpectedf(not_finite);
    }
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }
    const auto [left, right] = pixel_extent(x, w);
    const auto [top, bottom] = pixel_extent(y, h);
    if (right < left || bottom < top) {
        return {};
    }
    const detail::pixel_box box = detail::clip_box(surface_, clip_rect_);
    // The corners' colours at the first and the last pixel: a rectangle one pixel across or
    // down takes the first.
    const double across = right > left ? static_cast<double>(right - left) : 1.0;
    const double down = bottom > top ? static_cast<double>(bottom - top) : 1.0;
    return with_sink(surface_, scratch(), box, state_for(blend_mode_), false, [&](pixel_sink& sink) {
        const auto mix = [](double a, double b, double t) { return a + (b - a) * t; };
        const auto channel = [](double v) {
            return static_cast<uint8_t>(std::clamp(std::round(v), 0.0, 255.0));
        };
        for (std::int64_t row = std::max(top, box.y0); row <= std::min(bottom, box.y1); ++row) {
            const double ty = static_cast<double>(row - top) / down;
            for (std::int64_t col = std::max(left, box.x0); col <= std::min(right, box.x1); ++col) {
                const double tx = static_cast<double>(col - left) / across;
                const auto at = [&](uint8_t tl, uint8_t tr, uint8_t br, uint8_t bl) {
                    const double upper = mix(tl, tr, tx);
                    const double lower = mix(bl, br, tx);
                    return channel(mix(upper, lower, ty));
                };
                sink.plot_color(col, row, color{at(c1.r, c2.r, c3.r, c4.r), at(c1.g, c2.g, c3.g, c4.g),
                                                at(c1.b, c2.b, c3.b, c4.b), at(c1.a, c2.a, c3.a, c4.a)});
            }
        }
    });
}

expected<void, std::string> surface_renderer::set_alpha_mod(uint8_t alpha) {
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }

    if (!SDL_SetSurfaceAlphaMod(surface_, alpha)) {
        return make_unexpectedf(get_error());
    }

    return {};
}

expected<uint8_t, std::string> surface_renderer::get_alpha_mod() const {
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }

    uint8_t alpha;
    if (!SDL_GetSurfaceAlphaMod(surface_, &alpha)) {
        return make_unexpectedf(get_error());
    }

    return alpha;
}

expected<void, std::string> surface_renderer::set_color_mod(uint8_t r, uint8_t g, uint8_t b) {
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }

    if (!SDL_SetSurfaceColorMod(surface_, r, g, b)) {
        return make_unexpectedf(get_error());
    }

    return {};
}

expected<std::tuple<uint8_t, uint8_t, uint8_t>, std::string> surface_renderer::get_color_mod() const {
    if (!surface_) {
        return make_unexpectedf("Invalid surface");
    }

    uint8_t r, g, b;
    if (!SDL_GetSurfaceColorMod(surface_, &r, &g, &b)) {
        return make_unexpectedf(get_error());
    }

    return std::make_tuple(r, g, b);
}

} // namespace sdlpp

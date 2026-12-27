/**
 * @file surface_renderer.hh
 * @brief Software renderer that draws straight into an SDL surface's pixels
 */

#pragma once

#include <sdlpp/detail/expected.hh>
#include <sdlpp/detail/export.hh>
#include <sdlpp/video/color.hh>
#include <sdlpp/video/line_style.hh>
#include <sdlpp/video/blend_mode.hh>
#include <sdlpp/video/index_table.hh>
#include <sdlpp/video/pixels.hh>
#include <sdlpp/utility/geometry.hh>
#include <sdlpp/utility/geometry_concepts.hh>
#include <sdlpp/video/surface.hh>
#include <cstdint>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

// Euler angles (with warning suppression)
#include <sdlpp/core/euler.hh>

namespace sdlpp {

namespace detail {
    struct surface_scratch;
    struct draw_state;
}

/**
 * @brief Software renderer that operates directly on SDL surfaces
 *
 * Draws the shapes the hardware renderer draws, straight into a surface's memory.
 *
 * A pixel's centre sits at its whole coordinates: a coordinate given as a fraction rounds to
 * the nearest pixel, a half rounding up, so a point at (3.4, 4.5) is the pixel (3, 5).
 * Rectangles round their position and their size. Antialiased lines and thick lines keep
 * their fractions: a pixel belongs to them by where its centre lies. A circle or an ellipse
 * holds the pixels the midpoint of whose edge facing its centre lies inside it, and its
 * outline is those of them with a side outside.
 *
 * Every shape is drawn in the draw colour and the draw blend mode, each of its pixels once,
 * with the formulas SDL's software renderer uses, on any surface whose pixels are 8, 16, 24
 * or 32 bits, packed or indexed, or 1, 2 or 4 bits indexed; on an indexed surface a colour
 * becomes the nearest colour of its palette. A filled shape covers the pixels its outline
 * lights. Only the part of a shape within the clip rectangle and the surface is worked out,
 * so a shape reaching far off the surface costs no more than its visible part. A coordinate,
 * width or size that is not finite is refused.
 *
 * Every draw but clear() also follows the rest of the draw state, in this order: the alpha
 * test skips source pixels -- the draw colour, or a blended surface's or a gradient's own --
 * that are not fully opaque; the draw alpha mod scales the alpha of those that remain; then
 * the draw function, when set, makes the colour written, in place of the blend mode. On an
 * indexed surface a draw index is written as it is, and an index table, when set, gives the
 * index written in place of the blend mode, from the index drawn and the index the pixel
 * holds. Indices do not mix: where an antialiased edge covers part of a pixel, an index is
 * written if it covers at least half.
 *
 * Pixels are worked out exactly within ±2^61 of the origin. A shape reaching further, or a
 * thick or antialiased line longer than about 2^53 pixels, lands as near its place as doubles
 * that large allow, a few units in the last place of its coordinates; and so does a dash or
 * dot pattern that far from its line's start.
 */
class surface_renderer {
public:
    /**
     * @brief Construct renderer for existing surface
     * @param surface Surface to render to (not owned)
     */
    SDLPP_EXPORT explicit surface_renderer(const surface& surface);

    /**
     * @brief Construct renderer with new surface
     * @param width Surface width
     * @param height Surface height
     * @param format Pixel format
     */
    SDLPP_EXPORT surface_renderer(int width, int height, SDL_PixelFormat format);

    /**
     * @brief Destructor
     */
    SDLPP_EXPORT ~surface_renderer();

    // Move operations
    SDLPP_EXPORT surface_renderer(surface_renderer&& other) noexcept;
    SDLPP_EXPORT surface_renderer& operator=(surface_renderer&& other) noexcept;

    // Delete copy operations
    surface_renderer(const surface_renderer&) = delete;
    surface_renderer& operator=(const surface_renderer&) = delete;

    /**
     * @brief Get the underlying surface
     */
    SDL_Surface* get_surface() const { return surface_; }

    /**
     * @brief Check if renderer owns the surface
     */
    bool owns_surface() const { return owns_surface_; }

    // Basic operations

    /**
     * @brief Fill the whole surface with the draw colour, or the draw index, as it is: the
     *        clip rectangle, the blend mode and the rest of the draw state do not apply.
     */
    SDLPP_EXPORT expected<void, std::string> clear();

    /**
     * @brief Set the current drawing color; colours are drawn again after set_draw_index()
     */
    SDLPP_EXPORT expected<void, std::string> set_draw_color(const color& c);

    /**
     * @brief Get the current drawing color
     */
    SDLPP_EXPORT expected<color, std::string> get_draw_color() const;

    /**
     * @brief Set the blend mode for drawing operations
     * @param mode Blend mode to use (defaults to none)
     */
    SDLPP_EXPORT expected<void, std::string> set_draw_blend_mode(blend_mode mode = blend_mode::none);

    /**
     * @brief Get the current blend mode
     */
    SDLPP_EXPORT expected<blend_mode, std::string> get_draw_blend_mode() const;

    /**
     * @brief The colour a draw function makes for a pixel: from its column @p x and row @p y,
     *        the colour drawn there (its alpha modded, and scaled by the coverage where an
     *        antialiased edge covers part of the pixel) and the colour the pixel holds.
     */
    using draw_function = std::function<color(int x, int y, const color& source, const color& destination)>;

    /**
     * @brief Skip, or stop skipping, source pixels whose alpha is below 255: a sprite's
     *        see-through pixels left out whatever the blend mode. A draw colour that is not
     *        fully opaque then draws nothing. Off at first.
     */
    SDLPP_EXPORT expected<void, std::string> set_alpha_test(bool on);

    /**
     * @brief Whether source pixels whose alpha is below 255 are skipped
     */
    SDLPP_EXPORT expected<bool, std::string> get_alpha_test() const;

    /**
     * @brief Scale the alpha of the colours drawn -- the draw colour, a blended surface's or a
     *        gradient's -- by @p alpha / 255, rounded down, as SDL modulates a texture's
     *        alpha: 255, the first value, leaves it.
     *
     * It plays no part in clear(), in a draw index, or in the colour an index table looks
     * up. Not the surface's own alpha mod, which set_alpha_mod() sets for when the surface
     * is blitted elsewhere.
     */
    SDLPP_EXPORT expected<void, std::string> set_draw_alpha_mod(uint8_t alpha);

    /**
     * @brief The scale of the alpha of everything drawn, 255 for none
     */
    SDLPP_EXPORT expected<uint8_t, std::string> get_draw_alpha_mod() const;

    /**
     * @brief Make each pixel drawn the colour @p f makes, in place of the blend mode; an
     *        empty function returns to the blend mode, as at first.
     *
     * @p f is called once for each pixel a draw writes, the pixel's colour then stored as
     * the surface's format stores it (on an indexed surface, the nearest palette colour).
     * An exception from it ends the draw, leaving what was drawn before it. While it runs,
     * the renderer refuses to draw and to change its draw function, index table or line
     * style; the rest of the draw state is read when a draw starts.
     */
    SDLPP_EXPORT expected<void, std::string> set_draw_function(draw_function f);

    /**
     * @brief The draw function, empty when none is set
     */
    [[nodiscard]] const draw_function& get_draw_function() const { return draw_function_; }

    /**
     * @brief Draw the palette index @p index, as it is, in place of the draw colour; an
     *        indexed surface only. set_draw_color() returns to drawing colours.
     *
     * The index is written where shapes and clear() write, whatever the palette holds; the
     * alpha test, the draw alpha mod, the draw function and the blend mode play no part in
     * it. An index table, when set, gives the index shapes write from it; clear() writes the
     * index as it is.
     * @return Error if the surface is not indexed, or its format holds no such index
     */
    SDLPP_EXPORT expected<void, std::string> set_draw_index(uint8_t index);

    /**
     * @brief The palette index drawn, nullopt while colours are drawn
     */
    SDLPP_EXPORT expected<std::optional<uint8_t>, std::string> get_draw_index() const;

    /**
     * @brief Write what @p table gives for the index drawn and the index each pixel holds,
     *        in place of the blend mode; an indexed surface only. nullopt returns to the
     *        blend mode, as at first.
     *
     * The index drawn is the draw index, the index a pixel of an indexed blended surface
     * holds when this surface's format holds it too, or else the nearest palette index to
     * the colour drawn, its alpha not modded. The draw function, when set, comes first.
     * @return Error if the surface is not indexed, or the table gives an index its format
     *         does not hold
     */
    SDLPP_EXPORT expected<void, std::string> set_draw_index_table(std::optional<index_table> table);

    /**
     * @brief Return to the blend mode
     */
    expected<void, std::string> reset_draw_index_table() {
        return set_draw_index_table(std::nullopt);
    }

    /**
     * @brief The index table, null when none is set; it holds until the table is next set
     */
    [[nodiscard]] const index_table* get_draw_index_table() const { return draw_index_table_.get(); }

    /**
     * @brief Set the clipping rectangle: drawing then reaches only its part of the surface.
     *        Its position and size are rounded; it is kept as its part of the surface, an
     *        empty rectangle when it misses the surface.
     */
    template<rect_like R>
    expected<void, std::string> set_clip_rect(const std::optional<R>& clip) {
        if (!clip.has_value()) {
            return reset_clip_rect();
        }
        return set_clip_rect_impl(static_cast<double>(get_x(*clip)), static_cast<double>(get_y(*clip)),
                                  static_cast<double>(get_width(*clip)), static_cast<double>(get_height(*clip)));
    }

    /**
     * @brief Set the current line style
     */
    expected<void, std::string> set_line_style(const line_style& style) {
        if (auto idle = not_drawing(); !idle) {
            return idle;
        }
        line_style_ = style;
        return {};
    }

    /**
     * @brief Get the current line style
     */
    [[nodiscard]] expected<line_style, std::string> get_line_style() const {
        return line_style_;
    }

    /**
     * @brief Get the current clipping rectangle
     */
    SDLPP_EXPORT expected<std::optional<rect<int>>, std::string> get_clip_rect() const;

    /**
     * @brief Reset clipping (disable clipping)
     */
    expected<void, std::string> reset_clip_rect() {
        clip_rect_ = std::nullopt;
        return {};
    }

    /**
     * @brief Set alpha modulation for the entire surface
     */
    SDLPP_EXPORT expected<void, std::string> set_alpha_mod(uint8_t alpha);

    /**
     * @brief Get alpha modulation value
     */
    SDLPP_EXPORT expected<uint8_t, std::string> get_alpha_mod() const;

    /**
     * @brief Set color modulation for the entire surface
     */
    SDLPP_EXPORT expected<void, std::string> set_color_mod(uint8_t r, uint8_t g, uint8_t b);

    /**
     * @brief Get color modulation values
     */
    SDLPP_EXPORT expected<std::tuple<uint8_t, uint8_t, uint8_t>, std::string> get_color_mod() const;

    /**
     * @brief Check if clipping is enabled
     */
    bool is_clip_enabled() const { return clip_rect_.has_value(); }

    // Basic drawing methods

    /**
     * @brief Draw a single point
     */
    template<point_like P>
    expected<void, std::string> draw_point(const P& p) {
        return point_impl(static_cast<double>(get_x(p)), static_cast<double>(get_y(p)));
    }

    /**
     * @brief Draw a solid line bypassing line styling: both end pixels and, along the axis
     *        the line runs further on, the pixel nearest the line at each step; a tie goes
     *        down or right, whichever end the line starts at.
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line_solid(const P1& start, const P2& end) {
        return line_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                         static_cast<double>(get_x(end)), static_cast<double>(get_y(end)), line_style::solid());
    }

    /**
     * @brief Draw a line respecting the current line style
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line(const P1& start, const P2& end) {
        return line_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                         static_cast<double>(get_x(end)), static_cast<double>(get_y(end)), line_style_);
    }

    /**
     * @brief Draw a rectangle outline
     */
    template<rect_like R>
    expected<void, std::string> draw_rect(const R& rect) {
        return rect_impl(static_cast<double>(get_x(rect)), static_cast<double>(get_y(rect)),
                         static_cast<double>(get_width(rect)), static_cast<double>(get_height(rect)), false);
    }

    /**
     * @brief Fill a rectangle
     */
    template<rect_like R>
    expected<void, std::string> fill_rect(const R& r) {
        return rect_impl(static_cast<double>(get_x(r)), static_cast<double>(get_y(r)),
                         static_cast<double>(get_width(r)), static_cast<double>(get_height(r)), true);
    }

    /**
     * @brief Draw an antialiased line using Wu's algorithm
     *
     * Each step along the line covers the two pixels nearest it by how near each is: a pixel
     * takes what the draw blend mode draws (blend when the mode is none), mixed with what it
     * held by that coverage.
     * @param start Start point
     * @param end End point
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line_aa(const P1& start, const P2& end) {
        return line_aa_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                            static_cast<double>(get_x(end)), static_cast<double>(get_y(end)));
    }

    /**
     * @brief Draw a solid thick line bypassing line styling: the pixels whose centres lie
     *        within @p width / 2 of the segment, so its ends are round. A centre on the edge
     *        belongs where the edge faces up or left, so a line of whole width w covers w
     *        pixels across it; a width under 1 is drawn as 1.
     * @return Expected<void> - empty on success, error message on failure (a width that is
     *         not positive, or not finite)
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line_thick_solid(const P1& start, const P2& end, float width) {
        return thick_line_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                               static_cast<double>(get_x(end)), static_cast<double>(get_y(end)), width,
                               line_style::solid());
    }

    /**
     * @brief Draw a thick line respecting the current line style: each dash a thick line of its
     *        own, each dot a thick line of no length at its place. A line of no length is a dot
     *        or a dash where its pattern starts with one.
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line_thick(const P1& start, const P2& end, float width) {
        return thick_line_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                               static_cast<double>(get_x(end)), static_cast<double>(get_y(end)), width, line_style_);
    }

    /**
     * @brief Draw a dashed line: dashes of @p dash pixels and gaps of @p gap, laid
     *        from the outer edge of its first pixel to the outer edge of its last,
     *        so along a row or a column a dash lights @p dash pixels and a gap leaves
     *        @p gap dark. A pixel is lit when its centre falls in a dash; a dash under a
     *        pixel long lights none.
     * @param start Starting point
     * @param end Ending point
     * @param dash Length of solid dash in pixels
     * @param gap Length of gap in pixels; when @p dash + @p gap is under one pixel, or a
     *            length is not finite, the line is drawn solid
     * @param offset How far into the pattern the line starts, in pixels (line_style::offset)
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line_dashed(const P1& start, const P2& end, float dash, float gap,
                                                 float offset = 0.0f) {
        return line_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                         static_cast<double>(get_x(end)), static_cast<double>(get_y(end)),
                         line_style::dashed(dash, gap, offset));
    }

    /**
     * @brief Draw a dotted line: each dot is the line's pixel nearest it
     * @param start Starting point
     * @param end Ending point
     * @param spacing Space between dots in pixels; under one pixel, or not finite, the line
     *                is drawn solid
     * @param offset How far into the pattern the line starts, in pixels (line_style::offset)
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_line_dotted(const P1& start, const P2& end, float spacing, float offset = 0.0f) {
        return line_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                         static_cast<double>(get_x(end)), static_cast<double>(get_y(end)),
                         line_style::dotted(spacing, offset));
    }

    /**
     * @brief Draw an arrow: a line in the current style and a head of two lines from its end
     * @param start Starting point
     * @param end Ending point
     * @param head_size Arrow head length in pixels
     * @param head_angle Arrow head wing angle in degrees
     * @param thickness Line thickness in pixels; over 1, the lines are thick lines
     * @return Expected<void> - empty on success, error message on failure (a size, angle or
     *         thickness that is not finite)
     */
    template<point_like P1, point_like P2>
    expected<void, std::string> draw_arrow(const P1& start, const P2& end, float head_size = 10.0f,
                                           float head_angle = 30.0f, float thickness = 1.0f) {
        return arrow_impl(static_cast<double>(get_x(start)), static_cast<double>(get_y(start)),
                          static_cast<double>(get_x(end)), static_cast<double>(get_y(end)), head_size, head_angle,
                          thickness);
    }

    /**
     * @brief Draw a cross shape (X marker): two lines in the current style
     * @param center Center point
     * @param size Extent of cross in pixels
     * @param thickness Line thickness in pixels; over 1, the lines are thick lines
     * @return Expected<void> - empty on success, error message on failure (a size or
     *         thickness that is not finite)
     */
    template<point_like P>
    expected<void, std::string> draw_cross(const P& center, float size = 5.0f, float thickness = 1.0f) {
        return cross_impl(static_cast<double>(get_x(center)), static_cast<double>(get_y(center)), size, thickness);
    }

    /**
     * @brief Draw a circle outline
     * @param center Center point
     * @param radius Circle radius, not negative; 0 draws the centre pixel
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P>
    expected<void, std::string> draw_circle(const P& center, int radius) {
        return ellipse_impl(static_cast<double>(get_x(center)), static_cast<double>(get_y(center)), radius, radius,
                            false, true);
    }

    /**
     * @brief Fill a circle
     * @param center Center point
     * @param radius Circle radius, not negative; 0 fills the centre pixel
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P>
    expected<void, std::string> fill_circle(const P& center, int radius) {
        return ellipse_impl(static_cast<double>(get_x(center)), static_cast<double>(get_y(center)), radius, radius,
                            true, true);
    }

    /**
     * @brief Draw an ellipse outline
     *
     * Neither radius is negative. With one of them 0 the ellipse is the line of pixels through
     * the centre along the other; with both, the centre pixel.
     *
     * @param center Center point
     * @param rx Horizontal radius
     * @param ry Vertical radius
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P>
    expected<void, std::string> draw_ellipse(const P& center, int rx, int ry) {
        return ellipse_impl(static_cast<double>(get_x(center)), static_cast<double>(get_y(center)), rx, ry, false,
                            false);
    }

    /**
     * @brief Fill an ellipse
     *
     * Neither radius is negative; a zero one fills what draw_ellipse() draws.
     *
     * @param center Center point
     * @param rx Horizontal radius
     * @param ry Vertical radius
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P>
    expected<void, std::string> fill_ellipse(const P& center, int rx, int ry) {
        return ellipse_impl(static_cast<double>(get_x(center)), static_cast<double>(get_y(center)), rx, ry, true,
                            false);
    }

    /**
     * @brief Draw an ellipse arc
     *
     * Neither radius is negative. The arc of radii 0 is the centre pixel, whatever the angles.
     *
     * @param center Center point
     * @param rx Horizontal radius
     * @param ry Vertical radius
     * @param start_angle Start angle in radians
     * @param end_angle End angle in radians
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P>
    expected<void, std::string> draw_ellipse_arc(const P& center, int rx, int ry, float start_angle, float end_angle) {
        return ellipse_arc_impl(static_cast<double>(get_x(center)), static_cast<double>(get_y(center)), rx, ry,
                                start_angle, end_angle);
    }

    /**
     * @brief Draw an ellipse arc using euler angles
     * @param center Ellipse center point
     * @param rx Horizontal radius
     * @param ry Vertical radius
     * @param start_angle Start angle
     * @param end_angle End angle
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P>
    expected<void, std::string> draw_ellipse_arc(const P& center, int rx, int ry,
                                                euler::radian<float> start_angle,
                                                euler::radian<float> end_angle) {
        return draw_ellipse_arc(center, rx, ry, start_angle.value(), end_angle.value());
    }

    // Curves: drawn as one-pixel lines within a quarter pixel of the curve

    /**
     * @brief Draw a quadratic Bezier curve
     * @param p0 Start point
     * @param p1 Control point
     * @param p2 End point
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P1, point_like P2, point_like P3>
    expected<void, std::string> draw_bezier_quad(const P1& p0, const P2& p1, const P3& p2) {
        const double c[] = {static_cast<double>(get_x(p0)), static_cast<double>(get_y(p0)),
                            static_cast<double>(get_x(p1)), static_cast<double>(get_y(p1)),
                            static_cast<double>(get_x(p2)), static_cast<double>(get_y(p2))};
        return bezier_impl(c);
    }

    /**
     * @brief Draw a cubic Bezier curve
     * @param p0 Start point
     * @param p1 First control point
     * @param p2 Second control point
     * @param p3 End point
     * @return Expected<void> - empty on success, error message on failure
     */
    template<point_like P1, point_like P2, point_like P3, point_like P4>
    expected<void, std::string> draw_bezier_cubic(const P1& p0, const P2& p1, const P3& p2, const P4& p3) {
        const double c[] = {static_cast<double>(get_x(p0)), static_cast<double>(get_y(p0)),
                            static_cast<double>(get_x(p1)), static_cast<double>(get_y(p1)),
                            static_cast<double>(get_x(p2)), static_cast<double>(get_y(p2)),
                            static_cast<double>(get_x(p3)), static_cast<double>(get_y(p3))};
        return bezier_impl(c);
    }

    /**
     * @brief Draw a B-spline curve: clamped, with uniform knots, so it starts at the first
     *        control point and ends at the last
     * @param control_points Container of control points
     * @param degree Spline degree (default 3 for cubic), at least 1
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename Container>
    requires requires(Container c) {
        typename Container::value_type;
        requires point_like<typename Container::value_type>;
        { std::begin(c) };
        { std::end(c) };
    }
    expected<void, std::string> draw_bspline(const Container& control_points, int degree = 3) {
        take_points(control_points);
        return bspline_impl(degree);
    }

    /**
     * @brief Draw a Catmull-Rom spline (interpolating spline)
     * @param points Container of points to interpolate through
     * @param tension Tension parameter (default 0.5)
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename Container>
    requires requires(Container c) {
        typename Container::value_type;
        requires point_like<typename Container::value_type>;
        { std::begin(c) };
        { std::end(c) };
    }
    expected<void, std::string> draw_catmull_rom(const Container& points, float tension = 0.5f) {
        take_points(points);
        return catmull_rom_impl(tension);
    }

    /**
     * @brief Draw a polygon outline: solid lines between the vertices
     * @param vertices Container of vertices
     * @param close Whether to close the polygon (connect last to first vertex)
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename Container>
    requires requires(Container c) {
        typename Container::value_type;
        requires point_like<typename Container::value_type>;
        { std::begin(c) };
        { std::end(c) };
    }
    expected<void, std::string> draw_polygon(const Container& vertices, bool close = true) {
        take_points(vertices);
        return polygon_impl(close);
    }

    /**
     * @brief Fill a polygon: the pixels whose centres are inside it by the even-odd rule,
     *        and the pixels of its outline
     * @param vertices Container of vertices
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename Container>
    requires requires(Container c) {
        typename Container::value_type;
        requires point_like<typename Container::value_type>;
        { std::begin(c) };
        { std::end(c) };
    }
    expected<void, std::string> fill_polygon(const Container& vertices) {
        take_points(vertices);
        return fill_polygon_impl();
    }

    /**
     * @brief Fill the area a polygon encloses, its vertices where they are, not rounded to
     *        pixels: the pixels whose centres lie inside it by the even-odd rule
     *
     * A centre on an edge is inside where the polygon lies to the right of the edge, or below it
     * on a level edge -- a GPU's top-left rule -- so polygons that share an edge share no pixel,
     * and the square with corners (-0.5, -0.5) and (3.5, 3.5) fills the 4 x 4 pixels from
     * (0, 0). The outline is not drawn: fill_polygon() covers it. Each pixel
     * is drawn once.
     * @param vertices Container of vertices
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename Container>
    requires requires(Container c) {
        typename Container::value_type;
        requires point_like<typename Container::value_type>;
        { std::begin(c) };
        { std::end(c) };
    }
    expected<void, std::string> fill_polygon_area(const Container& vertices) {
        take_points(vertices);
        return fill_polygon_area_impl();
    }

    /**
     * @brief Draw an antialiased polygon outline
     * @param vertices Container of vertices
     * @param close Whether to close the polygon
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename Container>
    requires requires(Container c) {
        typename Container::value_type;
        requires point_like<typename Container::value_type>;
        { std::begin(c) };
        { std::end(c) };
    }
    expected<void, std::string> draw_polygon_aa(const Container& vertices, bool close = true) {
        take_points(vertices);
        return polygon_aa_impl(close);
    }

    /**
     * @brief Draw a parametric curve using a function: solid lines between its points at
     *        @p steps evenly spaced parameters
     * @param curve Function that takes parameter t and returns a point
     * @param t_start Start parameter value
     * @param t_end End parameter value
     * @param steps Number of steps to evaluate
     * @return Expected<void> - empty on success, error message on failure
     */
    template<typename CurveFunc>
    requires requires(CurveFunc f, float t) {
        { f(t) } -> point_like;
    }
    expected<void, std::string> draw_curve(CurveFunc&& curve, float t_start = 0.0f, float t_end = 1.0f,
                                           int steps = 100) {
        if (steps <= 1) {
            return make_unexpectedf("Need at least 2 steps for curve");
        }
        points_.clear();
        const float dt = (t_end - t_start) / static_cast<float>(steps - 1);
        for (int i = 0; i < steps; ++i) {
            const auto p = curve(t_start + static_cast<float>(i) * dt);
            points_.push_back(static_cast<double>(get_x(p)));
            points_.push_back(static_cast<double>(get_y(p)));
        }
        return polygon_impl(false);
    }

    /**
     * @brief Draw another renderer's surface onto this one in @p mode, each pixel read in its
     *        own format; the part of @p src_rect within the source is drawn, at @p dst_pos.
     *        A renderer may draw its own surface onto itself: the source is read before any
     *        of it is drawn over.
     *
     * Each pixel is drawn in its colour through the alpha test, the draw alpha mod, the draw
     * function and the index table, as a point of that colour would be, but in @p mode; an
     * indexed source's pixels are looked up in the table by their own indices. As in SDL's
     * blit, a pixel of the source's colour key is left out (a direct colour key matches the
     * colour bits alone), and an indexed source with this surface's palette (its colours begin
     * this palette) keeps its indices, drawn as blend_surface_indices() draws them, in any mode.
     * @param src Source surface to blend
     * @param src_rect Source rectangle (nullopt for entire surface)
     * @param dst_pos Destination position
     * @param mode Blend mode to use
     */
    template<rect_like R = rect<int>>
    expected<void, std::string> blend_surface(
        const surface_renderer& src,
        const std::optional<R>& src_rect,
        const point<int>& dst_pos,
        blend_mode mode = blend_mode::blend) {
        std::optional<rect<double>> area;
        if (src_rect.has_value()) {
            area = rect<double>{static_cast<double>(get_x(*src_rect)), static_cast<double>(get_y(*src_rect)),
                                static_cast<double>(get_width(*src_rect)),
                                static_cast<double>(get_height(*src_rect))};
        }
        return blend_surface_impl(src, area, dst_pos, mode, false);
    }

    /**
     * @brief Draw another renderer's indexed surface onto this indexed one by its indices,
     *        whatever the source's palette; the part of @p src_rect within the source is drawn,
     *        at @p dst_pos. A renderer may draw its own surface onto itself.
     *
     * A pixel of the source's colour key is left out. Then, as for blend_surface(), the alpha
     * test (by the alpha of the pixel's colour in the source's palette) and the draw function
     * (given that colour, its alpha scaled by the draw alpha mod) apply; the other pixels take
     * the index the index table gives for theirs, or theirs as it is with no table set. The
     * blend mode does not apply: indices do not mix. An index this surface's format cannot
     * hold goes by its colour's nearest palette index.
     * @return Error unless both surfaces are indexed
     */
    template<rect_like R = rect<int>>
    expected<void, std::string> blend_surface_indices(
        const surface_renderer& src,
        const std::optional<R>& src_rect,
        const point<int>& dst_pos) {
        std::optional<rect<double>> area;
        if (src_rect.has_value()) {
            area = rect<double>{static_cast<double>(get_x(*src_rect)), static_cast<double>(get_y(*src_rect)),
                                static_cast<double>(get_width(*src_rect)),
                                static_cast<double>(get_height(*src_rect))};
        }
        return blend_surface_impl(src, area, dst_pos, blend_mode::none, true);
    }

    /**
     * @brief Fill a rectangle with gradient: the corners' colours mixed by where each pixel
     *        lies between them, drawn in the draw blend mode
     * @param rect Rectangle to fill
     * @param c1 Top-left color
     * @param c2 Top-right color
     * @param c3 Bottom-right color
     * @param c4 Bottom-left color
     */
    template<rect_like R>
    expected<void, std::string> fill_rect_gradient(
        const R& rect,
        const color& c1, const color& c2,
        const color& c3, const color& c4) {
        return gradient_impl(static_cast<double>(get_x(rect)), static_cast<double>(get_y(rect)),
                             static_cast<double>(get_width(rect)), static_cast<double>(get_height(rect)), c1, c2, c3,
                             c4);
    }

private:
    // Surface management
    SDL_Surface* surface_ = nullptr;
    bool owns_surface_ = false;

    // Current drawing state
    color draw_color_{255, 255, 255, 255};
    blend_mode blend_mode_ = blend_mode::none;
    std::optional<rect<int>> clip_rect_;
    line_style line_style_ = line_style::solid();
    bool alpha_test_ = false;
    uint8_t draw_alpha_mod_ = 255;
    draw_function draw_function_;
    std::optional<uint8_t> draw_index_;
    // On the heap, so a renderer moves without copying it.
    std::unique_ptr<const index_table> draw_index_table_;

    // A container's points as x, y pairs, and what drawing keeps between calls.
    std::vector<double> points_;
    std::unique_ptr<detail::surface_scratch> scratch_;

    template<typename Container>
    void take_points(const Container& points) {
        points_.clear();
        for (const auto& p : points) {
            points_.push_back(static_cast<double>(get_x(p)));
            points_.push_back(static_cast<double>(get_y(p)));
        }
    }

    SDLPP_EXPORT detail::surface_scratch& scratch();
    // An error while a draw runs: its draw function cannot draw with the renderer, or change
    // the state the draw reads as it goes.
    [[nodiscard]] SDLPP_EXPORT expected<void, std::string> not_drawing() const;
    // The draw state, drawing in @p mode.
    [[nodiscard]] detail::draw_state state_for(blend_mode mode) const;

    SDLPP_EXPORT expected<void, std::string> set_clip_rect_impl(double x, double y, double w, double h);
    SDLPP_EXPORT expected<void, std::string> point_impl(double x, double y);
    SDLPP_EXPORT expected<void, std::string> line_impl(double x0, double y0, double x1, double y1,
                                                       const line_style& style);
    SDLPP_EXPORT expected<void, std::string> line_aa_impl(double x0, double y0, double x1, double y1);
    SDLPP_EXPORT expected<void, std::string> thick_line_impl(double x0, double y0, double x1, double y1, float width,
                                                             const line_style& style);
    SDLPP_EXPORT expected<void, std::string> rect_impl(double x, double y, double w, double h, bool fill);
    SDLPP_EXPORT expected<void, std::string> arrow_impl(double x0, double y0, double x1, double y1, float head_size,
                                                        float head_angle, float thickness);
    SDLPP_EXPORT expected<void, std::string> cross_impl(double cx, double cy, float size, float thickness);
    SDLPP_EXPORT expected<void, std::string> ellipse_impl(double cx, double cy, int rx, int ry, bool fill,
                                                          bool circle);
    SDLPP_EXPORT expected<void, std::string> ellipse_arc_impl(double cx, double cy, int rx, int ry, float start,
                                                              float end);
    SDLPP_EXPORT expected<void, std::string> bezier_impl(std::span<const double> control);
    SDLPP_EXPORT expected<void, std::string> bspline_impl(int degree);
    SDLPP_EXPORT expected<void, std::string> catmull_rom_impl(float tension);
    SDLPP_EXPORT expected<void, std::string> polygon_impl(bool close);
    SDLPP_EXPORT expected<void, std::string> fill_polygon_impl();
    SDLPP_EXPORT expected<void, std::string> fill_polygon_area_impl();
    SDLPP_EXPORT expected<void, std::string> polygon_aa_impl(bool close);
    // by_indices: blend_surface_indices(), else blend_surface().
    SDLPP_EXPORT expected<void, std::string> blend_surface_impl(const surface_renderer& src,
                                                                const std::optional<rect<double>>& src_rect,
                                                                const point<int>& dst_pos, blend_mode mode,
                                                                bool by_indices);
    SDLPP_EXPORT expected<void, std::string> gradient_impl(double x, double y, double w, double h, const color& c1,
                                                           const color& c2, const color& c3, const color& c4);
};

} // namespace sdlpp

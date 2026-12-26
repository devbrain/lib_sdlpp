//
// Created by igor on 7/14/25.
//

#pragma once

/**
 * @file renderer.hh
 * @brief Modern C++ wrapper for SDL3 renderer functionality
 * 
 * This header provides RAII-managed wrappers around SDL3's rendering system,
 * which provides hardware-accelerated 2D rendering capabilities.
 */

#include <sdlpp/core/sdl.hh>
#include <sdlpp/detail/export.hh>
#include <sdlpp/core/error.hh>
#include <sdlpp/detail/expected.hh>
#include <sdlpp/detail/pointer.hh>
#include <sdlpp/utility/geometry.hh>
#include <sdlpp/video/color.hh>
#include <sdlpp/video/blend_mode.hh>
#include <sdlpp/video/pixels.hh>
#include <sdlpp/video/window.hh>
#include <sdlpp/detail/geometry_conversion.hh>
#include <string>
#include <vector>
#include <cstdint>
#include <span>
#include <optional>
#include <array>
#include <limits>

// Euler DDA includes (with warning suppression)
#include <sdlpp/core/euler.hh>
#include <sdlpp/video/line_style.hh>
#include <sdlpp/video/vertex.hh>

// Forward declarations
namespace sdlpp {
    class texture;
    class surface;
}

namespace sdlpp {
    namespace detail {
        // SDL_RenderGeometryRaw over vertices laid out like SDL_Vertex, for either index type.
        template<typename Index>
        expected <void, std::string> render_geometry(SDL_Renderer* r, SDL_Texture* texture,
                                                    std::span <const vertex> vertices,
                                                    std::span <const Index> indices) {
            if (!r) {
                return make_unexpectedf("Invalid renderer");
            }
            if (vertices.empty() || indices.empty()) {
                return {}; // Nothing to render
            }
            if (indices.size() % 3 != 0) {
                return make_unexpectedf("Index count must be multiple of 3 for triangles");
            }
            if (vertices.size() > static_cast <std::size_t>(std::numeric_limits <int>::max()) ||
                indices.size() > static_cast <std::size_t>(std::numeric_limits <int>::max())) {
                return make_unexpectedf("Too many vertices or indices for SDL API");
            }
            for (const auto idx : indices) {
                if constexpr (std::is_signed_v <Index>) {
                    if (idx < 0) {
                        return make_unexpectedf("Index out of bounds");
                    }
                }
                if (static_cast <std::size_t>(idx) >= vertices.size()) {
                    return make_unexpectedf("Index out of bounds");
                }
            }

            const vertex* v = vertices.data();
            constexpr int stride = static_cast <int>(sizeof(vertex));
            if (!SDL_RenderGeometryRaw(r, texture,
                                       &v->position.x, stride,
                                       reinterpret_cast <const SDL_FColor*>(&v->color), stride,
                                       &v->tex_coord.x, stride,
                                       static_cast <int>(vertices.size()),
                                       indices.data(), static_cast <int>(indices.size()),
                                       static_cast <int>(sizeof(Index)))) {
                return make_unexpectedf(get_error());
            }
            return {};
        }

        // SDL_RenderGeometryRaw with no index buffer: the vertices, taken in threes, are the
        // triangles.
        inline expected <void, std::string> render_geometry_list(SDL_Renderer* r, SDL_Texture* texture,
                                                               std::span <const vertex> vertices) {
            if (!r) {
                return make_unexpectedf("Invalid renderer");
            }
            if (vertices.empty()) {
                return {}; // Nothing to render
            }
            if (vertices.size() % 3 != 0) {
                return make_unexpectedf("Vertex count must be multiple of 3 for triangles without indices");
            }
            if (vertices.size() > static_cast <std::size_t>(std::numeric_limits <int>::max())) {
                return make_unexpectedf("Too many vertices for SDL API");
            }

            const vertex* v = vertices.data();
            constexpr int stride = static_cast <int>(sizeof(vertex));
            if (!SDL_RenderGeometryRaw(r, texture,
                                       &v->position.x, stride,
                                       reinterpret_cast <const SDL_FColor*>(&v->color), stride,
                                       &v->tex_coord.x, stride,
                                       static_cast <int>(vertices.size()),
                                       nullptr, 0, 0)) {
                return make_unexpectedf(get_error());
            }
            return {};
        }
    }

    /**
     * @brief Smart pointer type for SDL_Renderer with automatic cleanup
     */
    using renderer_ptr = pointer <SDL_Renderer, SDL_DestroyRenderer>;



    /**
     * @brief Renderer driver names
     */
    namespace renderer_driver {
        constexpr const char* software = "software";
        constexpr const char* opengl = "opengl";
        constexpr const char* opengles2 = "opengles2";
        constexpr const char* metal = "metal";
        constexpr const char* vulkan = "vulkan";
        constexpr const char* direct3d11 = "direct3d11";
        constexpr const char* direct3d12 = "direct3d12";
    }

    /**
     * @brief Texture access patterns
     */
    enum class texture_access : int {
        static_access = SDL_TEXTUREACCESS_STATIC, ///< Changes rarely, not lockable
        streaming = SDL_TEXTUREACCESS_STREAMING, ///< Changes frequently, lockable
        target = SDL_TEXTUREACCESS_TARGET ///< Can be used as render target
    };

    /**
     * @brief How a logical rendering size is fitted to the current target.
     */
    enum class logical_presentation : int {
        disabled = SDL_LOGICAL_PRESENTATION_DISABLED,
        stretch = SDL_LOGICAL_PRESENTATION_STRETCH,
        letterbox = SDL_LOGICAL_PRESENTATION_LETTERBOX,
        overscan = SDL_LOGICAL_PRESENTATION_OVERSCAN,
        integer_scale = SDL_LOGICAL_PRESENTATION_INTEGER_SCALE
    };

    /**
     * @brief A target's logical rendering size and fit mode (renderer::get_logical_presentation()).
     */
    struct logical_presentation_info {
        int width = 0;
        int height = 0;
        logical_presentation mode = logical_presentation::disabled;
    };

    /**
     * @brief Texture address mode for wrapping behavior (SDL 3.4.0+)
     *
     * Controls how textures are sampled when UV coordinates exceed [0, 1].
     */
    enum class texture_address_mode : int {
        automatic = SDL_TEXTURE_ADDRESS_AUTO, ///< Wrap if coordinates leave [0, 1], else clamp (SDL's default)
        clamp = SDL_TEXTURE_ADDRESS_CLAMP,    ///< Clamp coordinates to edge
        wrap = SDL_TEXTURE_ADDRESS_WRAP       ///< Wrap coordinates (tile the texture)
    };

    /**
     * @brief RAII wrapper for SDL_Renderer
     *
     * This class provides a safe, RAII-managed interface to SDL's hardware-accelerated
     * 2D rendering functionality. The renderer is automatically destroyed when the
     * object goes out of scope.
     */
    class renderer {
        private:
            // The output pixels per window coordinate of the renderer's window.
            [[nodiscard]] expected <float, std::string> pixel_density() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                SDL_Window* w = SDL_GetRenderWindow(ptr.get());
                if (!w) {
                    return make_unexpectedf("the renderer has no window: output and window coordinates do not apply");
                }
                const float density = SDL_GetWindowPixelDensity(w);
                if (density <= 0.0f) {
                    return make_unexpectedf(get_error());
                }
                return density;
            }

            renderer_ptr ptr;
            line_style style_ = line_style::solid();

        public:
            /**
             * @brief Default constructor - creates an empty renderer
             */
            renderer() = default;

            /**
             * @brief Construct from existing SDL_Renderer pointer
             * @param r Existing SDL_Renderer pointer (takes ownership)
             */
            explicit renderer(SDL_Renderer* r)
                : ptr(r) {
            }

            /**
             * @brief Move constructor
             */
            renderer(renderer&&) = default;

            /**
             * @brief Move assignment operator
             */
            renderer& operator=(renderer&&) = default;

            // Delete copy operations - renderers are move-only
            renderer(const renderer&) = delete;
            renderer& operator=(const renderer&) = delete;

            /**
             * @brief Check if the renderer is valid
             */
            [[nodiscard]] bool is_valid() const { return ptr != nullptr; }
            [[nodiscard]] explicit operator bool() const { return is_valid(); }

            /**
             * @brief Get the underlying SDL_Renderer pointer
             */
            [[nodiscard]] SDL_Renderer* get() const { return ptr.get(); }

            /**
             * @brief Clear the entire rendering target with draw color
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> clear() {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_RenderClear(ptr.get())) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Present the backbuffer to the screen
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> present() {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_RenderPresent(ptr.get());

                return {};
            }

            /**
             * @brief Set the draw color
             * @param c Color to use for drawing operations
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_draw_color(const color& c) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_SetRenderDrawColor(ptr.get(), c.r, c.g, c.b, c.a)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get the current draw color
             * @return Expected containing color, or error message
             */
            [[nodiscard]] expected <color, std::string> get_draw_color() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                uint8_t r, g, b, a;
                if (!SDL_GetRenderDrawColor(ptr.get(), &r, &g, &b, &a)) {
                    return make_unexpectedf(get_error());
                }

                return color{r, g, b, a};
            }

            /**
             * @brief Set the draw color without quantizing floating-point channels.
             */
            expected <void, std::string> set_draw_color_float(const fcolor& c) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                if (!SDL_SetRenderDrawColorFloat(ptr.get(), c.r, c.g, c.b, c.a)) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            /**
             * @brief Get the draw color with floating-point channel precision.
             */
            [[nodiscard]] expected <fcolor, std::string> get_draw_color_float() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                fcolor c;
                if (!SDL_GetRenderDrawColorFloat(ptr.get(), &c.r, &c.g, &c.b, &c.a)) {
                    return make_unexpectedf(get_error());
                }
                return c;
            }

            /**
             * @brief Set the current line style
             * @param style Line style to use
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_line_style(const line_style& style) {
                style_ = style;
                return {};
            }

            /**
             * @brief Get the current line style
             * @return Expected containing line style, or error message
             */
            [[nodiscard]] expected <line_style, std::string> get_line_style() const {
                return style_;
            }

            /**
             * @brief Set the blend mode for drawing operations
             * @param mode Blend mode to use (defaults to none)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_draw_blend_mode(blend_mode mode = blend_mode::none) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_SetRenderDrawBlendMode(ptr.get(), static_cast <SDL_BlendMode>(mode))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get the blend mode for drawing operations
             * @return Expected containing blend mode, or error message
             */
            [[nodiscard]] expected <blend_mode, std::string> get_draw_blend_mode() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_BlendMode mode;
                if (!SDL_GetRenderDrawBlendMode(ptr.get(), &mode)) {
                    return make_unexpectedf(get_error());
                }

                return static_cast <blend_mode>(mode);
            }

            /**
             * @brief Draw a point
             * @param x X coordinate
             * @param y Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> draw_point(int x, int y) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_RenderPoint(ptr.get(), static_cast <float>(x), static_cast <float>(y))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw a point
             * @param p Point to draw
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected <void, std::string> draw_point(const P& p) {
                return draw_point(static_cast <float>(p.x), static_cast <float>(p.y));
            }

            /**
             * @brief Draw a point with floating-point precision
             * @param x X coordinate
             * @param y Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> draw_point(float x, float y) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_RenderPoint(ptr.get(), x, y)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw a point with floating-point type
             * @tparam P Point type (must satisfy point_like)
             * @param p Point to draw
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            requires std::is_floating_point_v<typename P::value_type>
            expected <void, std::string> draw_point(const P& p) {
                return draw_point(static_cast<float>(get_x(p)), static_cast<float>(get_y(p)));
            }

            /**
             * @brief Draw multiple points
             * @tparam Container Container type holding point_like elements
             * @param points Container of points to draw
             * @return Expected<void> - empty on success, error message on failure
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires point_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            expected <void, std::string> draw_points(const Container& points) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (std::begin(points) == std::end(points)) {
                    return {};
                }

                // Convert to SDL_FPoint
                std::vector <SDL_FPoint> sdl_points;
                sdl_points.reserve(static_cast<size_t>(std::distance(std::begin(points), std::end(points))));
                for (const auto& p : points) {
                    sdl_points.push_back({static_cast <float>(get_x(p)), static_cast <float>(get_y(p))});
                }

                if (sdl_points.size() > static_cast <size_t>(std::numeric_limits <int>::max())) {
                    return make_unexpectedf("Too many points for SDL API");
                }

                if (!SDL_RenderPoints(ptr.get(), sdl_points.data(),
                                      static_cast <int>(sdl_points.size()))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw a line
             * @param x1 Start X coordinate
             * @param y1 Start Y coordinate
             * @param x2 End X coordinate
             * @param y2 End Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> draw_line(int x1, int y1, int x2, int y2) {
                return draw_line(static_cast<float>(x1), static_cast<float>(y1),
                                 static_cast<float>(x2), static_cast<float>(y2));
            }

            /**
             * @brief Draw a line
             * @param start Start point
             * @param end End point
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2>
            expected <void, std::string> draw_line(const P1& start, const P2& end) {
                return draw_line(static_cast <float>(start.x), static_cast <float>(start.y),
                                 static_cast <float>(end.x), static_cast <float>(end.y));
            }

            /**
             * @brief Draw a line with floating-point precision
             * @param x1 Start X coordinate
             * @param y1 Start Y coordinate
             * @param x2 End X coordinate
             * @param y2 End Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> draw_line_solid(float x1, float y1, float x2, float y2) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_RenderLine(ptr.get(), x1, y1, x2, y2)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw a line with floating-point precision, respecting the current line style
             * @param x1 Start X coordinate
             * @param y1 Start Y coordinate
             * @param x2 End X coordinate
             * @param y2 End Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> draw_line(float x1, float y1, float x2, float y2) {
                if (style_.type == line_style_type::dashed) {
                    return draw_line_dashed(x1, y1, x2, y2, style_.dash, style_.gap, style_.offset);
                } else if (style_.type == line_style_type::dotted) {
                    return draw_line_dotted(x1, y1, x2, y2, style_.spacing, style_.offset);
                }
                return draw_line_solid(x1, y1, x2, y2);
            }

            /**
             * @brief Draw connected lines
             * @tparam Container Container type holding point_like elements
             * @param points Container of points defining the lines
             * @return Expected<void> - empty on success, error message on failure
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires point_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            expected <void, std::string> draw_lines(const Container& points) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                auto count = std::distance(std::begin(points), std::end(points));
                if (count < 2) {
                    return {};
                }

                // Convert to SDL_FPoint
                std::vector <SDL_FPoint> sdl_points;
                sdl_points.reserve(static_cast<size_t>(count));
                for (const auto& p : points) {
                    sdl_points.push_back({static_cast <float>(get_x(p)), static_cast <float>(get_y(p))});
                }

                if (sdl_points.size() > static_cast <size_t>(std::numeric_limits <int>::max())) {
                    return make_unexpectedf("Too many points for SDL API");
                }

                if (!SDL_RenderLines(ptr.get(), sdl_points.data(),
                                     static_cast <int>(sdl_points.size()))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw a rectangle outline
             * @param r Rectangle to draw
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_like R>
            expected <void, std::string> draw_rect(const R& r) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_FRect sdl_rect{
                    static_cast <float>(get_x(r)), static_cast <float>(get_y(r)),
                    static_cast <float>(get_width(r)), static_cast <float>(get_height(r))
                };

                if (!SDL_RenderRect(ptr.get(), &sdl_rect)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw a rectangle outline with floating-point type
             * @tparam R Rectangle type (must satisfy rect_like)
             * @param r Rectangle to draw
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_like R>
            requires std::is_floating_point_v<typename R::value_type>
            expected <void, std::string> draw_rect(const R& r) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_FRect sdl_rect{
                    static_cast <float>(get_x(r)), static_cast <float>(get_y(r)),
                    static_cast <float>(get_width(r)), static_cast <float>(get_height(r))
                };

                if (!SDL_RenderRect(ptr.get(), &sdl_rect)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Draw multiple rectangle outlines
             * @tparam Container Container type holding rect_like elements
             * @param rects Container of rectangles to draw
             * @return Expected<void> - empty on success, error message on failure
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires rect_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            expected <void, std::string> draw_rects(const Container& rects) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (std::begin(rects) == std::end(rects)) {
                    return {};
                }

                // Convert to SDL_FRect
                std::vector <SDL_FRect> sdl_rects;
                sdl_rects.reserve(static_cast<size_t>(std::distance(std::begin(rects), std::end(rects))));
                for (const auto& r : rects) {
                    sdl_rects.push_back({
                        static_cast <float>(r.x), static_cast <float>(r.y),
                        static_cast <float>(r.w), static_cast <float>(r.h)
                    });
                }

                if (sdl_rects.size() > static_cast <size_t>(std::numeric_limits <int>::max())) {
                    return make_unexpectedf("Too many rectangles for SDL API");
                }

                if (!SDL_RenderRects(ptr.get(), sdl_rects.data(),
                                     static_cast <int>(sdl_rects.size()))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Fill a rectangle
             * @param r Rectangle to fill
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_like R>
            expected <void, std::string> fill_rect(const R& r) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_FRect sdl_rect{
                    static_cast <float>(get_x(r)), static_cast <float>(get_y(r)),
                    static_cast <float>(get_width(r)), static_cast <float>(get_height(r))
                };

                if (!SDL_RenderFillRect(ptr.get(), &sdl_rect)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }


            /**
             * @brief Fill a rectangle with floating-point type
             * @tparam R Rectangle type (must satisfy rect_like)
             * @param r Rectangle to fill
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_like R>
            requires std::is_floating_point_v<typename R::value_type>
            expected <void, std::string> fill_rect(const R& r) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_FRect sdl_rect{
                    static_cast <float>(get_x(r)), static_cast <float>(get_y(r)),
                    static_cast <float>(get_width(r)), static_cast <float>(get_height(r))
                };

                if (!SDL_RenderFillRect(ptr.get(), &sdl_rect)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Fill multiple rectangles
             * @tparam Container Container type holding rect_like elements
             * @param rects Container of rectangles to fill
             * @return Expected<void> - empty on success, error message on failure
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires rect_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            expected <void, std::string> fill_rects(const Container& rects) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (std::begin(rects) == std::end(rects)) {
                    return {};
                }

                // Convert to SDL_FRect
                std::vector <SDL_FRect> sdl_rects;
                sdl_rects.reserve(static_cast<size_t>(std::distance(std::begin(rects), std::end(rects))));
                for (const auto& r : rects) {
                    sdl_rects.push_back({
                        static_cast <float>(r.x), static_cast <float>(r.y),
                        static_cast <float>(r.w), static_cast <float>(r.h)
                    });
                }

                if (sdl_rects.size() > static_cast <size_t>(std::numeric_limits <int>::max())) {
                    return make_unexpectedf("Too many rectangles for SDL API");
                }

                if (!SDL_RenderFillRects(ptr.get(), sdl_rects.data(),
                                         static_cast <int>(sdl_rects.size()))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Set viewport (clipping rectangle)
             * @param viewport Rectangle defining the viewport (nullopt for entire target)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_viewport(std::nullopt_t = std::nullopt) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                if (!SDL_SetRenderViewport(ptr.get(), nullptr)) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            template<rect_like R>
            expected <void, std::string> set_viewport(const R& viewport) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                SDL_Rect sdl_rect = detail::to_sdl_rect(viewport);
                if (!SDL_SetRenderViewport(ptr.get(), &sdl_rect)) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            template<rect_like R>
            expected <void, std::string> set_viewport(const std::optional <R>& viewport) {
                if (viewport) {
                    return set_viewport(*viewport);
                }
                return set_viewport(std::nullopt);
            }

            /**
             * @brief Get current viewport
             * @tparam R Rectangle type to return (defaults to built-in rect if available)
             * @return Expected containing viewport rectangle, or error message
             */
            template<rect_like R = 
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                rect_i
#else
                void
#endif
            >
            expected <R, std::string> get_viewport() const
                requires (!std::is_void_v<R>) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_Rect viewport;
                if (!SDL_GetRenderViewport(ptr.get(), &viewport)) {
                    return make_unexpectedf(get_error());
                }

                return R{viewport.x, viewport.y, viewport.w, viewport.h};
            }

            /**
             * @brief Set clipping rectangle
             * @param clip Rectangle defining the clipping area (nullopt to disable)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_clip_rect(std::nullopt_t = std::nullopt) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                if (!SDL_SetRenderClipRect(ptr.get(), nullptr)) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            template<rect_like R>
            expected <void, std::string> set_clip_rect(const R& clip) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                SDL_Rect sdl_rect = detail::to_sdl_rect(clip);
                if (!SDL_SetRenderClipRect(ptr.get(), &sdl_rect)) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            template<rect_like R>
            expected <void, std::string> set_clip_rect(const std::optional <R>& clip) {
                if (clip) {
                    return set_clip_rect(*clip);
                }
                return set_clip_rect(std::nullopt);
            }

            /**
             * @brief Get current clipping rectangle
             * @tparam R Rectangle type to return (defaults to built-in rect if available)
             * @return Expected containing clipping rectangle (nullopt if disabled), or error message
             */
            template<rect_like R = 
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                rect_i
#else
                void
#endif
            >
            expected <std::optional <R>, std::string> get_clip_rect() const
                requires (!std::is_void_v<R>) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_Rect clip;
                if (!SDL_GetRenderClipRect(ptr.get(), &clip)) {
                    return make_unexpectedf(get_error());
                }

                // Check if clipping is enabled (SDL returns non-zero rect)
                if (clip.w == 0 || clip.h == 0) {
                    return std::nullopt;
                }

                return R{clip.x, clip.y, clip.w, clip.h};
            }

            /**
             * @brief Check if clipping is enabled
             * @return true if clipping is enabled
             */
            [[nodiscard]] bool is_clip_enabled() const {
                return ptr && SDL_RenderClipEnabled(ptr.get());
            }

            /**
             * @brief Set the logical rendering size and fit mode for the current target.
             *
             * Each texture target and the window retain their own presentation settings.
             */
            expected <void, std::string> set_logical_presentation(
                int width, int height, logical_presentation mode) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                if (!SDL_SetRenderLogicalPresentation(ptr.get(), width, height,
                        static_cast <SDL_RendererLogicalPresentation>(mode))) {
                    return make_unexpectedf(get_error());
                }
                return {};
            }

            /**
             * @brief Get the logical rendering size and fit mode of the current target.
             * @return Expected containing the size and mode (mode is disabled when none is set),
             *         or error message
             */
            [[nodiscard]] expected <logical_presentation_info, std::string> get_logical_presentation() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                logical_presentation_info info;
                SDL_RendererLogicalPresentation mode = SDL_LOGICAL_PRESENTATION_DISABLED;
                if (!SDL_GetRenderLogicalPresentation(ptr.get(), &info.width, &info.height, &mode)) {
                    return make_unexpectedf(get_error());
                }
                info.mode = static_cast <logical_presentation>(mode);
                return info;
            }

            /**
             * @brief Map a point in window coordinates to render coordinates.
             *
             * Uses the window's view whatever target is current: its pixel density, logical
             * presentation, scale and viewport. The inverse of coordinates_to_window().
             * @tparam P Point type (must satisfy point_like)
             * @return Expected containing the point in render coordinates, or error message
             */
            template<point_like P>
            [[nodiscard]] expected <P, std::string> coordinates_from_window(const P& window_point) const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                float x = 0.0f;
                float y = 0.0f;
                if (!SDL_RenderCoordinatesFromWindow(ptr.get(), static_cast <float>(window_point.x),
                                                     static_cast <float>(window_point.y), &x, &y)) {
                    return make_unexpectedf(get_error());
                }
                return P{static_cast <typename P::value_type>(x), static_cast <typename P::value_type>(y)};
            }

            /**
             * @brief Map a point in render coordinates to window coordinates.
             *
             * The inverse of coordinates_from_window(), using the same window view.
             * @tparam P Point type (must satisfy point_like)
             * @return Expected containing the point in window coordinates, or error message
             */
            template<point_like P>
            [[nodiscard]] expected <P, std::string> coordinates_to_window(const P& render_point) const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                float x = 0.0f;
                float y = 0.0f;
                if (!SDL_RenderCoordinatesToWindow(ptr.get(), static_cast <float>(render_point.x),
                                                   static_cast <float>(render_point.y), &x, &y)) {
                    return make_unexpectedf(get_error());
                }
                return P{static_cast <typename P::value_type>(x), static_cast <typename P::value_type>(y)};
            }

            // ---- typed coordinate conversions (coordinate_spaces.hh) ------------------------

            /**
             * @brief A window position in render coordinates (SDL_RenderCoordinatesFromWindow).
             *
             * Uses the window's view whatever target is current: its pixel density, logical
             * presentation, scale and viewport.
             */
            [[nodiscard]] expected <render_pos, std::string> to_render(const window_pos& p) const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                render_pos r;
                if (!SDL_RenderCoordinatesFromWindow(ptr.get(), p.x, p.y, &r.x, &r.y)) {
                    return make_unexpectedf(get_error());
                }
                return r;
            }

            /**
             * @brief A window displacement in render coordinates: the scale only, without the
             *        letterbox or viewport offset a position gets.
             *
             * Relative mouse motion converted as a position would gain that offset.
             */
            [[nodiscard]] expected <render_delta, std::string> to_render(const window_delta& d) const {
                const auto from = to_render(window_pos{});
                if (!from) {
                    return make_unexpectedf(from.error());
                }
                const auto to = to_render(window_pos{d.x, d.y});
                if (!to) {
                    return make_unexpectedf(to.error());
                }
                return *to - *from;
            }

            /// @brief A render position in window coordinates (SDL_RenderCoordinatesToWindow).
            ///        The inverse of to_render(const window_pos&).
            [[nodiscard]] expected <window_pos, std::string> to_window(const render_pos& p) const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                window_pos w;
                if (!SDL_RenderCoordinatesToWindow(ptr.get(), p.x, p.y, &w.x, &w.y)) {
                    return make_unexpectedf(get_error());
                }
                return w;
            }

            /// @brief A render displacement in window coordinates: the scale only. The inverse
            ///        of to_render(const window_delta&).
            [[nodiscard]] expected <window_delta, std::string> to_window(const render_delta& d) const {
                const auto from = to_window(render_pos{});
                if (!from) {
                    return make_unexpectedf(from.error());
                }
                const auto to = to_window(render_pos{d.x, d.y});
                if (!to) {
                    return make_unexpectedf(to.error());
                }
                return *to - *from;
            }

            /**
             * @brief A position in the window's real output pixels (output_pos, read-back
             *        pixels) in render coordinates.
             *
             * Output pixels are window coordinates times the window's pixel density, so this
             * divides by it and maps the result as to_render(const window_pos&) does. Takes int
             * or float positions. Fails if the renderer draws to a surface, not a window.
             */
            [[nodiscard]] expected <render_pos, std::string> to_render(const pos <output_space, float>& p) const {
                const auto density = pixel_density();
                if (!density) {
                    return make_unexpectedf(density.error());
                }
                return to_render(window_pos{p.x / *density, p.y / *density});
            }

            /// @brief A render position in the window's real output pixels. The inverse of
            ///        to_render(const pos<output_space, float>&).
            [[nodiscard]] expected <pos <output_space, float>, std::string> to_output(const render_pos& p) const {
                const auto density = pixel_density();
                if (!density) {
                    return make_unexpectedf(density.error());
                }
                const auto w = to_window(p);
                if (!w) {
                    return make_unexpectedf(w.error());
                }
                return pos <output_space, float>{w->x * *density, w->y * *density};
            }

            /**
             * @brief Where the logical presentation puts the render space in the real output
             *        (SDL_GetRenderLogicalPresentationRect): the letterboxed picture, in output
             *        pixels. Without logical presentation, the whole output.
             */
            [[nodiscard]] expected <area <output_space, float>, std::string> get_logical_presentation_rect() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                SDL_FRect r{};
                if (!SDL_GetRenderLogicalPresentationRect(ptr.get(), &r)) {
                    return make_unexpectedf(get_error());
                }
                return area <output_space, float>{r.x, r.y, r.w, r.h};
            }

            /**
             * @brief Get renderer properties
             * @return Expected containing properties ID, or error message
             */
            [[nodiscard]] expected <SDL_PropertiesID, std::string> get_properties() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_PropertiesID props = SDL_GetRendererProperties(ptr.get());
                if (!props) {
                    return make_unexpectedf(get_error());
                }

                return props;
            }

            /**
             * @brief Get the largest texture width and height the renderer supports
             *        (SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER).
             * @return Expected containing the size in pixels (0 if the driver does not report one),
             *         or error message
             */
            [[nodiscard]] expected <int, std::string> get_max_texture_size() const {
                auto props = get_properties();
                if (!props) {
                    return make_unexpectedf(props.error());
                }
                const Sint64 size = SDL_GetNumberProperty(*props, SDL_PROP_RENDERER_MAX_TEXTURE_SIZE_NUMBER, 0);
                if (size <= 0 || size > std::numeric_limits <int>::max()) {
                    return 0;
                }
                return static_cast <int>(size);
            }

            /**
             * @brief The pixel formats this renderer holds textures in itself
             *        (SDL_PROP_RENDERER_TEXTURE_FORMATS_POINTER), the one it prefers first.
             *
             * A texture of another format is converted on the CPU: an indexed texture on a
             * renderer without INDEX8 here is converted again whenever its palette changes.
             * @return Expected containing the formats, or error message
             */
            [[nodiscard]] expected <std::vector <pixel_format_enum>, std::string> get_texture_formats() const {
                auto props = get_properties();
                if (!props) {
                    return make_unexpectedf(props.error());
                }
                const auto* entry = static_cast <const SDL_PixelFormat*>(
                    SDL_GetPointerProperty(*props, SDL_PROP_RENDERER_TEXTURE_FORMATS_POINTER, nullptr));
                std::vector <pixel_format_enum> formats;
                for (; entry != nullptr && *entry != SDL_PIXELFORMAT_UNKNOWN; ++entry) {
                    formats.push_back(static_cast <pixel_format_enum>(*entry));
                }
                return formats;
            }

            /**
             * @brief Whether the renderer can repeat (texture_address_mode::wrap) a texture whose
             *        width or height is not a power of two (SDL_PROP_RENDERER_TEXTURE_WRAPPING_BOOLEAN).
             *
             * Where it cannot, SDL clamps such a texture's coordinates instead of wrapping them, along
             * each axis whose size is not a power of two, without an error.
             * @return Expected containing the answer, or error message
             */
            [[nodiscard]] expected <bool, std::string> can_wrap_npot_textures() const {
                auto props = get_properties();
                if (!props) {
                    return make_unexpectedf(props.error());
                }
                return SDL_GetBooleanProperty(*props, SDL_PROP_RENDERER_TEXTURE_WRAPPING_BOOLEAN, false);
            }

            /**
             * @brief Read the current target's pixels back to the CPU.
             *
             * Reads the window between drawing and present (its contents are undefined after
             * present), or the bound target texture. Slow: it stalls the GPU.
             * @return Expected containing a new surface, or error message
             */
            [[nodiscard]] SDLPP_EXPORT expected <surface, std::string> read_pixels() const;

            /**
             * @brief Set render scale
             * @param scale_x X axis scale factor
             * @param scale_y Y axis scale factor
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_scale(float scale_x, float scale_y) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_SetRenderScale(ptr.get(), scale_x, scale_y)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get render scale
             * @tparam P Point type to return (defaults to built-in fpoint if available)
             * @return Expected containing scale factors as point, or error message
             */
            template<point_like P = 
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                point_f
#else
                void
#endif
            >
            expected <P, std::string> get_scale() const
                requires (!std::is_void_v<P>) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                float scale_x, scale_y;
                if (!SDL_GetRenderScale(ptr.get(), &scale_x, &scale_y)) {
                    return make_unexpectedf(get_error());
                }

                return P{static_cast<typename P::value_type>(scale_x), static_cast<typename P::value_type>(scale_y)};
            }

            /**
             * @brief Get output size of the renderer
             * @tparam S Size type to return (defaults to built-in size if available)
             * @return Expected containing size, or error message
             */
            template<size_like S = 
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                size_i
#else
                void
#endif
            >
            expected <S, std::string> get_output_size() const
                requires (!std::is_void_v<S>) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                int w, h;
                if (!SDL_GetRenderOutputSize(ptr.get(), &w, &h)) {
                    return make_unexpectedf(get_error());
                }

                return S{w, h};
            }

            /**
             * @brief Get the current output size (SDL_GetCurrentRenderOutputSize)
             *
             * The size of what is drawn into now: the bound target, or the window. Under a
             * logical presentation it is the presentation rect's size, which is smaller than
             * the target when the presentation leaves letterbox bars; get_target_size() is the
             * whole target.
             * @tparam S Size type to return (defaults to built-in size if available)
             * @return Expected containing size, or error message
             */
            template<size_like S = 
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                size_i
#else
                void
#endif
            >
            expected <S, std::string> get_current_output_size() const
                requires (!std::is_void_v<S>) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                int w, h;
                if (!SDL_GetCurrentRenderOutputSize(ptr.get(), &w, &h)) {
                    return make_unexpectedf(get_error());
                }

                return S{w, h};
            }

            /**
             * @brief Get the whole size of the current render target, in pixels
             *
             * The bound texture's size, or the window's output size (SDL_GetRenderOutputSize)
             * when nothing is bound. Unlike get_current_output_size(), a logical presentation
             * does not change it: letterbox bars are included.
             * @tparam S Size type to return (defaults to built-in size if available)
             * @return Expected containing size, or error message
             */
            template<size_like S =
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                size_i
#else
                void
#endif
            >
            expected <S, std::string> get_target_size() const
                requires (!std::is_void_v<S>) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_Texture* target = SDL_GetRenderTarget(ptr.get());
                if (!target) {
                    return get_output_size <S>();
                }
                float w = 0.0f;
                float h = 0.0f;
                if (!SDL_GetTextureSize(target, &w, &h)) {
                    return make_unexpectedf(get_error());
                }

                return S{static_cast <int>(w), static_cast <int>(h)};
            }

            /**
             * @brief Set VSync mode
             * @param vsync 0 to disable, 1 to enable, -1 for adaptive vsync
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_vsync(int vsync) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_SetRenderVSync(ptr.get(), vsync)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get VSync mode
             * @return Expected containing vsync mode, or error message
             */
            expected <int, std::string> get_vsync() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                int vsync;
                if (!SDL_GetRenderVSync(ptr.get(), &vsync)) {
                    return make_unexpectedf(get_error());
                }

                return vsync;
            }

            /**
             * @brief Flush any pending rendering commands
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> flush() {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_FlushRenderer(ptr.get())) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            // Texture-related methods (defined in texture.hh after texture class)

            /**
             * @brief Copy texture to rendering target
             * @tparam R Rectangle type (must satisfy rect_like)
             * @param texture Texture to copy
             * @param src_rect Source rectangle (nullopt for entire texture)
             * @param dst_rect Destination rectangle (nullopt for entire target)
             * @return Expected<void> - empty on success, error message on failure
             */
            /**
             * @brief Copy entire texture to entire rendering target
             * @param texture Texture to copy
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> copy(const texture& texture);

            /**
             * @brief Copy texture to rendering target
             * @tparam R1 Source rectangle parameter (rect_like, optional<rect_like>, or nullopt)
             * @tparam R2 Destination rectangle parameter (rect_like, optional<rect_like>, or nullopt)
             * @param texture Texture to copy
             * @param src_rect Source rectangle (nullopt for entire texture)
             * @param dst_rect Destination rectangle (nullopt for entire target)
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_param R1, rect_param R2 = std::nullopt_t>
            expected <void, std::string> copy(
                const texture& texture,
                const R1& src_rect,
                const R2& dst_rect = std::nullopt);

            /**
             * @brief Copy texture with rotation and flipping
             * @param texture Texture to copy
             * @param src_rect Source rectangle (nullopt for entire texture)
             * @param dst_rect Destination rectangle (nullopt for entire target)
             * @param angle Rotation angle in degrees
             * @param center Rotation center (nullopt for dst_rect center)
             * @param flip Flip mode
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_param R1 = std::nullopt_t, rect_param R2 = std::nullopt_t, point_param P = std::nullopt_t>
            expected <void, std::string> copy_ex(
                const texture& texture,
                const R1& src_rect,
                const R2& dst_rect,
                double angle,
                const P& center = std::nullopt,
                flip_mode flip = flip_mode::none);

            /**
             * @brief Copy texture with rotation using euler angles (radians)
             */
            template<rect_param R1 = std::nullopt_t, rect_param R2 = std::nullopt_t, point_param P = std::nullopt_t>
            expected <void, std::string> copy_ex(
                const texture& texture,
                const R1& src_rect,
                const R2& dst_rect,
                euler::radian<double> angle,
                const P& center = std::nullopt,
                flip_mode flip = flip_mode::none) {
                return copy_ex(texture, src_rect, dst_rect, euler::to_degrees(angle), center, flip);
            }

            /**
             * @brief Copy texture with rotation using euler angles (degrees)
             */
            template<rect_param R1 = std::nullopt_t, rect_param R2 = std::nullopt_t, point_param P = std::nullopt_t>
            expected <void, std::string> copy_ex(
                const texture& texture,
                const R1& src_rect,
                const R2& dst_rect,
                euler::degree<double> angle,
                const P& center = std::nullopt,
                flip_mode flip = flip_mode::none) {
                return copy_ex(texture, src_rect, dst_rect, angle.value(), center, flip);
            }

            /**
             * @brief Whether a texture is bound with set_target(): false while the renderer draws
             *        into its default target, its window (a software renderer's surface).
             *
             * False for an invalid renderer. Use @ref target_guard to save and restore the target.
             */
            [[nodiscard]] bool has_texture_target() const {
                return ptr && SDL_GetRenderTarget(ptr.get()) != nullptr;
            }

            /**
             * @brief Whether @p target is what the renderer draws into: true right after
             *        set_target(target).
             *
             * An empty texture stands for the default target, as it does in set_target(). False for
             * an invalid renderer.
             */
            [[nodiscard]] bool is_target(const texture& target) const;

            /**
             * @brief Set render target
             * @param target Target texture (empty texture for default target)
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_target(const texture& target);

            /**
             * @brief Render texture using 9-grid tiled scaling (SDL 3.4.0+)
             *
             * Uses 9-slice scaling for UI elements where corners remain unscaled.
             *
             * @param texture Texture to render
             * @param src_rect Source rectangle (nullopt for entire texture)
             * @param left_width Width of left border
             * @param right_width Width of right border
             * @param top_height Height of top border
             * @param bottom_height Height of bottom border
             * @param scale Scale factor for center stretched area
             * @param dst_rect Destination rectangle
             * @param tile_scale Scale factor for tiling (1.0 = original size)
             * @return Expected<void> - empty on success, error message on failure
             */
            template<rect_param R1 = std::nullopt_t, rect_like R2 = 
#ifdef SDLPP_HAS_BUILTIN_GEOMETRY
                rect_f
#else
                void
#endif
            >
            expected<void, std::string> copy_9grid_tiled(
                const texture& texture,
                const R1& src_rect,
                float left_width, float right_width,
                float top_height, float bottom_height,
                float scale,
                const R2& dst_rect,
                float tile_scale = 1.0f);

            /**
             * @brief Set texture address mode for geometry rendering (SDL 3.4.0+)
             *
             * Controls how textures are sampled when UV coordinates exceed [0, 1]
             * in SDL_RenderGeometry calls. Wrap mode tiles the texture.
             *
             * @param mode Address mode to use for both U and V axes
             * @return Expected<void> - empty on success, error message on failure
             */
            expected<void, std::string> set_texture_address_mode(texture_address_mode mode) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_SetRenderTextureAddressMode(
                    ptr.get(),
                    static_cast<SDL_TextureAddressMode>(mode),
                    static_cast<SDL_TextureAddressMode>(mode))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Set texture address mode with different U and V modes (SDL 3.4.0+)
             *
             * @param mode_u Address mode for U (horizontal) axis
             * @param mode_v Address mode for V (vertical) axis
             * @return Expected<void> - empty on success, error message on failure
             */
            expected<void, std::string> set_texture_address_mode(
                texture_address_mode mode_u,
                texture_address_mode mode_v) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                if (!SDL_SetRenderTextureAddressMode(
                    ptr.get(),
                    static_cast<SDL_TextureAddressMode>(mode_u),
                    static_cast<SDL_TextureAddressMode>(mode_v))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Get texture address mode (SDL 3.4.0+)
             *
             * @return Expected containing pair of (mode_u, mode_v), or error message
             */
            [[nodiscard]] expected<std::pair<texture_address_mode, texture_address_mode>, std::string>
            get_texture_address_mode() const {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }

                SDL_TextureAddressMode mode_u, mode_v;
                if (!SDL_GetRenderTextureAddressMode(ptr.get(), &mode_u, &mode_v)) {
                    return make_unexpectedf(get_error());
                }

                return std::make_pair(
                    static_cast<texture_address_mode>(mode_u),
                    static_cast<texture_address_mode>(mode_v));
            }

            // Geometry rendering methods

            /**
             * @brief Render textured triangles (SDL_RenderGeometryRaw)
             * @param texture The texture the triangles show; each vertex's tex_coord picks its point
             * @param vertices The triangles' corners
             * @param indices Three per triangle, into @p vertices
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> render_geometry(
                const texture& texture,
                std::span <const vertex> vertices,
                std::span <const int> indices);

            /**
             * @brief Render textured triangles with 16-bit indices
             *
             * The same as the `int` overload, for vertex/index buffers produced by tools that emit 16-bit
             * indices (e.g. immediate-mode GUI libraries), without copying them into an `int` buffer.
             */
            expected <void, std::string> render_geometry(
                const texture& texture,
                std::span <const vertex> vertices,
                std::span <const std::uint16_t> indices);

            /**
             * @brief Render triangles without a texture, in the vertices' colours
             * @param vertices The triangles' corners
             * @param indices Three per triangle, into @p vertices
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> render_geometry(
                std::span <const vertex> vertices,
                std::span <const int> indices) {
                return detail::render_geometry(ptr.get(), nullptr, vertices, indices);
            }

            /// @brief Render triangles without a texture, with 16-bit indices.
            expected <void, std::string> render_geometry(
                std::span <const vertex> vertices,
                std::span <const std::uint16_t> indices) {
                return detail::render_geometry(ptr.get(), nullptr, vertices, indices);
            }

            /**
             * @brief Render textured triangles without an index buffer: the vertices, taken in
             *        threes, are the triangles (SDL_RenderGeometryRaw with no indices)
             * @param texture The texture the triangles show; each vertex's tex_coord picks its point
             * @param vertices Three per triangle; none renders nothing
             * @return Expected<void> - empty on success, error message on failure (a vertex count
             *         that is not a multiple of three)
             */
            expected <void, std::string> render_geometry(
                const texture& texture,
                std::span <const vertex> vertices);

            /**
             * @brief Render triangles without a texture or an index buffer, in the vertices'
             *        colours: the vertices, taken in threes, are the triangles
             * @param vertices Three per triangle; none renders nothing
             * @return Expected<void> - empty on success, error message on failure (a vertex count
             *         that is not a multiple of three)
             */
            expected <void, std::string> render_geometry(std::span <const vertex> vertices) {
                return detail::render_geometry_list(ptr.get(), nullptr, vertices);
            }

            /**
             * @brief Render a single textured triangle
             * @param texture The texture the triangle shows
             * @param v0 First vertex
             * @param v1 Second vertex
             * @param v2 Third vertex
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> render_triangle(
                const texture& texture,
                const vertex& v0,
                const vertex& v1,
                const vertex& v2) {
                const std::array <vertex, 3> vertices = {v0, v1, v2};
                constexpr std::array <int, 3> indices = {0, 1, 2};

                return render_geometry(texture, vertices, indices);
            }

            /**
             * @brief Render a single triangle without a texture, in the vertices' colours
             * @param v0 First vertex
             * @param v1 Second vertex
             * @param v2 Third vertex
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> render_triangle(
                const vertex& v0,
                const vertex& v1,
                const vertex& v2) {
                const std::array <vertex, 3> vertices = {v0, v1, v2};
                constexpr std::array <int, 3> indices = {0, 1, 2};

                return render_geometry(vertices, indices);
            }

            /**
             * @brief Helper to create a vertex from any point type and an 8-bit colour
             * @param p Position, in render coordinates
             * @param c Color
             * @param tex_coord Texture coordinate (default 0,0)
             * @return The vertex
             */
            template<point_like P>
            static constexpr vertex make_vertex(const P& p, const color& c, const uv_pos& tex_coord = {}) {
                return vertex{
                    render_pos{static_cast <float>(get_x(p)), static_cast <float>(get_y(p))},
                    fcolor{
                        static_cast <float>(c.r) / 255.0f,
                        static_cast <float>(c.g) / 255.0f,
                        static_cast <float>(c.b) / 255.0f,
                        static_cast <float>(c.a) / 255.0f
                    },
                    tex_coord
                };
            }

            /**
             * @brief Render a triangle from geometry types
             * @tparam T Triangle type (must satisfy triangle_like)
             * @param tri Triangle to render
             * @param c Color for all vertices
             * @return Expected<void> - empty on success, error message on failure
             */
            template<triangle_like T>
            expected <void, std::string> render_triangle(
                const T& tri,
                const color& c) {
                auto v0 = make_vertex(tri.a, c);
                auto v1 = make_vertex(tri.b, c);
                auto v2 = make_vertex(tri.c, c);

                return render_triangle(v0, v1, v2);
            }

            /**
             * @brief Render a textured triangle from geometry types
             * @tparam T Triangle type for vertices (must satisfy triangle_like)
             * @param texture Texture to use
             * @param tri Triangle to render
             * @param c Color modulation for all vertices
             * @param tex_coords Texture coordinates of the triangle's corners, in order
             * @return Expected<void> - empty on success, error message on failure
             */
            template<triangle_like T>
            expected <void, std::string> render_textured_triangle(
                const texture& texture,
                const T& tri,
                const color& c,
                const std::array <uv_pos, 3>& tex_coords) {
                auto v0 = make_vertex(tri.a, c, tex_coords[0]);
                auto v1 = make_vertex(tri.b, c, tex_coords[1]);
                auto v2 = make_vertex(tri.c, c, tex_coords[2]);

                return render_triangle(texture, v0, v1, v2);
            }

            // Static factory methods

            /**
             * @brief Create a renderer for a window
             * @param window Window to create renderer for
             * @param driver_name Name of rendering driver (nullptr for best available)
             * @return Expected containing new renderer, or error message
             */
            static expected <renderer, std::string> create(const window& window,
                                                           const char* driver_name = nullptr) {
                if (!window) {
                    return make_unexpectedf("Invalid window");
                }

                SDL_Renderer* r = SDL_CreateRenderer(window.get(), driver_name);
                if (!r) {
                    return make_unexpectedf(get_error());
                }

                return renderer(r);
            }

            /**
             * @brief Create a renderer for a window (SDL_Window overload for compatibility)
             * @param window SDL_Window pointer
             * @param driver_name Name of rendering driver (nullptr for best available)
             * @return Expected containing new renderer, or error message
             */
            static expected <renderer, std::string> create(SDL_Window* window,
                                                           const char* driver_name = nullptr) {
                if (!window) {
                    return make_unexpectedf("Invalid window");
                }

                SDL_Renderer* r = SDL_CreateRenderer(window, driver_name);
                if (!r) {
                    return make_unexpectedf(get_error());
                }

                return renderer(r);
            }

            /**
             * @brief Create a software renderer for a surface
             * @param surface Surface to render to
             * @return Expected containing new renderer, or error message
             */
            static expected <renderer, std::string> create_software(SDL_Surface* surface) {
                if (!surface) {
                    return make_unexpectedf("Invalid surface");
                }

                SDL_Renderer* r = SDL_CreateSoftwareRenderer(surface);
                if (!r) {
                    return make_unexpectedf(get_error());
                }

                return renderer(r);
            }

            // ===== DDA-based Drawing Methods =====

            /**
             * @brief Draw an antialiased line using DDA algorithms
             * @param x1 Starting X coordinate
             * @param y1 Starting Y coordinate  
             * @param x2 Ending X coordinate
             * @param y2 Ending Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             * @note Uses Wu's or Gupta-Sproull algorithm for smooth antialiasing
             */
            SDLPP_EXPORT expected<void, std::string> draw_line_aa(float x1, float y1, float x2, float y2);

            /**
             * @brief Draw an antialiased line using DDA algorithms
             * @param start Starting point
             * @param end Ending point
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2>
            expected<void, std::string> draw_line_aa(const P1& start, const P2& end) {
                return draw_line_aa(static_cast<float>(get_x(start)), 
                                  static_cast<float>(get_y(start)), 
                                  static_cast<float>(get_x(end)), 
                                  static_cast<float>(get_y(end)));
            }

            /**
             * @brief Draw a thick line with specified width
             * @param x1 Starting X coordinate
             * @param y1 Starting Y coordinate
             * @param x2 Ending X coordinate
             * @param y2 Ending Y coordinate
             * @param width Line width in pixels
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_line_thick(float x1, float y1, float x2, float y2, float width);
            SDLPP_EXPORT expected<void, std::string> draw_line_thick_solid(float x1, float y1, float x2, float y2, float width);

            /**
             * @brief Draw a thick line with specified width
             * @param start Starting point
             * @param end Ending point
             * @param width Line width in pixels
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2>
            expected<void, std::string> draw_line_thick(const P1& start, const P2& end, float width) {
                return draw_line_thick(static_cast<float>(get_x(start)), 
                                     static_cast<float>(get_y(start)), 
                                     static_cast<float>(get_x(end)), 
                                     static_cast<float>(get_y(end)), 
                                     width);
            }

            /**
             * @brief Draw a dashed line: dashes of @p dash pixels and gaps of @p gap, laid
             *        from the outer edge of its first pixel to the outer edge of its last,
             *        so along a row or a column a dash lights @p dash pixels and a gap leaves
             *        @p gap dark. A dash under a pixel long lights none.
             * @param x1 Starting X coordinate
             * @param y1 Starting Y coordinate
             * @param x2 Ending X coordinate
             * @param y2 Ending Y coordinate
             * @param dash Length of solid dash in pixels
             * @param gap Length of gap in pixels; when @p dash + @p gap is under one pixel, or a
             *            length is not finite, the line is drawn solid
             * @param offset How far into the pattern the line starts, in pixels (line_style::offset)
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_line_dashed(float x1, float y1, float x2, float y2, float dash, float gap,
                                                                      float offset = 0.0f);

            /**
             * @brief Draw a dashed line: dashes of @p dash pixels and gaps of @p gap, laid
             *        from the outer edge of its first pixel to the outer edge of its last,
             *        so along a row or a column a dash lights @p dash pixels and a gap leaves
             *        @p gap dark. A dash under a pixel long lights none.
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
                return draw_line_dashed(static_cast<float>(get_x(start)), 
                                        static_cast<float>(get_y(start)), 
                                        static_cast<float>(get_x(end)), 
                                        static_cast<float>(get_y(end)), 
                                        dash, gap, offset);
            }

            /**
             * @brief Draw a dotted line
             * @param x1 Starting X coordinate
             * @param y1 Starting Y coordinate
             * @param x2 Ending X coordinate
             * @param y2 Ending Y coordinate
             * @param spacing Space between dots in pixels; under one pixel, or not finite, the line
             *                is drawn solid
             * @param offset How far into the pattern the line starts, in pixels (line_style::offset)
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_line_dotted(float x1, float y1, float x2, float y2, float spacing,
                                                                      float offset = 0.0f);

            /**
             * @brief Draw a dotted line
             * @param start Starting point
             * @param end Ending point
             * @param spacing Space between dots in pixels; under one pixel, or not finite, the line
             *                is drawn solid
             * @param offset How far into the pattern the line starts, in pixels (line_style::offset)
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2>
            expected<void, std::string> draw_line_dotted(const P1& start, const P2& end, float spacing,
                                                         float offset = 0.0f) {
                return draw_line_dotted(static_cast<float>(get_x(start)), 
                                        static_cast<float>(get_y(start)), 
                                        static_cast<float>(get_x(end)), 
                                        static_cast<float>(get_y(end)), 
                                        spacing, offset);
            }

            /**
             * @brief Draw an arrow using lines
             * @param x1 Starting X coordinate
             * @param y1 Starting Y coordinate
             * @param x2 Ending X coordinate
             * @param y2 Ending Y coordinate
             * @param head_size Arrow head length in pixels
             * @param head_angle Arrow head wing angle in degrees
             * @param thickness Line thickness in pixels
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_arrow(float x1, float y1, float x2, float y2, float head_size = 10.0f, float head_angle = 30.0f, float thickness = 1.0f);

            /**
             * @brief Draw an arrow using lines
             * @param start Starting point
             * @param end Ending point
             * @param head_size Arrow head length in pixels
             * @param head_angle Arrow head wing angle in degrees
             * @param thickness Line thickness in pixels
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2>
            expected<void, std::string> draw_arrow(const P1& start, const P2& end, float head_size = 10.0f, float head_angle = 30.0f, float thickness = 1.0f) {
                return draw_arrow(static_cast<float>(get_x(start)), 
                                  static_cast<float>(get_y(start)), 
                                  static_cast<float>(get_x(end)), 
                                  static_cast<float>(get_y(end)), 
                                  head_size, head_angle, thickness);
            }

            /**
             * @brief Draw a cross shape (X marker)
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param size Extent of cross in pixels
             * @param thickness Line thickness in pixels
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_cross(float x, float y, float size = 5.0f, float thickness = 1.0f);

            /**
             * @brief Draw a cross shape (X marker)
             * @param center Center point
             * @param size Extent of cross in pixels
             * @param thickness Line thickness in pixels
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> draw_cross(const P& center, float size = 5.0f, float thickness = 1.0f) {
                return draw_cross(static_cast<float>(get_x(center)), 
                                  static_cast<float>(get_y(center)), 
                                  size, thickness);
            }

            /**
             * @brief Draw a circle outline using DDA algorithm
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param radius Circle radius
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_circle(int x, int y, int radius);

            /**
             * @brief Draw a circle outline using DDA algorithm
             * @param center Circle center point
             * @param radius Circle radius
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> draw_circle(const P& center, int radius) {
                return draw_circle(static_cast<int>(get_x(center)), 
                                 static_cast<int>(get_y(center)), 
                                 radius);
            }

            /**
             * @brief Draw a filled circle using DDA algorithm
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param radius Circle radius
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> fill_circle(int x, int y, int radius);

            /**
             * @brief Draw a filled circle using DDA algorithm
             * @param center Circle center point
             * @param radius Circle radius
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> fill_circle(const P& center, int radius) {
                return fill_circle(static_cast<int>(get_x(center)), 
                                 static_cast<int>(get_y(center)), 
                                 radius);
            }

            /**
             * @brief Draw an ellipse outline using DDA algorithm
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_ellipse(int x, int y, int rx, int ry);

            /**
             * @brief Draw an ellipse outline using DDA algorithm
             * @param center Ellipse center point
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> draw_ellipse(const P& center, int rx, int ry) {
                return draw_ellipse(static_cast<int>(get_x(center)), 
                                  static_cast<int>(get_y(center)), 
                                  rx, ry);
            }

            /**
             * @brief Draw a filled ellipse using DDA algorithm
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> fill_ellipse(int x, int y, int rx, int ry);

            /**
             * @brief Draw a filled ellipse using DDA algorithm
             * @param center Ellipse center point
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> fill_ellipse(const P& center, int rx, int ry) {
                return fill_ellipse(static_cast<int>(get_x(center)), 
                                  static_cast<int>(get_y(center)), 
                                  rx, ry);
            }

            /**
             * @brief Draw an ellipse arc using DDA algorithm
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @param start_angle Starting angle in radians
             * @param end_angle Ending angle in radians
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_ellipse_arc(int x, int y, int rx, int ry, float start_angle, float end_angle);

            /**
             * @brief Draw an ellipse arc using DDA algorithm
             * @param center Ellipse center point
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @param start_angle Starting angle in radians
             * @param end_angle Ending angle in radians
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> draw_ellipse_arc(const P& center, int rx, int ry, float start_angle, float end_angle) {
                return draw_ellipse_arc(static_cast<int>(get_x(center)), 
                                      static_cast<int>(get_y(center)), 
                                      rx, ry, start_angle, end_angle);
            }

            /**
             * @brief Draw an ellipse arc using euler angles
             * @param x Center X coordinate
             * @param y Center Y coordinate
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @param start_angle Starting angle
             * @param end_angle Ending angle
             * @return Expected<void> - empty on success, error message on failure
             */
            expected<void, std::string> draw_ellipse_arc(int x, int y, int rx, int ry, 
                                                        euler::radian<float> start_angle, 
                                                        euler::radian<float> end_angle) {
                return draw_ellipse_arc(x, y, rx, ry, start_angle.value(), end_angle.value());
            }

            /**
             * @brief Draw an ellipse arc using euler angles
             * @param center Ellipse center point
             * @param rx Horizontal radius
             * @param ry Vertical radius
             * @param start_angle Starting angle
             * @param end_angle Ending angle
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P>
            expected<void, std::string> draw_ellipse_arc(const P& center, int rx, int ry,
                                                        euler::radian<float> start_angle,
                                                        euler::radian<float> end_angle) {
                return draw_ellipse_arc(static_cast<int>(get_x(center)), 
                                      static_cast<int>(get_y(center)), 
                                      rx, ry, start_angle.value(), end_angle.value());
            }

            /**
             * @brief Draw a quadratic Bezier curve using DDA algorithm
             * @param x0 Starting point X coordinate
             * @param y0 Starting point Y coordinate
             * @param x1 Control point X coordinate
             * @param y1 Control point Y coordinate
             * @param x2 Ending point X coordinate
             * @param y2 Ending point Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_bezier_quad(float x0, float y0, float x1, float y1, float x2, float y2);

            /**
             * @brief Draw a quadratic Bezier curve using DDA algorithm
             * @param p0 Starting point
             * @param p1 Control point
             * @param p2 Ending point
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2, point_like P3>
            expected<void, std::string> draw_bezier_quad(const P1& p0, const P2& p1, const P3& p2) {
                return draw_bezier_quad(static_cast<float>(get_x(p0)), static_cast<float>(get_y(p0)),
                                      static_cast<float>(get_x(p1)), static_cast<float>(get_y(p1)),
                                      static_cast<float>(get_x(p2)), static_cast<float>(get_y(p2)));
            }

            /**
             * @brief Draw a cubic Bezier curve using DDA algorithm
             * @param x0 Starting point X coordinate
             * @param y0 Starting point Y coordinate
             * @param x1 First control point X coordinate
             * @param y1 First control point Y coordinate
             * @param x2 Second control point X coordinate
             * @param y2 Second control point Y coordinate
             * @param x3 Ending point X coordinate
             * @param y3 Ending point Y coordinate
             * @return Expected<void> - empty on success, error message on failure
             */
            SDLPP_EXPORT expected<void, std::string> draw_bezier_cubic(float x0, float y0, float x1, float y1, 
                                                                      float x2, float y2, float x3, float y3);

            /**
             * @brief Draw a cubic Bezier curve using DDA algorithm
             * @param p0 Starting point
             * @param p1 First control point
             * @param p2 Second control point
             * @param p3 Ending point
             * @return Expected<void> - empty on success, error message on failure
             */
            template<point_like P1, point_like P2, point_like P3, point_like P4>
            expected<void, std::string> draw_bezier_cubic(const P1& p0, const P2& p1, const P3& p2, const P4& p3) {
                return draw_bezier_cubic(static_cast<float>(get_x(p0)), static_cast<float>(get_y(p0)),
                                       static_cast<float>(get_x(p1)), static_cast<float>(get_y(p1)),
                                       static_cast<float>(get_x(p2)), static_cast<float>(get_y(p2)),
                                       static_cast<float>(get_x(p3)), static_cast<float>(get_y(p3)));
            }

            /**
             * @brief Draw a B-spline curve using DDA algorithm
             * @tparam Container Container type holding point_like elements
             * @param control_points Control points for the B-spline
             * @param degree Degree of the B-spline (default 3 for cubic)
             * @return Expected<void> - empty on success, error message on failure
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires point_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            SDLPP_EXPORT expected<void, std::string> draw_bspline(const Container& control_points, int degree = 3);

            /**
             * @brief Draw a Catmull-Rom spline curve using DDA algorithm
             * @tparam Container Container type holding point_like elements
             * @param points Points the spline passes through
             * @param tension Tension parameter (0.5 for standard Catmull-Rom)
             * @return Expected<void> - empty on success, error message on failure
             * @note The spline interpolates through all given points
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires point_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            SDLPP_EXPORT expected<void, std::string> draw_catmull_rom(const Container& points, float tension = 0.5f);

            /**
             * @brief Draw a general parametric curve using DDA algorithm
             * @tparam CurveFunc Callable that takes a parameter t and returns a point
             * @param curve Function object that evaluates the curve at parameter t
             * @param t_start Starting parameter value
             * @param t_end Ending parameter value
             * @param steps Number of evaluation steps (higher = smoother curve)
             * @return Expected<void> - empty on success, error message on failure
             * @note CurveFunc should have signature: point_like auto (float t)
             */
            template<typename CurveFunc>
            requires requires(CurveFunc f, float t) {
                { f(t) } -> point_like;
            }
            SDLPP_EXPORT expected<void, std::string> draw_curve(CurveFunc&& curve, 
                                                               float t_start = 0.0f, 
                                                               float t_end = 1.0f, 
                                                               int steps = 100);

            /**
             * @brief Draw a polygon outline using connected lines
             * @tparam Container Container type holding point_like elements
             * @param vertices Vertices of the polygon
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
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                
                auto count = std::distance(std::begin(vertices), std::end(vertices));
                if (count < 2) {
                    return {}; // Need at least 2 points
                }
                
                // Convert to SDL points
                std::vector<SDL_FPoint> sdl_points;
                sdl_points.reserve(static_cast<size_t>(count + (close ? 1 : 0)));
                
                for (const auto& v : vertices) {
                    sdl_points.push_back({static_cast<float>(get_x(v)), static_cast<float>(get_y(v))});
                }
                
                // Close the polygon if requested
                if (close && count > 2) {
                    sdl_points.push_back(sdl_points.front());
                }
                
                if (!SDL_RenderLines(ptr.get(), sdl_points.data(), static_cast<int>(sdl_points.size()))) {
                    return make_unexpectedf(get_error());
                }
                
                return {};
            }

            /**
             * @brief Fill a polygon using render_geometry
             * @tparam Container Container type holding point_like elements
             * @param vertices Vertices of the polygon
             * @return Expected<void> - empty on success, error message on failure
             * @note Uses triangle fan for convex polygons, may not work correctly for concave polygons
             */
            template<typename Container>
            requires requires(Container c) {
                typename Container::value_type;
                requires point_like<typename Container::value_type>;
                { std::begin(c) };
                { std::end(c) };
            }
            expected<void, std::string> fill_polygon(const Container& vertices) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                
                auto count = std::distance(std::begin(vertices), std::end(vertices));
                if (count < 3) {
                    return {}; // Need at least 3 points for a filled polygon
                }
                
                // Get current draw color
                auto color_result = get_draw_color();
                if (!color_result) {
                    return make_unexpectedf(color_result.error());
                }
                color draw_color = color_result.value();
                
                // Create vertices for render_geometry
                std::vector<vertex> corners;
                corners.reserve(static_cast<size_t>(count));
                
                for (const auto& v : vertices) {
                    corners.push_back(make_vertex(v, draw_color));
                }
                
                // Create indices for triangle fan
                std::vector<int> indices;
                indices.reserve(static_cast<size_t>((count - 2) * 3));
                
                for (int i = 1; i < count - 1; ++i) {
                    indices.push_back(0);      // Center vertex
                    indices.push_back(i);      // Current vertex
                    indices.push_back(i + 1);  // Next vertex
                }
                
                return render_geometry(corners, indices);
            }

            /**
             * @brief Draw an antialiased polygon outline using DDA lines
             * @tparam Container Container type holding point_like elements
             * @param vertices Vertices of the polygon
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
            expected<void, std::string> draw_polygon_aa(const Container& vertices, bool close = true) {
                if (!ptr) {
                    return make_unexpectedf("Invalid renderer");
                }
                
                auto it = std::begin(vertices);
                auto end = std::end(vertices);
                
                if (it == end) {
                    return {}; // Empty polygon
                }
                
                auto first = *it;
                auto prev = first;
                ++it;
                
                // Draw edges
                while (it != end) {
                    auto curr = *it;
                    auto draw_result = draw_line_aa(
                        static_cast<float>(get_x(prev)), static_cast<float>(get_y(prev)),
                        static_cast<float>(get_x(curr)), static_cast<float>(get_y(curr))
                    );
                    if (!draw_result) {
                        return draw_result;
                    }
                    prev = curr;
                    ++it;
                }
                
                // Close polygon if requested
                if (close && std::distance(std::begin(vertices), std::end(vertices)) > 2) {
                    return draw_line_aa(
                        static_cast<float>(get_x(prev)), static_cast<float>(get_y(prev)),
                        static_cast<float>(get_x(first)), static_cast<float>(get_y(first))
                    );
                }
                
                return {};
            }

            class draw_color_guard {
                private:
                    renderer& r_;
                    color prev_color_;
                public:
                    draw_color_guard(renderer& r, const color& c) : r_(r) {
                        auto prev = r_.get_draw_color();
                        prev_color_ = prev ? *prev : colors::black;
                        r_.set_draw_color(c);
                    }
                    ~draw_color_guard() {
                        r_.set_draw_color(prev_color_);
                    }
                    draw_color_guard(const draw_color_guard&) = delete;
                    draw_color_guard& operator=(const draw_color_guard&) = delete;
                    draw_color_guard(draw_color_guard&&) = delete;
                    draw_color_guard& operator=(draw_color_guard&&) = delete;
            };

            class draw_blend_mode_guard {
                private:
                    renderer& r_;
                    blend_mode prev_mode_;
                public:
                    draw_blend_mode_guard(renderer& r, blend_mode mode) : r_(r) {
                        auto prev = r_.get_draw_blend_mode();
                        prev_mode_ = prev ? *prev : blend_mode::none;
                        r_.set_draw_blend_mode(mode);
                    }
                    ~draw_blend_mode_guard() {
                        r_.set_draw_blend_mode(prev_mode_);
                    }
                    draw_blend_mode_guard(const draw_blend_mode_guard&) = delete;
                    draw_blend_mode_guard& operator=(const draw_blend_mode_guard&) = delete;
                    draw_blend_mode_guard(draw_blend_mode_guard&&) = delete;
                    draw_blend_mode_guard& operator=(draw_blend_mode_guard&&) = delete;
            };

            class line_style_guard {
                private:
                    renderer& r_;
                    line_style prev_style_;
                public:
                    line_style_guard(renderer& r, const line_style& style) : r_(r) {
                        auto prev = r_.get_line_style();
                        prev_style_ = prev ? *prev : line_style::solid();
                        r_.set_line_style(style);
                    }
                    ~line_style_guard() {
                        r_.set_line_style(prev_style_);
                    }
                    line_style_guard(const line_style_guard&) = delete;
                    line_style_guard& operator=(const line_style_guard&) = delete;
                    line_style_guard(line_style_guard&&) = delete;
                    line_style_guard& operator=(line_style_guard&&) = delete;
            };

            class clip_rect_guard {
                private:
                    renderer& r_;
                    std::optional <rect_i> prev_clip_;
                public:
                    template<rect_like R>
                    clip_rect_guard(renderer& r, const std::optional <R>& clip) : r_(r) {
                        auto prev = r_.template get_clip_rect<rect_i>();
                        prev_clip_ = prev ? *prev : std::nullopt;
                        r_.set_clip_rect(clip);
                    }
                    ~clip_rect_guard() {
                        r_.set_clip_rect(prev_clip_);
                    }
                    clip_rect_guard(const clip_rect_guard&) = delete;
                    clip_rect_guard& operator=(const clip_rect_guard&) = delete;
                    clip_rect_guard(clip_rect_guard&&) = delete;
                    clip_rect_guard& operator=(clip_rect_guard&&) = delete;
            };

            class scale_guard {
                private:
                    renderer& r_;
                    point_f prev_scale_;
                public:
                    scale_guard(renderer& r, float scale_x, float scale_y) : r_(r) {
                        auto prev = r_.template get_scale<point_f>();
                        prev_scale_ = prev ? *prev : point_f{1.0f, 1.0f};
                        r_.set_scale(scale_x, scale_y);
                    }
                    ~scale_guard() {
                        r_.set_scale(prev_scale_.x, prev_scale_.y);
                    }
                    scale_guard(const scale_guard&) = delete;
                    scale_guard& operator=(const scale_guard&) = delete;
                    scale_guard(scale_guard&&) = delete;
                    scale_guard& operator=(scale_guard&&) = delete;
            };

            class viewport_guard {
                private:
                    renderer& r_;
                    rect_i prev_viewport_;
                public:
                    template<rect_like R>
                    viewport_guard(renderer& r, const R& viewport) : r_(r) {
                        auto prev = r_.template get_viewport<rect_i>();
                        prev_viewport_ = prev ? *prev : rect_i{0, 0, 0, 0};
                        r_.set_viewport(std::optional<R>(viewport));
                    }
                    ~viewport_guard() {
                        r_.set_viewport(std::optional<rect_i>(prev_viewport_));
                    }
                    viewport_guard(const viewport_guard&) = delete;
                    viewport_guard& operator=(const viewport_guard&) = delete;
                    viewport_guard(viewport_guard&&) = delete;
                    viewport_guard& operator=(viewport_guard&&) = delete;
            };

            class target_guard;
    };
} // namespace sdlpp

// Include template implementations
#include <sdlpp/video/renderer_dda.inl>

// Stream operators for enums
#include <iosfwd>

namespace sdlpp {
/**
 * @brief Stream output operator for texture_access
 */
SDLPP_EXPORT std::ostream& operator<<(std::ostream& os, texture_access value);

/**
 * @brief Stream input operator for texture_access
 */
SDLPP_EXPORT std::istream& operator>>(std::istream& is, texture_access& value);

}
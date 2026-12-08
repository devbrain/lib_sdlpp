//
// Created by igor on 7/14/25.
//

#include <doctest/doctest.h>
#include <cstdint>
#include <vector>

#include "sdlpp/video/renderer.hh"
#include "sdlpp/video/texture.hh"
#include "sdlpp/video/surface.hh"

using namespace sdlpp;

TEST_SUITE("renderer and texture") {
    
    // Note: These tests require SDL video subsystem to be initialized
    // and a window to be created for the renderer
    
    TEST_CASE("renderer construction") {
        SUBCASE("default construction") {
            renderer r;
            CHECK(!r.is_valid());
            CHECK(!r);
        }
        
        SUBCASE("move semantics") {
            renderer r1;
            // Would need a window to create a valid renderer
            
            renderer r2(std::move(r1));
            CHECK(!r1.is_valid());
        }
    }
    
    TEST_CASE("blend mode and scale mode enums") {
        SUBCASE("blend mode values") {
            // Just verify the enums compile and have expected values
            CHECK(static_cast<int>(blend_mode::none) == SDL_BLENDMODE_NONE);
            CHECK(static_cast<int>(blend_mode::blend) == SDL_BLENDMODE_BLEND);
            CHECK(static_cast<int>(blend_mode::add) == SDL_BLENDMODE_ADD);
            CHECK(static_cast<int>(blend_mode::mod) == SDL_BLENDMODE_MOD);
            CHECK(static_cast<int>(blend_mode::mul) == SDL_BLENDMODE_MUL);
        }
        
        SUBCASE("scale mode values") {
            CHECK(static_cast<int>(scale_mode::nearest) == SDL_SCALEMODE_NEAREST);
            CHECK(static_cast<int>(scale_mode::linear) == SDL_SCALEMODE_LINEAR);
        }
        
        SUBCASE("flip mode bitwise operations") {
            auto both = flip_mode::horizontal | flip_mode::vertical;
            CHECK(static_cast<uint32_t>(both) == 
                  (SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));
            
            flip_mode mode = flip_mode::horizontal;
            mode |= flip_mode::vertical;
            CHECK(static_cast<uint32_t>(mode) == 
                  (SDL_FLIP_HORIZONTAL | SDL_FLIP_VERTICAL));
        }
        
        SUBCASE("renderer driver names") {
            // Just check that driver names are defined
            CHECK(renderer_driver::software != nullptr);
            CHECK(renderer_driver::opengl != nullptr);
        }
    }
    
    TEST_CASE("renderer drawing operations without window") {
        // Create a software renderer on a surface
        auto surf_result = surface::create_rgb(320, 240, pixel_format_enum::RGBA8888);
        if (!surf_result) {
            MESSAGE("Cannot create surface for software renderer");
            return;
        }
        
        auto rend_result = renderer::create_software(surf_result->get());
        if (!rend_result) {
            MESSAGE("Cannot create software renderer: " << rend_result.error());
            return;
        }
        
        auto& rend = *rend_result;
        
        SUBCASE("draw color") {
            auto set_result = rend.set_draw_color(colors::red);
            CHECK(set_result.has_value());
            
            auto get_result = rend.get_draw_color();
            CHECK(get_result.has_value());
            if (get_result) {
                CHECK(*get_result == colors::red);
            }
        }
        
        SUBCASE("clear and present") {
            auto clear_result = rend.clear();
            CHECK(clear_result.has_value());
            
            auto present_result = rend.present();
            CHECK(present_result.has_value());
        }
        
        SUBCASE("draw primitives") {
            auto color_result = rend.set_draw_color(colors::white);
            CHECK(color_result.has_value());
            
            // Draw point
            auto point_result = rend.draw_point(10, 10);
            CHECK(point_result.has_value());
            
            // Draw point with point object
            point p{20, 20};
            auto point2_result = rend.draw_point(p);
            CHECK(point2_result.has_value());
            
            // Draw line
            auto line_result = rend.draw_line(0, 0, 100, 100);
            CHECK(line_result.has_value());
            
            // Draw rectangle
            rect r{50, 50, 100, 80};
            auto rect_result = rend.draw_rect(r);
            CHECK(rect_result.has_value());
            
            // Fill rectangle
            auto fill_result = rend.fill_rect(r);
            CHECK(fill_result.has_value());
        }

        SUBCASE("line style state") {
            // Check default line style is solid
            auto get_style_res = rend.get_line_style();
            REQUIRE(get_style_res.has_value());
            CHECK(get_style_res->type == line_style_type::solid);

            // Change to dashed
            auto set_style_res = rend.set_line_style(line_style::dashed(10.0f, 5.0f));
            REQUIRE(set_style_res.has_value());
            get_style_res = rend.get_line_style();
            REQUIRE(get_style_res.has_value());
            CHECK(get_style_res->type == line_style_type::dashed);
            CHECK(get_style_res->dash == 10.0f);
            CHECK(get_style_res->gap == 5.0f);

            // Change to dotted
            set_style_res = rend.set_line_style(line_style::dotted(6.0f));
            REQUIRE(set_style_res.has_value());
            get_style_res = rend.get_line_style();
            REQUIRE(get_style_res.has_value());
            CHECK(get_style_res->type == line_style_type::dotted);
            CHECK(get_style_res->spacing == 6.0f);

            // Draw line with style applied
            auto line_res = rend.draw_line(0.0f, 0.0f, 10.0f, 10.0f);
            CHECK(line_res.has_value());

            // Draw thick line with style applied
            auto line_thick_res = rend.draw_line_thick(0.0f, 0.0f, 10.0f, 10.0f, 4.0f);
            CHECK(line_thick_res.has_value());

            // Reset back to solid
            set_style_res = rend.set_line_style(line_style::solid());
            REQUIRE(set_style_res.has_value());
            get_style_res = rend.get_line_style();
            REQUIRE(get_style_res.has_value());
            CHECK(get_style_res->type == line_style_type::solid);
        }

        SUBCASE("RAII mode guards") {
            // Test draw_color_guard
            {
                auto color_res = rend.set_draw_color(colors::red);
                REQUIRE(color_res.has_value());
                {
                    renderer::draw_color_guard color_g(rend, colors::blue);
                    auto current = rend.get_draw_color();
                    REQUIRE(current.has_value());
                    CHECK(*current == colors::blue);
                }
                auto current = rend.get_draw_color();
                REQUIRE(current.has_value());
                CHECK(*current == colors::red);
            }

            // Test draw_blend_mode_guard
            {
                auto blend_res = rend.set_draw_blend_mode(blend_mode::blend);
                REQUIRE(blend_res.has_value());
                {
                    renderer::draw_blend_mode_guard blend_g(rend, blend_mode::add);
                    auto current = rend.get_draw_blend_mode();
                    REQUIRE(current.has_value());
                    CHECK(*current == blend_mode::add);
                }
                auto current = rend.get_draw_blend_mode();
                REQUIRE(current.has_value());
                CHECK(*current == blend_mode::blend);
            }

            // Test line_style_guard
            {
                auto style_res = rend.set_line_style(line_style::solid());
                REQUIRE(style_res.has_value());
                {
                    renderer::line_style_guard style_g(rend, line_style::dashed(8.0f, 4.0f));
                    auto current = rend.get_line_style();
                    REQUIRE(current.has_value());
                    CHECK(current->type == line_style_type::dashed);
                    CHECK(current->dash == 8.0f);
                }
                auto current = rend.get_line_style();
                REQUIRE(current.has_value());
                CHECK(current->type == line_style_type::solid);
            }

            // Test scale_guard
            {
                auto scale_res = rend.set_scale(1.0f, 1.0f);
                REQUIRE(scale_res.has_value());
                {
                    renderer::scale_guard scale_g(rend, 2.0f, 3.0f);
                    auto current = rend.template get_scale<point_f>();
                    REQUIRE(current.has_value());
                    CHECK(current->x == 2.0f);
                    CHECK(current->y == 3.0f);
                }
                auto current = rend.template get_scale<point_f>();
                REQUIRE(current.has_value());
                CHECK(current->x == 1.0f);
                CHECK(current->y == 1.0f);
            }

            // Test target_guard
            {
                texture tex(SDL_CreateTexture(rend.get(), SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, 100, 100));
                if (tex) {
                    {
                        renderer::target_guard target_g(rend, tex);
                        CHECK(rend.is_target(tex));
                    }
                    CHECK_FALSE(rend.has_texture_target());
                }
            }
        }
        
        SUBCASE("draw multiple primitives") {
            std::vector<point_i> points = {
                {10, 10}, {20, 20}, {30, 30}, {40, 40}
            };
            
            auto points_result = rend.draw_points(points);
            CHECK(points_result.has_value());
            
            auto lines_result = rend.draw_lines(points);
            CHECK(lines_result.has_value());
            
            std::vector<rect_i> rects = {
                {10, 10, 20, 20},
                {40, 40, 30, 30},
                {80, 80, 40, 40}
            };
            
            auto rects_result = rend.draw_rects(rects);
            CHECK(rects_result.has_value());
            
            auto fill_rects_result = rend.fill_rects(rects);
            CHECK(fill_rects_result.has_value());
        }
        
        SUBCASE("blend mode") {
            auto set_result = rend.set_draw_blend_mode(blend_mode::blend);
            CHECK(set_result.has_value());
            
            auto get_result = rend.get_draw_blend_mode();
            CHECK(get_result.has_value());
            if (get_result) {
                CHECK(*get_result == blend_mode::blend);
            }
        }
        
        SUBCASE("viewport and clipping") {
            rect_i viewport{10, 10, 100, 100};
            auto set_vp = rend.set_viewport(std::make_optional(viewport));
            CHECK(set_vp.has_value());
            
            auto get_vp = rend.get_viewport();
            CHECK(get_vp.has_value());
            if (get_vp) {
                CHECK(*get_vp == viewport);
            }
            
            // Reset viewport
            auto reset_vp = rend.set_viewport(std::optional<rect_i>{});
            CHECK(reset_vp.has_value());
            
            // Clipping
            rect_i clip{20, 20, 80, 80};
            auto set_clip = rend.set_clip_rect(std::make_optional(clip));
            CHECK(set_clip.has_value());
            
            CHECK(rend.is_clip_enabled());
            
            auto get_clip = rend.get_clip_rect();
            CHECK(get_clip.has_value());
            if (get_clip && *get_clip) {
                CHECK(**get_clip == clip);
            }
        }
        
        SUBCASE("scale") {
            auto set_scale = rend.set_scale(2.0f, 2.0f);
            CHECK(set_scale.has_value());
            
            auto get_scale = rend.get_scale();
            CHECK(get_scale.has_value());
            if (get_scale) {
                CHECK(get_scale->x == 2.0f);
                CHECK(get_scale->y == 2.0f);
            }
        }
        
        SUBCASE("output size") {
            auto size = rend.get_output_size();
            CHECK(size.has_value());
            if (size) {
                CHECK(size->width == 320);
                CHECK(size->height == 240);
            }
            
            auto current_size = rend.get_current_output_size();
            CHECK(current_size.has_value());
        }
    }
    
    TEST_CASE("texture operations") {
        // Create surface and renderer for texture tests
        auto surf_result = surface::create_rgb(320, 240, pixel_format_enum::RGBA8888);
        if (!surf_result) return;
        
        auto rend_result = renderer::create_software(surf_result->get());
        if (!rend_result) return;
        
        auto& rend = *rend_result;
        
        SUBCASE("texture creation") {
            auto tex_result = texture::create(
                rend, 
                pixel_format_enum::RGBA8888,
                texture_access::static_access,
                64, 64
            );
            
            CHECK(tex_result.has_value());
            if (tex_result) {
                auto& tex = *tex_result;
                CHECK(tex.is_valid());
                
                auto size = tex.get_size();
                CHECK(size.has_value());
                if (size) {
                    CHECK(size->width == 64);
                    CHECK(size->height == 64);
                }
            }
        }
        
        SUBCASE("texture access") {
            for (const auto access : {texture_access::static_access, texture_access::streaming,
                                      texture_access::target}) {
                auto tex = texture::create(rend, pixel_format_enum::RGBA8888, access, 8, 8);
                REQUIRE(tex.has_value());
                auto got = tex->get_access();
                REQUIRE(got.has_value());
                CHECK(*got == access);
            }

            auto surf = surface::create_rgb(4, 4, pixel_format_enum::RGBA8888);
            REQUIRE(surf.has_value());
            auto from_surface = texture::create(rend, *surf);
            REQUIRE(from_surface.has_value());
            auto got = from_surface->get_access();
            REQUIRE(got.has_value());
            CHECK(*got == texture_access::static_access);
        }

        SUBCASE("texture format") {
            for (const auto format : {pixel_format_enum::RGBA8888, pixel_format_enum::ARGB8888}) {
                auto tex = texture::create(rend, format, texture_access::streaming, 8, 8);
                REQUIRE(tex.has_value());
                auto got = tex->get_format();
                REQUIRE(got.has_value());
                CHECK(*got == format);
            }

            // From a surface, SDL picks the format: a known one, whatever it is.
            auto surf = surface::create_rgb(4, 4, pixel_format_enum::RGBA8888);
            REQUIRE(surf.has_value());
            auto from_surface = texture::create(rend, *surf);
            REQUIRE(from_surface.has_value());
            auto got = from_surface->get_format();
            REQUIRE(got.has_value());
            CHECK(*got != pixel_format_enum::unknown);
        }

        SUBCASE("texture renderer") {
            auto tex = texture::create(rend, pixel_format_enum::RGBA8888, texture_access::target, 8, 8);
            REQUIRE(tex.has_value());
            auto owner = tex->get_renderer();
            REQUIRE(owner.has_value());
            CHECK(*owner == rend.get());

            auto surf = surface::create_rgb(4, 4, pixel_format_enum::RGBA8888);
            REQUIRE(surf.has_value());
            auto other = renderer::create_software(surf->get());
            REQUIRE(other.has_value());
            auto foreign = texture::create(*other, pixel_format_enum::RGBA8888, texture_access::target, 4, 4);
            REQUIRE(foreign.has_value());
            auto foreign_owner = foreign->get_renderer();
            REQUIRE(foreign_owner.has_value());
            CHECK(*foreign_owner == other->get());
            CHECK(*foreign_owner != rend.get());
        }

        SUBCASE("texture from surface") {
            // Create a small surface
            auto tex_surf = surface::create_rgb(32, 32, pixel_format_enum::RGBA8888);
            if (!tex_surf) return;
            
            // Fill with color
            auto fill_result = tex_surf->fill(colors::blue);
            CHECK(fill_result.has_value());
            
            auto tex_result = texture::create(rend, *tex_surf);
            CHECK(tex_result.has_value());
            if (tex_result) {
                CHECK(tex_result->is_valid());
                
                auto size = tex_result->get_size();
                CHECK(size.has_value());
                if (size) {
                    CHECK(size->width == 32);
                    CHECK(size->height == 32);
                }
            }
        }
        
        SUBCASE("texture modulation") {
            auto tex_result = texture::create(
                rend, 
                pixel_format_enum::RGBA8888,
                texture_access::static_access,
                32, 32
            );
            
            if (!tex_result) return;
            auto& tex = *tex_result;
            
            // Color modulation
            auto set_color = tex.set_color_mod(color{128, 255, 128});
            CHECK(set_color.has_value());
            
            auto get_color = tex.get_color_mod();
            CHECK(get_color.has_value());
            if (get_color) {
                CHECK(get_color->r == 128);
                CHECK(get_color->g == 255);
                CHECK(get_color->b == 128);
            }
            
            // Alpha modulation
            auto set_alpha = tex.set_alpha_mod(128);
            CHECK(set_alpha.has_value());
            
            auto get_alpha = tex.get_alpha_mod();
            CHECK(get_alpha.has_value());
            if (get_alpha) {
                CHECK(*get_alpha == 128);
            }
            
            // Blend mode
            auto set_blend = tex.set_blend_mode(blend_mode::blend);
            CHECK(set_blend.has_value());
            
            auto get_blend = tex.get_blend_mode();
            CHECK(get_blend.has_value());
            if (get_blend) {
                CHECK(*get_blend == blend_mode::blend);
            }
            
            // Scale mode
            auto set_scale = tex.set_scale_mode(scale_mode::linear);
            CHECK(set_scale.has_value());
            
            auto get_scale = tex.get_scale_mode();
            CHECK(get_scale.has_value());
            if (get_scale) {
                CHECK(*get_scale == scale_mode::linear);
            }
        }
        
        SUBCASE("streaming texture") {
            auto tex_result = texture::create(
                rend, 
                pixel_format_enum::RGBA8888,
                texture_access::streaming,
                16, 16
            );
            
            if (!tex_result) return;
            auto& tex = *tex_result;
            
            // Lock texture with default constructor
            {
                texture::lock_guard lock(tex);
                CHECK(lock.is_locked());
                CHECK(lock.pixels != nullptr);
                CHECK(lock.pitch > 0);
            }

            // Lock texture with std::nullopt
            {
                texture::lock_guard lock(tex, std::nullopt);
                CHECK(lock.is_locked());
                CHECK(lock.pixels != nullptr);
                CHECK(lock.pitch > 0);
            }

            // Lock texture with direct lock() call
            {
                auto lock_res = tex.lock();
                CHECK(lock_res.has_value());
                CHECK(lock_res->first != nullptr);
                CHECK(lock_res->second > 0);
                tex.unlock();
            }

            // Lock texture with lock(std::nullopt)
            {
                auto lock_res = tex.lock(std::nullopt);
                CHECK(lock_res.has_value());
                CHECK(lock_res->first != nullptr);
                CHECK(lock_res->second > 0);
                tex.unlock();
            }

            // Lock texture with sub-rect
            {
                rect_i sub_rect{0, 0, 8, 8};
                auto lock_res = tex.lock(sub_rect);
                CHECK(lock_res.has_value());
                tex.unlock();
            }
            
            // Update texture without rect parameter
            std::vector<uint32_t> pixels(16 * 16, 0xFF0000FF); // Red pixels
            auto update1 = tex.update(pixels.data(), 16 * sizeof(uint32_t));
            CHECK(update1.has_value());

            // Update texture with std::nullopt
            auto update2 = tex.update(std::nullopt, pixels.data(), 16 * sizeof(uint32_t));
            CHECK(update2.has_value());

            // Update texture with direct rect
            rect_i update_rect{0, 0, 8, 8};
            auto update3 = tex.update(update_rect, pixels.data(), 16 * sizeof(uint32_t));
            CHECK(update3.has_value());
        }
        
        SUBCASE("render texture") {
            auto tex_result = texture::create(
                rend, 
                pixel_format_enum::RGBA8888,
                texture_access::static_access,
                32, 32
            );
            
            if (!tex_result) return;
            auto& tex = *tex_result;
            
            // Basic copy (omitting rects entirely)
            auto copy0 = rend.copy(tex);
            CHECK(copy0.has_value());

            // Basic copy with explicit nullopt
            auto copy = rend.copy(tex, std::nullopt, std::nullopt);
            CHECK(copy.has_value());
            
            // Copy with source and destination (direct rects without optional)
            rect_i src{0, 0, 16, 16};
            rect_i dst{100, 100, 32, 32};
            auto copy2 = rend.copy(tex, src, dst);
            CHECK(copy2.has_value());

            // Copy with nullopt src and direct rect dst
            auto copy3 = rend.copy(tex, std::nullopt, dst);
            CHECK(copy3.has_value());
            
            // Copy with rotation and flip (using std::nullopt)
            auto copy_ex = rend.copy_ex(tex, std::nullopt, dst, 45.0, std::nullopt, flip_mode::horizontal);
            CHECK(copy_ex.has_value());

            // Copy with rotation and flip (using radian euler angle and std::nullopt)
            auto copy_ex_rad = rend.copy_ex(tex, std::nullopt, dst, euler::radian<double>(0.5), std::nullopt, flip_mode::none);
            CHECK(copy_ex_rad.has_value());
            
            // Floating point destination directly
            rect_f fdst{50.5f, 50.5f, 64.0f, 64.0f};
            auto copy_f = rend.copy(tex, std::nullopt, fdst);
            CHECK(copy_f.has_value());
        }

        SUBCASE("viewport and clip rect with nullopt") {
            // Viewport reset with no args and nullopt
            CHECK(rend.set_viewport().has_value());
            CHECK(rend.set_viewport(std::nullopt).has_value());
            rect_i vp{10, 10, 100, 100};
            CHECK(rend.set_viewport(vp).has_value());
            CHECK(rend.set_viewport().has_value());

            // Clip rect reset with no args and nullopt
            CHECK(rend.set_clip_rect().has_value());
            CHECK(rend.set_clip_rect(std::nullopt).has_value());
            rect_i clip{20, 20, 50, 50};
            CHECK(rend.set_clip_rect(clip).has_value());
            CHECK(rend.set_clip_rect().has_value());
        }

#if SDL_VERSION_ATLEAST(3, 4, 0)
        SUBCASE("texture palette") {
            auto tex_result = texture::create(
                rend,
                pixel_format_enum::INDEX8,
                texture_access::static_access,
                32, 32
            );
            if (!tex_result) return;
            auto& tex = *tex_result;

            auto pal_result = palette::create(256);
            REQUIRE(pal_result.has_value());
            auto& pal = *pal_result;

            auto color_res = pal.set_color(0, colors::red);
            REQUIRE(color_res.has_value());

            auto set_pal_res = tex.set_palette(pal);
            CHECK(set_pal_res.has_value());

            auto get_pal_res = tex.get_palette();
            CHECK(get_pal_res.has_value());
            if (get_pal_res && *get_pal_res) {
                CHECK(get_pal_res->get() == pal.get());
                CHECK(get_pal_res->get_color(0) == colors::red);
            }
        }
#endif
        
        SUBCASE("render target texture") {
            auto target_tex = texture::create(
                rend,
                pixel_format_enum::RGBA8888,
                texture_access::target,
                128, 128
            );
            
            if (!target_tex) return;
            
            // Set as render target
            auto set_target = rend.set_target(*target_tex);
            CHECK(set_target.has_value());
            
            // Draw to texture
            auto color_res = rend.set_draw_color(colors::green);
            CHECK(color_res.has_value());
            auto clear_res = rend.clear();
            CHECK(clear_res.has_value());
            auto fill_res = rend.fill_rect(rect{10, 10, 50, 50});
            CHECK(fill_res.has_value());
            
            // Reset to default target
            auto reset_target = rend.set_target(texture());
            CHECK(reset_target.has_value());
            
            // Now the texture contains our drawing
            auto copy = rend.copy(*target_tex, std::optional<rect_i>{}, std::optional<rect_i>{});
            CHECK(copy.has_value());
        }
    }
    
    TEST_CASE("error handling") {
        renderer invalid_rend;
        texture invalid_tex;
        
        SUBCASE("invalid renderer operations") {
            auto clear = invalid_rend.clear();
            CHECK(!clear.has_value());
            
            auto color = invalid_rend.set_draw_color(colors::red);
            CHECK(!color.has_value());
            
            auto point = invalid_rend.draw_point(10, 10);
            CHECK(!point.has_value());
        }
        
        SUBCASE("invalid texture operations") {
            auto size = invalid_tex.get_size();
            CHECK(!size.has_value());

            auto access = invalid_tex.get_access();
            CHECK(!access.has_value());

            auto format = invalid_tex.get_format();
            CHECK(!format.has_value());

            auto owner = invalid_tex.get_renderer();
            CHECK(!owner.has_value());

            auto blend = invalid_tex.set_blend_mode(blend_mode::blend);
            CHECK(!blend.has_value());
        }
        
        SUBCASE("invalid cross operations") {
            // Valid renderer but invalid texture
            auto surf = surface::create_rgb(100, 100, pixel_format_enum::RGBA8888);
            if (!surf) return;
            
            auto rend = renderer::create_software(surf->get());
            if (!rend) return;
            
            auto copy = rend->copy(invalid_tex, std::optional<rect_i>{}, std::optional<rect_i>{});
            CHECK(!copy.has_value());
            CHECK(copy.error() == "Invalid texture");
        }
    }
    
    TEST_CASE("geometry rendering") {
        // Create surface and renderer for geometry tests
        auto surf_result = surface::create_rgb(320, 240, pixel_format_enum::RGBA8888);
        if (!surf_result) return;
        
        auto rend_result = renderer::create_software(surf_result->get());
        if (!rend_result) return;
        
        auto& rend = *rend_result;
        
        SUBCASE("render single triangle") {
            // Create vertices for a simple triangle
            vertex v0 = renderer::make_vertex(point_f{10.0f, 10.0f}, colors::red);
            vertex v1 = renderer::make_vertex(point_f{50.0f, 10.0f}, colors::green);
            vertex v2 = renderer::make_vertex(point_f{30.0f, 50.0f}, colors::blue);
            
            auto result = rend.render_triangle(v0, v1, v2);
            CHECK(result.has_value());
        }
        
        SUBCASE("render triangle from geometry types") {
            triangle_f tri{{10.0f, 10.0f}, {50.0f, 10.0f}, {30.0f, 50.0f}};
            auto result = rend.render_triangle(tri, colors::white);
            CHECK(result.has_value());
        }
        
        SUBCASE("render textured triangle") {
            // Create a small texture
            auto tex_surf = surface::create_rgb(32, 32, pixel_format_enum::RGBA8888);
            if (!tex_surf) return;
            
            auto fill_result = tex_surf->fill(colors::blue);
            CHECK(fill_result.has_value());
            
            auto tex_result = texture::create(rend, *tex_surf);
            if (!tex_result) return;
            
            triangle_f tri{{10.0f, 10.0f}, {50.0f, 10.0f}, {30.0f, 50.0f}};
            const std::array <uv_pos, 3> tex_coords{{{0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f}}};
            
            auto result = rend.render_textured_triangle(
                *tex_result, tri, colors::white, tex_coords);
            CHECK(result.has_value());
        }
        
        SUBCASE("render multiple triangles") {
            // Create vertices for two triangles forming a quad
            std::vector<vertex> vertices = {
                renderer::make_vertex(point_f{10.0f, 10.0f}, colors::red, uv_pos{0.0f, 0.0f}),
                renderer::make_vertex(point_f{50.0f, 10.0f}, colors::green, uv_pos{1.0f, 0.0f}),
                renderer::make_vertex(point_f{50.0f, 50.0f}, colors::blue, uv_pos{1.0f, 1.0f}),
                renderer::make_vertex(point_f{10.0f, 50.0f}, colors::white, uv_pos{0.0f, 1.0f})
            };
            
            std::vector<int> indices = {
                0, 1, 2,  // First triangle
                0, 2, 3   // Second triangle
            };
            
            auto result = rend.render_geometry(vertices, indices);
            CHECK(result.has_value());
        }
        
        SUBCASE("render geometry with 16-bit indices") {
            std::vector<vertex> vertices = {
                renderer::make_vertex(point_f{10.0f, 10.0f}, colors::red),
                renderer::make_vertex(point_f{50.0f, 10.0f}, colors::green),
                renderer::make_vertex(point_f{50.0f, 50.0f}, colors::blue),
                renderer::make_vertex(point_f{10.0f, 50.0f}, colors::white)
            };
            std::vector<std::uint16_t> indices = {0, 1, 2, 0, 2, 3};
            CHECK(rend.render_geometry(vertices, indices).has_value());

            std::vector<std::uint16_t> out_of_range = {0, 1, 4};
            auto bad = rend.render_geometry(vertices, out_of_range);
            CHECK(!bad.has_value());
            CHECK(bad.error() == "Index out of bounds");

            std::vector<std::uint16_t> two = {0, 1};
            auto not_triangles = rend.render_geometry(vertices, two);
            CHECK(!not_triangles.has_value());
        }

        SUBCASE("error cases") {
            // Empty vertices
            std::vector<vertex> empty_verts;
            std::vector<int> indices = {0, 1, 2};
            auto result1 = rend.render_geometry(empty_verts, indices);
            CHECK(result1.has_value()); // Should succeed but render nothing
            
            // Empty indices
            std::vector<vertex> vertices = {
                renderer::make_vertex(point_f{0, 0}, colors::white),
                renderer::make_vertex(point_f{10, 0}, colors::white),
                renderer::make_vertex(point_f{5, 10}, colors::white)
            };
            std::vector<int> empty_indices;
            auto result2 = rend.render_geometry(vertices, empty_indices);
            CHECK(result2.has_value()); // Should succeed but render nothing
            
            // Invalid index count (not multiple of 3)
            std::vector<int> bad_indices = {0, 1, 2, 3, 4}; // 5 indices
            auto result3 = rend.render_geometry(vertices, bad_indices);
            CHECK(!result3.has_value());
            CHECK(result3.error() == "Index count must be multiple of 3 for triangles");
        }
        
        SUBCASE("vertex creation helper") {
            // Test vertex creation with different parameters
            auto v1 = renderer::make_vertex(point_f{10.5f, 20.5f}, colors::red);
            CHECK(v1.position.x == 10.5f);
            CHECK(v1.position.y == 20.5f);
            CHECK(v1.color.r == 1.0f);
            CHECK(v1.color.g == 0.0f);
            CHECK(v1.color.b == 0.0f);
            CHECK(v1.color.a == 1.0f);
            CHECK(v1.tex_coord.x == 0.0f);
            CHECK(v1.tex_coord.y == 0.0f);
            
            // With texture coordinates
            auto v2 = renderer::make_vertex(point_f{30.0f, 40.0f}, colors::green, uv_pos{0.5f, 0.5f});
            CHECK(v2.tex_coord.x == 0.5f);
            CHECK(v2.tex_coord.y == 0.5f);
            
            // Test color conversion (0-255 to 0.0-1.0)
            color semi_transparent{128, 64, 32, 128};
            auto v3 = renderer::make_vertex(point_f{0, 0}, semi_transparent);
            CHECK(v3.color.r == doctest::Approx(128.0f / 255.0f));
            CHECK(v3.color.g == doctest::Approx(64.0f / 255.0f));
            CHECK(v3.color.b == doctest::Approx(32.0f / 255.0f));
            CHECK(v3.color.a == doctest::Approx(128.0f / 255.0f));
        }

        SUBCASE("textured geometry shows the texture at its vertices' texture coordinates") {
            // A 2x1 texture: a red texel, then a blue one.
            auto tex_surf = surface::create_rgb(2, 1, pixel_format_enum::RGBA8888);
            REQUIRE(tex_surf);
            REQUIRE(tex_surf->fill_rect(rect_i{0, 0, 1, 1}, colors::red));
            REQUIRE(tex_surf->fill_rect(rect_i{1, 0, 1, 1}, colors::blue));
            auto tex = texture::create(rend, *tex_surf);
            REQUIRE(tex);
            REQUIRE(tex->set_scale_mode(scale_mode::nearest));

            const auto quad = [](float x0, float y0, float x1, float y1, uv_pos uv0, uv_pos uv1) {
                return std::vector <vertex>{
                    vertex{render_pos{x0, y0}, colors::f::white, uv_pos{uv0.x, uv0.y}},
                    vertex{render_pos{x1, y0}, colors::f::white, uv_pos{uv1.x, uv0.y}},
                    vertex{render_pos{x1, y1}, colors::f::white, uv_pos{uv1.x, uv1.y}},
                    vertex{render_pos{x0, y1}, colors::f::white, uv_pos{uv0.x, uv1.y}},
                };
            };
            const std::vector <int> indices = {0, 1, 2, 0, 2, 3};

            REQUIRE(rend.set_draw_color(colors::black));
            REQUIRE(rend.clear());
            // The whole texture: red on the left half, blue on the right.
            REQUIRE(rend.render_geometry(*tex, quad(0, 0, 40, 20, {0.0f, 0.0f}, {1.0f, 1.0f}), indices));
            // Only the blue texel, through 16-bit indices.
            const std::vector <std::uint16_t> short_indices = {0, 1, 2, 0, 2, 3};
            REQUIRE(rend.render_geometry(*tex, quad(0, 30, 40, 50, {0.5f, 0.0f}, {1.0f, 1.0f}), short_indices));

            auto shot = rend.read_pixels();
            REQUIRE(shot);
            const auto at = [&](int x, int y) {
                const auto c = shot->get_pixel(x, y);
                REQUIRE(c.has_value());
                return *c;
            };
            CHECK(at(5, 10) == colors::red);
            CHECK(at(35, 10) == colors::blue);
            CHECK(at(5, 40) == colors::blue);
            CHECK(at(35, 40) == colors::blue);
            CHECK(at(5, 25) == colors::black);
        }

        SUBCASE("textured geometry refuses an empty texture") {
            const std::vector <vertex> vertices = {
                renderer::make_vertex(point_f{0, 0}, colors::white),
                renderer::make_vertex(point_f{10, 0}, colors::white),
                renderer::make_vertex(point_f{5, 10}, colors::white)
            };
            const std::vector <int> indices = {0, 1, 2};
            const auto drawn = rend.render_geometry(texture{}, vertices, indices);
            REQUIRE_FALSE(drawn.has_value());
            CHECK(drawn.error() == "Invalid texture");
            const auto listed = rend.render_geometry(texture{}, vertices);
            REQUIRE_FALSE(listed.has_value());
            CHECK(listed.error() == "Invalid texture");
        }

        SUBCASE("geometry without indices takes the vertices in threes") {
            // Two triangles, six vertices, making the quad (0,0)-(40,20).
            const auto corner = [](float x, float y, color c, uv_pos uv) {
                return renderer::make_vertex(point_f{x, y}, c, uv);
            };
            const std::vector <vertex> green_quad = {
                corner(0, 0, colors::green, {0, 0}), corner(40, 0, colors::green, {1, 0}),
                corner(40, 20, colors::green, {1, 1}), corner(0, 0, colors::green, {0, 0}),
                corner(40, 20, colors::green, {1, 1}), corner(0, 20, colors::green, {0, 1})
            };
            auto tex_surf = surface::create_rgb(2, 2, pixel_format_enum::RGBA8888);
            REQUIRE(tex_surf);
            REQUIRE(tex_surf->fill(colors::white));
            auto tex = texture::create(rend, *tex_surf);
            REQUIRE(tex);
            std::vector <vertex> textured_quad = green_quad;
            for (auto& v : textured_quad) {
                v.position.y += 30.0f;
                v.color = colors::f::red; // modulates the white texture
            }

            REQUIRE(rend.set_draw_color(colors::black));
            REQUIRE(rend.clear());
            REQUIRE(rend.render_geometry(green_quad));
            REQUIRE(rend.render_geometry(*tex, textured_quad));

            auto shot = rend.read_pixels();
            REQUIRE(shot);
            const auto at = [&](int x, int y) {
                const auto c = shot->get_pixel(x, y);
                REQUIRE(c.has_value());
                return *c;
            };
            CHECK(at(2, 2) == colors::green);
            CHECK(at(37, 17) == colors::green);
            CHECK(at(2, 32) == colors::red);
            CHECK(at(37, 47) == colors::red);
            CHECK(at(20, 25) == colors::black);

            CHECK(rend.render_geometry(std::span <const vertex>{}).has_value()); // nothing to render
            const auto four = rend.render_geometry(std::span <const vertex>(green_quad.data(), 4));
            REQUIRE_FALSE(four.has_value());
            CHECK(four.error() == "Vertex count must be multiple of 3 for triangles without indices");
            CHECK_FALSE(rend.render_geometry(*tex, std::span <const vertex>(green_quad.data(), 5)).has_value());
        }

        SUBCASE("to_uv and to_texel convert between texels and fractions of the texture") {
            auto tex_surf = surface::create_rgb(4, 2, pixel_format_enum::RGBA8888);
            REQUIRE(tex_surf);
            auto tex = texture::create(rend, *tex_surf);
            REQUIRE(tex);

            const auto corner = tex->to_uv(texel_pos{2, 1});    // int texels widen implicitly
            REQUIRE(corner);
            CHECK(*corner == uv_pos{0.5f, 0.5f});
            const auto centre = tex->to_uv(pos <texel_space, float>{0.5f, 0.5f});
            REQUIRE(centre);
            CHECK(*centre == uv_pos{0.125f, 0.25f});

            const auto back = tex->to_texel(uv_pos{0.75f, 1.0f});
            REQUIRE(back);
            CHECK(*back == pos <texel_space, float>{3.0f, 2.0f});

            CHECK_FALSE(texture{}.to_uv(texel_pos{1, 1}));
            CHECK_FALSE(texture{}.to_texel(uv_pos{0.5f, 0.5f}));
        }
    }
}
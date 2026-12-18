#include <doctest/doctest.h>

#include <sdlpp/app/game_application.hh>

#include <chrono>
#include <thread>

namespace {
    class input_probe final : public sdlpp::game_application {
        public:
            using sdlpp::game_application::get_key;
            using sdlpp::game_application::get_mouse;
            using sdlpp::game_application::get_mouse_pos;
            using sdlpp::game_application::get_mouse_wheel;
            using sdlpp::game_application::get_mouse_x;
            using sdlpp::game_application::get_mouse_y;
            using sdlpp::game_application::get_window_mouse;
            using sdlpp::game_application::is_focused;

        protected:
            sdlpp::window_config get_window_config() override {
                return {"input probe", 64, 64, sdlpp::window_flags::none, 60};
            }
    };

    // Records what game_application::on_sdl_shutdown() leaves, seen just before SDL quits.
    class quit_probe final : public sdlpp::game_application {
        public:
            using sdlpp::game_application::get_renderer;
            using sdlpp::game_application::get_window;

            struct observed {
                int called = 0;
                bool sdl_up = false;
                bool released = false;
                bool window_destroyed = false;
            } seen;

        protected:
            sdlpp::window_config get_window_config() override {
                return {"quit probe", 64, 64, sdlpp::window_flags::none, 60};
            }

            void on_sdl_shutdown() noexcept override {
                SDL_Window* const window = get_window().get();
                sdlpp::game_application::on_sdl_shutdown();
                ++seen.called;
                seen.sdl_up = SDL_WasInit(SDL_INIT_VIDEO) != 0;
                seen.released = !get_window() && !get_renderer();
                seen.window_destroyed = window != nullptr && SDL_GetWindowID(window) == 0;
            }
    };

    // A startup that takes a while, as a game loading its assets in on_ready() does.
    class slow_start_probe final : public sdlpp::game_application {
        public:
            float first_delta = -1.0f;

        protected:
            sdlpp::window_config get_window_config() override {
                return {"slow start probe", 64, 64, sdlpp::window_flags::none, 0};
            }

            void on_ready() override {
                std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }

            void on_update(float delta_time) override {
                if (first_delta < 0.0f) {
                    first_delta = delta_time;
                }
            }
    };
}

TEST_SUITE("game_application") {
    TEST_CASE("button_state defaults") {
        const sdlpp::button_state state;

        CHECK_FALSE(state.pressed);
        CHECK_FALSE(state.released);
        CHECK_FALSE(state.held);
        CHECK_FALSE(static_cast<bool>(state));
    }

    TEST_CASE("init_subsystem needs SDL initialized and adds subsystems") {
        input_probe app;
        CHECK_FALSE(app.init_subsystem(sdlpp::init_flags::events));
        app.init_sdl_();
        CHECK(app.init_subsystem(sdlpp::init_flags::events));
        CHECK(SDL_WasInit(SDL_INIT_EVENTS) == SDL_INIT_EVENTS);
        app.shutdown_sdl_();
        CHECK_FALSE(app.init_subsystem(sdlpp::init_flags::events));
    }

    TEST_CASE("shutting SDL down releases the renderer and the window first; the object starts again") {
        quit_probe app;
        sdlpp::abstract_application& base = app;   // as the entry point drives it
        for (int start = 0; start < 2; ++start) {
            CAPTURE(start);
            app.seen = {};
            base.init_sdl_();
            base.on_init(0, nullptr);
            REQUIRE(app.get_window());
            REQUIRE(app.get_renderer());
            SDL_Window* const window = app.get_window().get();
            base.on_quit();
            CHECK(app.get_window());               // on_quit() still has both
            CHECK(app.get_renderer());
            CHECK(SDL_GetWindowID(window) != 0);
            base.shutdown_sdl_();
            CHECK(app.seen.called == 1);
            CHECK(app.seen.sdl_up);
            CHECK(app.seen.released);
            CHECK(app.seen.window_destroyed);      // while SDL was still up
            CHECK(SDL_WasInit(0) == 0);
        }
        base.shutdown_sdl_();                      // SDL is down: no second call
        CHECK(app.seen.called == 1);
    }

    TEST_CASE("the first frame's delta does not count the time on_ready() took") {
        slow_start_probe app;
        sdlpp::abstract_application& base = app;   // as the entry point drives it
        base.init_sdl_();
        base.on_init(0, nullptr);
        base.on_iterate();
        base.on_quit();
        base.shutdown_sdl_();
        REQUIRE(app.first_delta >= 0.0f);
        CHECK(app.first_delta < 0.25f);
    }

    TEST_CASE("input accessors are available before input") {
        input_probe app;

        CHECK(app.is_focused());
        CHECK_FALSE(app.get_key(sdlpp::scancode::space).pressed);
        CHECK_FALSE(app.get_key(sdlpp::scancode::space).released);
        CHECK_FALSE(app.get_key(sdlpp::scancode::space).held);

        CHECK_FALSE(app.get_mouse(sdlpp::mouse_button::left).held);
        CHECK_FALSE(app.get_mouse(0).held);
        CHECK_FALSE(app.get_mouse(99).held);

        CHECK(app.get_mouse_x() == 0);
        CHECK(app.get_mouse_y() == 0);
        CHECK(app.get_mouse_pos() == sdlpp::point_i{0, 0});
        CHECK(app.get_window_mouse() == sdlpp::point_i{0, 0});
        CHECK(app.get_mouse_wheel() == 0);
    }
}

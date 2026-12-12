#include <doctest/doctest.h>
#include <sdlpp/system/clipboard.hh>
#include <sdlpp/core/core.hh>
#include <cstddef>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <chrono>

using namespace std::chrono_literals;

namespace {
    /// Counts the blocks SDL allocates while it lives and hasn't freed, through SDL's own allocator (blocks SDL had
    /// before are left out, freed or not)
    class sdl_allocations {
        public:
            sdl_allocations() {
                REQUIRE_FALSE(s_counting); // (one at a time: another would count through the counting functions)
                SDL_GetMemoryFunctions(&s_malloc, &s_calloc, &s_realloc, &s_free);
                {
                    const std::lock_guard lock(s_mutex);
                    s_blocks.clear();
                }
                REQUIRE(SDL_SetMemoryFunctions(&counted_malloc, &counted_calloc, &counted_realloc, &counted_free));
                s_counting = true;
            }
            ~sdl_allocations() {
                (void) SDL_SetMemoryFunctions(s_malloc, s_calloc, s_realloc, s_free);
                s_counting = false;
            }
            sdl_allocations(const sdl_allocations&) = delete;
            sdl_allocations& operator=(const sdl_allocations&) = delete;

            /// Blocks allocated since the start and not freed (a block SDL had before isn't counted, freed or not)
            [[nodiscard]] static std::size_t live() {
                const std::lock_guard lock(s_mutex);
                return s_blocks.size();
            }

        private:
            static void track(void* p) {
                if (p) {
                    const std::lock_guard lock(s_mutex);
                    s_blocks.insert(p);
                }
            }
            /// Forgets `p` if it was allocated while counting; true if it was
            static bool forget(void* p) {
                const std::lock_guard lock(s_mutex);
                return s_blocks.erase(p) != 0;
            }

            static void* counted_malloc(size_t size) {
                void* p = s_malloc(size);
                track(p);
                return p;
            }
            static void* counted_calloc(size_t n, size_t size) {
                void* p = s_calloc(n, size);
                track(p);
                return p;
            }
            static void* counted_realloc(void* old, size_t size) {
                // (a block SDL had before stays uncounted, wherever realloc moves it; a failed one keeps the block)
                const bool counted = old == nullptr || forget(old);
                void* p = s_realloc(old, size);
                if (counted) {
                    track(p != nullptr ? p : old);
                }
                return p;
            }
            static void counted_free(void* p) {
                (void) forget(p);
                s_free(p);
            }

            static inline SDL_malloc_func s_malloc = nullptr;
            static inline SDL_calloc_func s_calloc = nullptr;
            static inline SDL_realloc_func s_realloc = nullptr;
            static inline SDL_free_func s_free = nullptr;
            static inline bool s_counting = false;
            static inline std::mutex s_mutex;
            static inline std::unordered_set <void*> s_blocks;
    };
}

TEST_SUITE("clipboard") {
    TEST_CASE("clipboard text operations") {
        // Initialize SDL (clipboard requires video subsystem)
        auto init = sdlpp::init(sdlpp::init_flags::video);
        if (init) {
            SUBCASE("set and get text") {
                const std::string test_text = "Hello, SDL++ clipboard!";
                
                // Set text
                auto result = sdlpp::clipboard::set_text(test_text);
                CHECK(result.has_value());
                
                // Get text back
                std::string retrieved = sdlpp::clipboard::get_text();
                CHECK(retrieved == test_text);
                
                // Check has_text
                CHECK(sdlpp::clipboard::has_text());
            }
            
            SUBCASE("empty text") {
                auto result = sdlpp::clipboard::set_text("");
                CHECK(result.has_value());
                
                std::string retrieved = sdlpp::clipboard::get_text();
                CHECK(retrieved.empty());
            }
            
            SUBCASE("unicode text") {
                const std::string unicode_text = reinterpret_cast<const char*>(u8"Hello 世界 🌍 émojis!");
                
                auto result = sdlpp::clipboard::set_text(unicode_text);
                CHECK(result.has_value());
                
                std::string retrieved = sdlpp::clipboard::get_text();
                CHECK(retrieved == unicode_text);
            }
            
            SUBCASE("clear clipboard") {
                // Set some text first
                [[maybe_unused]] auto r = sdlpp::clipboard::set_text("test");
                CHECK(sdlpp::clipboard::has_text());
                
                // Clear it
                auto result = sdlpp::clipboard::clear();
                CHECK(result.has_value());
                
                // Should have no text now
                CHECK(!sdlpp::clipboard::has_text());
            }
        }
    }
    
    TEST_CASE("primary selection operations") {
        auto init = sdlpp::init(sdlpp::init_flags::video);
        if (init) {
            SUBCASE("set and get primary selection") {
                const std::string test_text = "Primary selection text";
                
                // Set primary selection
                auto result = sdlpp::clipboard::set_primary_selection_text(test_text);
                // Note: May fail on non-X11 platforms
                if (result) {
                    std::string retrieved = sdlpp::clipboard::get_primary_selection_text();
                    CHECK(retrieved == test_text);
                    
                    CHECK(sdlpp::clipboard::has_primary_selection_text());
                }
            }
        }
    }
    
    TEST_CASE("clipboard MIME types") {
        auto init = sdlpp::init(sdlpp::init_flags::video);
        if (init) {
            SUBCASE("get MIME types for text") {
                // Set plain text
                [[maybe_unused]] auto r = sdlpp::clipboard::set_text("Test");
                
                auto types = sdlpp::clipboard::get_mime_types();
                CHECK(!types.empty());
                
                // Should at least have text/plain
                bool has_text_plain = false;
                for (const auto& type : types) {
                    if (type == "text/plain" || type == "text/plain;charset=utf-8") {
                        has_text_plain = true;
                        break;
                    }
                }
                CHECK(has_text_plain);
            }
            /*
            SUBCASE("check has_data for MIME type") {
                [[maybe_unused]] auto r = sdlpp::clipboard::set_text("Test");
                
                // Should have text/plain data
                CHECK(sdlpp::clipboard::has_data("text/plain"));
                
                // Should not have arbitrary type
                CHECK(!sdlpp::clipboard::has_data("application/octet-stream"));
            }
            */
        }
    }
    
    TEST_CASE("clipboard data operations") {
        auto init = sdlpp::init(sdlpp::init_flags::video);
        if (init) {
            SUBCASE("set and get binary data") {
                // Prepare test data
                const char* mime_types[] = {"application/octet-stream", "text/plain"};
                std::vector<uint8_t> binary_data = {0x01, 0x02, 0x03, 0x04, 0xFF};
                std::string text_data = "Plain text";
                
                std::span<const uint8_t> data_spans[] = {
                    {binary_data.data(), binary_data.size()},
                    {reinterpret_cast<const uint8_t*>(text_data.data()), text_data.size()}
                };
                
                // Set multiple formats
                auto result = sdlpp::clipboard::set_data(mime_types, data_spans, 2);
                CHECK(result.has_value());
                
                // Get binary data back
                auto retrieved_binary = sdlpp::clipboard::get_data("application/octet-stream");
                CHECK(retrieved_binary == binary_data);
                
                // Get text data back
                auto retrieved_text_data = sdlpp::clipboard::get_data("text/plain");
                std::string retrieved_text(retrieved_text_data.begin(), retrieved_text_data.end());
                CHECK(retrieved_text == text_data);
                
                // Check MIME types
                auto types = sdlpp::clipboard::get_mime_types();
                CHECK(types.size() >= 2);
            }
            
            SUBCASE("set HTML and plain text") {
                const char* mime_types[] = {"text/html", "text/plain"};
                std::string html = "<b>Bold text</b>";
                std::string plain = "Bold text";
                
                std::span<const uint8_t> data_spans[] = {
                    {reinterpret_cast<const uint8_t*>(html.data()), html.size()},
                    {reinterpret_cast<const uint8_t*>(plain.data()), plain.size()}
                };
                
                auto result = sdlpp::clipboard::set_data(mime_types, data_spans, 2);
                CHECK(result.has_value());
                
                // Should have both types
                CHECK(sdlpp::clipboard::has_data("text/html"));
                CHECK(sdlpp::clipboard::has_data("text/plain"));
                
                // Get HTML back
                auto html_data = sdlpp::clipboard::get_data("text/html");
                std::string retrieved_html(html_data.begin(), html_data.end());
                CHECK(retrieved_html == html);
            }
        }
    }
    
    TEST_CASE("clipboard data provider") {
        auto init = sdlpp::init(sdlpp::init_flags::video);
        if (init) {
            SUBCASE("lazy data generation") {
                struct provider_data {
                    int call_count = 0;
                    std::string generated_data;
                };
                
                provider_data pdata;
                
                auto data_callback = [](void* userdata, const char* mime_type, size_t* size) -> const void* {
                    auto* pd = static_cast<provider_data*>(userdata);
                    pd->call_count++;
                    
                    if (std::string(mime_type) == "text/plain") {
                        pd->generated_data = "Generated at call " + std::to_string(pd->call_count);
                        *size = pd->generated_data.size();
                        return pd->generated_data.data();
                    }
                    
                    return nullptr;
                };
                
                std::vector<std::string> types = {"text/plain", "text/custom"};
                auto result = sdlpp::clipboard::data_provider::set(
                    types, data_callback, nullptr, &pdata);
                CHECK(result.has_value());
                
                // Provider should not be called yet
                CHECK(pdata.call_count == 0);
                
                // Getting data should trigger the callback
                auto data = sdlpp::clipboard::get_data("text/plain");
                if (!data.empty()) {
                    // Callback may or may not be called depending on platform
                    std::string text(data.begin(), data.end());
                    MESSAGE("Retrieved: " << text);
                }
            }
        }
    }

    TEST_CASE("the clipboard's queries free what SDL allocated for them, with no data too") {
        auto init = sdlpp::init(sdlpp::init_flags::video);
        if (!init) {
            MESSAGE("no video driver: the clipboard is not tested");
            return;
        }
        REQUIRE(sdlpp::clipboard::clear().has_value());
        {
            const sdl_allocations counted;
            CHECK(sdlpp::clipboard::get_mime_types().empty()); // (SDL allocates the list of no types)
            CHECK(sdlpp::clipboard::get_text().empty());
            CHECK(sdlpp::clipboard::get_data("text/plain").empty());
            CHECK(sdlpp::clipboard::get_primary_selection_text().empty());
            CHECK(sdl_allocations::live() == 0);
        }
        REQUIRE(sdlpp::clipboard::set_text("some text").has_value());
        {
            const sdl_allocations counted;
            const std::vector <std::string> types = sdlpp::clipboard::get_mime_types();
            REQUIRE_FALSE(types.empty());
            CHECK(sdlpp::clipboard::get_text() == "some text");
            CHECK_FALSE(sdlpp::clipboard::get_data(types.front().c_str()).empty());
            CHECK(sdl_allocations::live() == 0);
        }
    }
}

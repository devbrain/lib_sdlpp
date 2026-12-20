#include <doctest/doctest.h>
#include <sdlpp/core/core.hh>
#include <sdlpp/detail/utf8_path.hh>
#include <sdlpp/io/async_io.hh>
#include <sdlpp/io/filesystem.hh>
#include <sdlpp/io/iostream.hh>
#include <sdlpp/io/storage.hh>
#include <sdlpp/system/platform.hh>
#include <sdlpp/system/shared_object.hh>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

// SDL takes and returns paths as UTF-8. The names below mix Cyrillic and Greek, which no single
// Windows ANSI code page holds, so on Windows a path converted through the narrow encoding
// comes out wrong (or throws) and these checks fail. Elsewhere the narrow encoding is UTF-8.

namespace {
    std::string as_utf8(std::u8string_view text) {
        return {text.begin(), text.end()};
    }

    const std::filesystem::path dir_name{u8"каталог_λ"};
    const std::filesystem::path file_name{u8"файл_λ.txt"};
    const std::filesystem::path other_name{u8"второй_λ.txt"};

    class temp_root {
        public:
            temp_root()
                : m_path(std::filesystem::temp_directory_path() /
                         ("sdlpp_utf8_" + std::to_string(std::rand()))) {
                std::filesystem::create_directories(m_path);
            }

            ~temp_root() {
                std::error_code ec;
                std::filesystem::remove_all(m_path, ec);
            }

            temp_root(const temp_root&) = delete;
            temp_root& operator=(const temp_root&) = delete;

            [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

        private:
            std::filesystem::path m_path;
    };
}

TEST_SUITE("utf8 paths") {
    TEST_CASE("the helpers convert between a path and UTF-8") {
        CHECK(sdlpp::detail::path_to_utf8(file_name) == as_utf8(u8"файл_λ.txt"));
        CHECK(sdlpp::detail::path_from_utf8(as_utf8(u8"файл_λ.txt")) == file_name);

        const std::filesystem::path nested = dir_name / file_name;
        CHECK(sdlpp::detail::path_from_utf8(sdlpp::detail::path_to_utf8(nested)) == nested);
        CHECK(sdlpp::detail::path_to_utf8({}).empty());
        CHECK(sdlpp::detail::path_from_utf8("").empty());
    }

    TEST_CASE("SDL gets and returns non-ASCII paths as UTF-8") {
        auto init = sdlpp::init(sdlpp::init_flags::none);
        REQUIRE(init);

        temp_root root;
        const std::filesystem::path dir = root.path() / dir_name;

        SUBCASE("filesystem calls") {
            REQUIRE(sdlpp::filesystem::create_directory(dir).has_value());
            CHECK(std::filesystem::is_directory(dir));

            std::ofstream{dir / file_name} << "text";

            auto info = sdlpp::filesystem::get_path_info(dir / file_name);
            REQUIRE(info.has_value());
            CHECK(info->type == sdlpp::path_type::file);

            auto globbed = sdlpp::filesystem::glob_directory(dir);
            REQUIRE(globbed.has_value());
            const auto names = globbed->to_vector();
            REQUIRE(names.size() == 1);
            CHECK(names.front() == file_name);

            REQUIRE(sdlpp::filesystem::copy_file(dir / file_name, dir / other_name).has_value());
            CHECK(std::filesystem::is_regular_file(dir / other_name));
            REQUIRE(sdlpp::filesystem::remove_path(dir / other_name).has_value());
            CHECK_FALSE(std::filesystem::exists(dir / other_name));
            REQUIRE(sdlpp::filesystem::rename_path(dir / file_name, dir / other_name).has_value());
            CHECK(std::filesystem::is_regular_file(dir / other_name));
        }

        SUBCASE("iostream, from a path and from a UTF-8 string") {
            std::filesystem::create_directories(dir);
            std::ofstream{dir / file_name} << "text";

            CHECK(sdlpp::open_file(dir / file_name, sdlpp::file_mode::read).has_value());
            CHECK(sdlpp::open_file(sdlpp::detail::path_to_utf8(dir / file_name),
                                   sdlpp::file_mode::read).has_value());
        }

        SUBCASE("async I/O, from a path and from a UTF-8 string") {
            std::filesystem::create_directories(dir);
            std::ofstream{dir / file_name} << "text";
            auto queue = sdlpp::async_io_queue::create();
            REQUIRE(queue.has_value());

            CHECK(sdlpp::async_io::open_file(dir / file_name, sdlpp::file_mode::read, *queue).has_value());
            CHECK(sdlpp::async_io::open_file(sdlpp::detail::path_to_utf8(dir / file_name),
                                             sdlpp::file_mode::read, *queue).has_value());
        }

        SUBCASE("file storage root") {
            std::filesystem::create_directories(dir);
            auto stor = sdlpp::storage::open_file(dir);
            REQUIRE(stor.has_value());
            REQUIRE(stor->write_file("a.txt", std::string_view("a")));
            CHECK(std::filesystem::is_regular_file(dir / "a.txt"));
        }

        SUBCASE("a folder SDL makes and names") {
            auto pref = sdlpp::filesystem::get_pref_path("sdlpp_test", as_utf8(u8"приложение_λ"));
            REQUIRE(pref.has_value());
            CHECK(std::filesystem::is_directory(*pref));
            CHECK(pref->parent_path().filename() == std::filesystem::path(u8"приложение_λ"));

            const std::filesystem::path same = sdlpp::directories::get_pref_path(
                "sdlpp_test", as_utf8(u8"приложение_λ"));
            CHECK(same == *pref);

            std::error_code ec;
            std::filesystem::remove(*pref, ec);
        }
    }

    TEST_CASE("a string name that is not UTF-8 is an error, not a crash") {
        // The string overloads hand the text to SDL as it is. Converting it to a path first
        // throws on Windows, which in a noexcept call ends the program.
        const std::string not_utf8 = "\xff\xfe_missing.txt";
        CHECK_FALSE(sdlpp::open_file(not_utf8, sdlpp::file_mode::read).has_value());
        auto queue = sdlpp::async_io_queue::create();
        REQUIRE(queue.has_value());
        CHECK_FALSE(sdlpp::async_io::open_file(not_utf8, sdlpp::file_mode::read, *queue).has_value());
        CHECK_FALSE(sdlpp::shared_object::load(not_utf8.c_str()).has_value());
    }

    TEST_CASE("filesystem::glob_directory reports SDL's failure") {
        auto init = sdlpp::init(sdlpp::init_flags::none);
        REQUIRE(init);

        temp_root root;
        auto missing = sdlpp::filesystem::glob_directory(root.path() / "no_such_dir");
        CHECK_FALSE(missing.has_value());
    }
}

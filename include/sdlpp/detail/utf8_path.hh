/**
 * @file utf8_path.hh
 * @brief Path conversions at the SDL boundary
 *
 * SDL takes and returns file paths as UTF-8 on every platform. std::filesystem::path's
 * narrow string(), and its constructor from a char string, use the native narrow encoding
 * instead, which on Windows is the ANSI code page: non-ASCII names come out wrong there, and
 * MSVC throws on characters the code page cannot hold. Every path that crosses into or out
 * of SDL goes through these two functions.
 */
#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace sdlpp::detail {
    /**
     * @brief A path as the UTF-8 string SDL expects
     */
    [[nodiscard]] inline std::string path_to_utf8(const std::filesystem::path& path) {
        const std::u8string utf8 = path.u8string();
        return {reinterpret_cast <const char*>(utf8.data()), utf8.size()};
    }

    /**
     * @brief A path from a UTF-8 string SDL returned
     */
    [[nodiscard]] inline std::filesystem::path path_from_utf8(std::string_view utf8) {
        return std::filesystem::path(
            std::u8string_view(reinterpret_cast <const char8_t*>(utf8.data()), utf8.size()));
    }
} // namespace sdlpp::detail

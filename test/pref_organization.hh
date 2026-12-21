//
// The tests' own organization under SDL's pref root (~/.local/share on Linux, %APPDATA% on
// Windows, ~/Library/Application Support on macOS), so that a test run leaves nothing in the
// user's data folder.
//

#pragma once

#include <sdlpp/io/filesystem.hh>

#include <chrono>
#include <filesystem>
#include <random>
#include <string>
#include <system_error>

namespace sdlpp::test {
    /// An organization name no other program uses, for get_pref_path() and storage::open_user().
    /// Everything SDL made under it is removed when the object goes.
    class pref_organization {
        public:
            pref_organization()
                : m_name("sdlpp_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())
                         + "_" + std::to_string(std::random_device{}())) {
            }

            ~pref_organization() {
                // SDL makes <root>/<organization>/<application>/: one more application finds the
                // organization's folder without spelling the platform's root.
                const auto probe = sdlpp::filesystem::get_pref_path(m_name, "probe");
                if (!probe) {
                    return;
                }
                const std::filesystem::path folder = probe->parent_path().parent_path();
                if (folder.filename() == m_name) {
                    std::error_code ec;
                    std::filesystem::remove_all(folder, ec);
                }
            }

            pref_organization(const pref_organization&) = delete;
            pref_organization& operator=(const pref_organization&) = delete;

            [[nodiscard]] const std::string& name() const noexcept { return m_name; }

        private:
            std::string m_name;
    };
}

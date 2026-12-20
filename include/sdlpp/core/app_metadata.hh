//
// Created by igor on 20/12/2026.
//

#pragma once

/**
 * @file app_metadata.hh
 * @brief The application's metadata (SDL_init.h): its name, version, creator and the rest.
 *
 * The window system and the OS show these: an "About" box, the audio mixer's name for the
 * app's streams, the app's identity on Wayland and X11 (read when a window is made). SDL keeps
 * them as global properties, so SDL_Quit() forgets them: set them again before each SDL_Init()
 * or, at the latest, before the first window.
 */

#include <sdlpp/core/sdl.hh>
#include <sdlpp/core/error.hh>
#include <sdlpp/detail/expected.hh>

#include <optional>
#include <string>

namespace sdlpp {
    /// @brief The application metadata properties SDL knows (SDL_PROP_APP_METADATA_*).
    enum class app_metadata_property {
        name,       ///< The human-readable name ("My Game 2: Bad Guy's Revenge!").
        version,    ///< The version ("1.0.0beta5", or a git hash).
        identifier, ///< A unique string in reverse-domain format ("com.example.mygame2").
        creator,    ///< The developer or organization ("MojoWorkshop, LLC").
        copyright,  ///< The copyright notice ("Copyright (c) 2024 MojoWorkshop, LLC").
        url,        ///< A URL to the app on the web.
        type        ///< "game", "mediaplayer" or "application" (the default).
    };

    namespace detail {
        [[nodiscard]] constexpr const char* app_metadata_key(app_metadata_property p) noexcept {
            switch (p) {
                case app_metadata_property::name: return SDL_PROP_APP_METADATA_NAME_STRING;
                case app_metadata_property::version: return SDL_PROP_APP_METADATA_VERSION_STRING;
                case app_metadata_property::identifier: return SDL_PROP_APP_METADATA_IDENTIFIER_STRING;
                case app_metadata_property::creator: return SDL_PROP_APP_METADATA_CREATOR_STRING;
                case app_metadata_property::copyright: return SDL_PROP_APP_METADATA_COPYRIGHT_STRING;
                case app_metadata_property::url: return SDL_PROP_APP_METADATA_URL_STRING;
                case app_metadata_property::type: return SDL_PROP_APP_METADATA_TYPE_STRING;
            }
            return nullptr;
        }
    }

    /**
     * @brief Set the name, version and identifier at once (SDL_SetAppMetadata).
     * @return An error when SDL refuses.
     */
    inline expected <void, std::string> set_app_metadata(const std::string& name, const std::string& version,
                                                         const std::string& identifier) {
        if (!SDL_SetAppMetadata(name.c_str(), version.c_str(), identifier.c_str())) {
            return make_unexpectedf(get_error());
        }
        return {};
    }

    /**
     * @brief Set one property (SDL_SetAppMetadataProperty).
     * @return An error for a value outside the enum, or when SDL refuses.
     */
    inline expected <void, std::string> set_app_metadata_property(app_metadata_property property,
                                                                  const std::string& value) {
        const char* key = detail::app_metadata_key(property);
        if (!key) {
            return make_unexpectedf("Invalid app metadata property");
        }
        if (!SDL_SetAppMetadataProperty(key, value.c_str())) {
            return make_unexpectedf(get_error());
        }
        return {};
    }

    /**
     * @brief Clear one property, so SDL's default applies again (SDL_SetAppMetadataProperty
     *        with NULL).
     * @return An error for a value outside the enum, or when SDL refuses.
     */
    inline expected <void, std::string> clear_app_metadata_property(app_metadata_property property) {
        const char* key = detail::app_metadata_key(property);
        if (!key) {
            return make_unexpectedf("Invalid app metadata property");
        }
        if (!SDL_SetAppMetadataProperty(key, nullptr)) {
            return make_unexpectedf(get_error());
        }
        return {};
    }

    /**
     * @brief One property as SDL reports it (SDL_GetAppMetadataProperty): the value set, else
     *        what a hint gives (SDL_HINT_APP_NAME, SDL_HINT_APP_ID), else SDL's default (the
     *        executable's name, else "SDL Application", for the name; "application" for the
     *        type); nullopt when there is none.
     */
    [[nodiscard]] inline std::optional <std::string> get_app_metadata_property(app_metadata_property property) {
        const char* key = detail::app_metadata_key(property);
        if (!key) {
            return std::nullopt;
        }
        const char* value = SDL_GetAppMetadataProperty(key);
        if (!value) {
            return std::nullopt;
        }
        return std::string(value);
    }
}

//
// The application's metadata (core/app_metadata.hh): SDL keeps it as global properties.
//

#include <doctest/doctest.h>

#include <sdlpp/core/app_metadata.hh>

#include <initializer_list>
#include <string>
#include <utility>

using namespace sdlpp;

namespace {
    // Clears what a case set, so SDL's defaults apply to the next one.
    struct metadata_reset {
        ~metadata_reset() {
            for (const auto p : {app_metadata_property::name, app_metadata_property::version,
                                 app_metadata_property::identifier, app_metadata_property::creator,
                                 app_metadata_property::copyright, app_metadata_property::url,
                                 app_metadata_property::type}) {
                static_cast <void>(clear_app_metadata_property(p));
            }
        }
    };
}

TEST_SUITE("app_metadata") {
    TEST_CASE("each property is set and read back") {
        metadata_reset reset;
        const std::initializer_list <std::pair <app_metadata_property, const char*>> values{
            {app_metadata_property::name, "Brix"},
            {app_metadata_property::version, "1.2.3"},
            {app_metadata_property::identifier, "org.example.brix"},
            {app_metadata_property::creator, "Example Org"},
            {app_metadata_property::copyright, "Copyright (c) 2026 Example Org"},
            {app_metadata_property::url, "https://example.org/brix"},
            {app_metadata_property::type, "game"},
        };
        for (const auto& [property, value] : values) {
            CAPTURE(value);
            const auto set = set_app_metadata_property(property, value);
            INFO((set ? std::string() : set.error()));
            REQUIRE(set.has_value());
            CHECK(get_app_metadata_property(property) == std::string(value));
        }
    }

    TEST_CASE("set_app_metadata sets the name, version and identifier") {
        metadata_reset reset;
        const auto set = set_app_metadata("Neutrino Game", "0.9", "org.example.game");
        INFO((set ? std::string() : set.error()));
        REQUIRE(set.has_value());
        CHECK(get_app_metadata_property(app_metadata_property::name) == std::string("Neutrino Game"));
        CHECK(get_app_metadata_property(app_metadata_property::version) == std::string("0.9"));
        CHECK(get_app_metadata_property(app_metadata_property::identifier) == std::string("org.example.game"));
    }

    TEST_CASE("a cleared property falls back to SDL's default") {
        metadata_reset reset;
        const auto set = set_app_metadata_property(app_metadata_property::type, "mediaplayer");
        INFO((set ? std::string() : set.error()));
        REQUIRE(set.has_value());
        REQUIRE(clear_app_metadata_property(app_metadata_property::type).has_value());
        CHECK(get_app_metadata_property(app_metadata_property::type) == std::string("application"));
    }

    TEST_CASE("a property outside the enum is refused") {
        const auto bad = static_cast <app_metadata_property>(99);
        const auto set = set_app_metadata_property(bad, "x");
        REQUIRE_FALSE(set.has_value());
        CHECK(set.error() == "Invalid app metadata property");
        CHECK_FALSE(clear_app_metadata_property(bad).has_value());
        CHECK_FALSE(get_app_metadata_property(bad).has_value());
    }
}

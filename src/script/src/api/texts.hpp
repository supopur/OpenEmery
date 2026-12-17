#pragma once
// Internal: the text a script means when it passes a name where the interface shows text
// (ticker, hint and help windows, mission comments and objectives). docs/sim.md "Script texts".
//
// The name is looked up in the game's text tables (the host's `set_game_string`: the tables of
// Specs/metastrings.xml, the mod's own files over the base game's, so a mod's entry wins). A
// name with no entry is shown as it is (**likely**: scripts also pass plain text). Free of CINT.

#include "host_hooks.hpp"

#include <cctype>
#include <string>
#include <string_view>
#include <utility>

namespace oe::legacy_api::texts {

namespace detail {

inline bool starts_with_ci(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) != prefix[i]) {
            return false;
        }
    }
    return true;
}

inline bool ends_with_ci(std::string_view s, std::string_view suffix) {
    return starts_with_ci(s.size() >= suffix.size() ? s.substr(s.size() - suffix.size()) : std::string_view{},
                          suffix);
}

} // namespace detail

// A virtual path of a game file ("mod:Lang/de/Melder/EVENT_FEU1", "base:..."), or a media file
// by its extension. KH passes the caller's video this way (`Mission::PlayComment`, and the same
// name to the ticker); the original plays the video (`.mpg`) and shows its title, which the
// mod keeps in a text table under the path itself.
inline bool is_media_path(std::string_view name) {
    for (const char* device : {"mod:", "base:", "lang:", "data:"}) {
        if (detail::starts_with_ci(name, device)) {
            return true;
        }
    }
    for (const char* ext : {".mpg", ".mpeg", ".avi", ".wmv", ".bik", ".ogv", ".wav", ".ogg"}) {
        if (detail::ends_with_ci(name, ext)) {
            return true;
        }
    }
    return false;
}

// The text of `name`: its table entry (a media path also by itself without the extension),
// else the name as it is. A media path with no entry gives "": it is a file, not text, and is
// never shown (**likely**; **unknown** what the original does for one that has no title).
inline std::string resolve(std::string_view name) {
    if (name.empty()) {
        return {};
    }
    if (auto found = script::detail::game_string(name)) {
        return std::move(*found);
    }
    if (is_media_path(name)) {
        const std::size_t slash = name.find_last_of("/\\:");
        const std::size_t dot = name.rfind('.');
        if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) {
            if (auto found = script::detail::game_string(name.substr(0, dot))) {
                return std::move(*found);
            }
        }
        return {};
    }
    return std::string(name);
}

inline std::string resolve(const char* name) { return name ? resolve(std::string_view(name)) : std::string(); }

} // namespace oe::legacy_api::texts

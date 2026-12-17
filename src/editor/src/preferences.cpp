#include "oe/editor/preferences.hpp"

#include "oe/editor/file_io.hpp"

#include <charconv>
#include <fstream>
#include <iterator>

namespace oe::editor {
namespace {

// Window sizes outside this are a damaged file, not a wish.
constexpr std::uint32_t kMinWindow = 320, kMaxWindow = 16384;

std::string_view trim(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
}

struct SizeKey {
    std::string_view name;
    std::uint32_t Preferences::* member;
};
struct FlagKey {
    std::string_view name;
    bool Preferences::* member;
};
constexpr SizeKey kSizes[] = {{"window_width", &Preferences::window_width},
                              {"window_height", &Preferences::window_height}};
constexpr FlagKey kFlags[] = {{"show_viewport", &Preferences::show_viewport},
                              {"show_outliner", &Preferences::show_outliner},
                              {"show_inspector", &Preferences::show_inspector},
                              {"show_assets", &Preferences::show_assets},
                              {"show_log", &Preferences::show_log},
                              {"show_history", &Preferences::show_history},
                              {"emulate_numpad", &Preferences::emulate_numpad},
                              {"orbit_trackball", &Preferences::orbit_trackball},
                              {"zoom_to_pointer", &Preferences::zoom_to_pointer},
                              {"orbit_selection", &Preferences::orbit_selection},
                              {"auto_depth", &Preferences::auto_depth},
                              {"smooth_views", &Preferences::smooth_views}};

constexpr std::string_view kNavigation[] = {"auto", "touchpad", "mouse"}; // as the enum

} // namespace

void Preferences::add_recent_mod(const std::string& folder) {
    std::erase(recent_mods, folder);
    recent_mods.insert(recent_mods.begin(), folder);
    if (recent_mods.size() > kRecentMods) {
        recent_mods.resize(kRecentMods);
    }
}

Preferences parse_preferences(std::string_view text) {
    Preferences out;
    while (!text.empty()) {
        const auto end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) {
            continue;
        }
        const std::string_view key = trim(line.substr(0, equals));
        const std::string_view value = trim(line.substr(equals + 1));
        if (key == "navigation") {
            for (std::size_t i = 0; i < std::size(kNavigation); ++i) {
                if (value == kNavigation[i]) {
                    out.navigation = static_cast<Navigation>(i);
                }
            }
        } else if (key == "game_dir") {
            out.game_dir = value;
        } else if (key == "recent_mod" && !value.empty() &&
                   out.recent_mods.size() < Preferences::kRecentMods) {
            out.recent_mods.emplace_back(value);
        } else if (key == "writable_legacy_mod" && !value.empty() &&
                   out.writable_legacy_mods.size() < Preferences::kWritableMods) {
            out.writable_legacy_mods.emplace_back(value);
        }
        for (const auto& k : kSizes) {
            std::uint32_t n = 0;
            const auto r = std::from_chars(value.data(), value.data() + value.size(), n);
            if (key == k.name && r.ec == std::errc{} && r.ptr == value.data() + value.size() &&
                n >= kMinWindow && n <= kMaxWindow) {
                out.*k.member = n;
            }
        }
        for (const auto& k : kFlags) {
            if (key == k.name && (value == "true" || value == "false")) {
                out.*k.member = value == "true";
            }
        }
    }
    return out;
}

std::string write_preferences(const Preferences& preferences) {
    std::string out;
    for (const auto& k : kSizes) {
        out += std::string(k.name) + " = " + std::to_string(preferences.*k.member) + "\n";
    }
    for (const auto& k : kFlags) {
        out += std::string(k.name) + " = " + (preferences.*k.member ? "true" : "false") + "\n";
    }
    out +=
        "navigation = " + std::string(kNavigation[static_cast<std::size_t>(preferences.navigation)]) + "\n";
    // A path with a line break cannot be kept in a file of lines.
    const auto line = [&out](std::string_view key, const std::string& value) {
        if (!value.empty() && value.find_first_of("\r\n") == std::string::npos) {
            out += std::string(key) + " = " + value + "\n";
        }
    };
    line("game_dir", preferences.game_dir);
    for (const auto& mod : preferences.recent_mods) {
        line("recent_mod", mod);
    }
    for (const auto& mod : preferences.writable_legacy_mods) {
        line("writable_legacy_mod", mod);
    }
    return out;
}

Preferences load_preferences(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return {};
    }
    std::string text;
    // The file is a few hundred bytes; do not read something huge that is in its place.
    text.resize(64 * 1024);
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return parse_preferences(text);
}

Result<void> save_preferences(const std::filesystem::path& file, const Preferences& preferences) {
    const std::string text = write_preferences(preferences);
    return write_file_atomic(file, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

} // namespace oe::editor

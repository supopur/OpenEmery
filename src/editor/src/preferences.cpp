#include "oe/editor/preferences.hpp"

#include "oe/editor/file_io.hpp"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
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
struct TextKey {
    std::string_view name;
    std::string Preferences::* member;
};
struct NumberKey {
    std::string_view name;
    std::uint32_t Preferences::* member;
    std::uint32_t max;
};
struct RealKey {
    std::string_view name;
    float Preferences::* member;
    float min = 1e-6f;
    float max = 1000.0f;
};
constexpr TextKey kTexts[] = {{"game_dir", &Preferences::game_dir},
                              {"last_project", &Preferences::last_project},
                              {"last_map", &Preferences::last_map},
                              {"last_prototype", &Preferences::last_prototype},
                              {"asset_folder", &Preferences::asset_folder}};
constexpr NumberKey kNumbers[] = {{"tool", &Preferences::tool, 3},
                                  {"asset_kinds", &Preferences::asset_kinds, 63},
                                  {"asset_from", &Preferences::asset_from, 2}};
constexpr RealKey kReals[] = {{"grid_m", &Preferences::grid_m},
                              {"angle_degrees", &Preferences::angle_degrees},
                              {"asset_icon", &Preferences::asset_icon},
                              {"ui_scale", &Preferences::ui_scale, 0.5f, 3.0f}};
constexpr FlagKey kFlags[] = {{"last_was_map", &Preferences::last_was_map},
                              {"tool_local", &Preferences::tool_local},
                              {"tool_snap", &Preferences::tool_snap},
                              {"tool_follow", &Preferences::tool_follow},
                              {"tool_grid", &Preferences::tool_grid},
                              {"roads_advanced", &Preferences::roads_advanced},
                              {"show_outliner", &Preferences::show_outliner},
                              {"show_inspector", &Preferences::show_inspector},
                              {"show_assets", &Preferences::show_assets},
                              {"show_log", &Preferences::show_log},
                              {"asset_folders", &Preferences::asset_folders},
                              {"emulate_numpad", &Preferences::emulate_numpad},
                              {"orbit_trackball", &Preferences::orbit_trackball},
                              {"zoom_to_pointer", &Preferences::zoom_to_pointer},
                              {"orbit_selection", &Preferences::orbit_selection},
                              {"auto_depth", &Preferences::auto_depth},
                              {"smooth_views", &Preferences::smooth_views}};

constexpr std::string_view kNavigation[] = {"auto", "touchpad", "mouse"}; // as the enum

} // namespace

std::string Preferences::camera(const std::string& path) const {
    for (const std::string& line : cameras) {
        std::size_t at = 0;
        for (int i = 0; i < 9 && at != std::string::npos; ++i) {
            at = line.find(' ', at);
            at = at == std::string::npos ? at : at + 1;
        }
        if (at != std::string::npos && line.compare(at, std::string::npos, path) == 0) {
            return line.substr(0, at);
        }
    }
    return {};
}

void Preferences::set_camera(const std::string& path, const std::string& numbers) {
    if (const std::string old = camera(path); !old.empty()) {
        std::erase(cameras, old + path);
    }
    cameras.insert(cameras.begin(), numbers + path);
    if (cameras.size() > kCameras) {
        cameras.resize(kCameras);
    }
}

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
        } else if (key == "camera" && !value.empty() && out.cameras.size() < Preferences::kCameras) {
            out.cameras.emplace_back(value);
        } else if (key == "recent_mod" && !value.empty() &&
                   out.recent_mods.size() < Preferences::kRecentMods) {
            out.recent_mods.emplace_back(value);
        }
        for (const auto& k : kTexts) {
            if (key == k.name) {
                out.*k.member = value;
            }
        }
        for (const auto& k : kNumbers) {
            std::uint32_t n = 0;
            const auto r = std::from_chars(value.data(), value.data() + value.size(), n);
            if (key == k.name && r.ec == std::errc{} && r.ptr == value.data() + value.size() && n <= k.max) {
                out.*k.member = n;
            }
        }
        for (const auto& k : kReals) {
            // strtof: libc++ has no from_chars for floats.
            const std::string digits(value);
            char* stop = nullptr;
            const float n = std::strtof(digits.c_str(), &stop);
            if (key == k.name && !digits.empty() && stop == digits.c_str() + digits.size() &&
                std::isfinite(n) && n >= k.min && n <= k.max) {
                out.*k.member = n;
            }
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
    for (const auto& k : kTexts) {
        line(k.name, preferences.*k.member);
    }
    for (const auto& k : kNumbers) {
        out += std::string(k.name) + " = " + std::to_string(preferences.*k.member) + "\n";
    }
    for (const auto& k : kReals) {
        char text[32];
        std::snprintf(text, sizeof text, "%g", static_cast<double>(preferences.*k.member));
        out += std::string(k.name) + " = " + text + "\n";
    }
    for (const auto& saved : preferences.cameras) {
        line("camera", saved);
    }
    for (const auto& mod : preferences.recent_mods) {
        line("recent_mod", mod);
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

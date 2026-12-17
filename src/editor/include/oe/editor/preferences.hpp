#pragma once
// What the editor remembers for its user besides the window layout (which ImGui keeps):
// a file of `key = value` lines in the user's preference folder.

#include "oe/core/result.hpp"
#include "oe/editor/navigation.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

struct Preferences {
    std::uint32_t window_width = 1600, window_height = 900;
    bool show_viewport = true, show_outliner = true, show_inspector = true, show_assets = true,
         show_log = true, show_history = true;
    // The number row works as Blender's numpad (views); MacBooks have none.
#ifdef __APPLE__
    bool emulate_numpad = true;
#else
    bool emulate_numpad = false;
#endif
    Navigation navigation = Navigation::Auto;
    // How the viewport's camera behaves (viewport_controller.hpp's options).
    bool orbit_trackball = false, zoom_to_pointer = false, orbit_selection = false, auto_depth = false,
         smooth_views = true;
    std::string game_dir;                 // the base game's folder, as last given (UTF-8)
    std::vector<std::string> recent_mods; // mod folders, the latest first (UTF-8)
    // Legacy mod folders the editor may write into (UTF-8). Only the user adds to it, in the file.
    std::vector<std::string> writable_legacy_mods;

    static constexpr std::size_t kRecentMods = 8;
    static constexpr std::size_t kWritableMods = 64;
    void add_recent_mod(const std::string& folder);

    bool operator==(const Preferences&) const = default;
};

// Unknown keys and values that make no sense keep the default: an old, a newer or a damaged file
// never stops the editor.
Preferences parse_preferences(std::string_view text);
std::string write_preferences(const Preferences& preferences);

// A missing or unreadable file gives the defaults.
Preferences load_preferences(const std::filesystem::path& file);
// Writes a temporary file beside `file` and renames it over, so the old one is never half written.
Result<void> save_preferences(const std::filesystem::path& file, const Preferences& preferences);

} // namespace oe::editor

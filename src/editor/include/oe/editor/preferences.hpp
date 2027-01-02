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
    bool show_outliner = true, show_inspector = true, show_assets = true, show_log = false;
    bool asset_folders = true; // the asset browser browses folders; off: it searches
    // The number row works as Blender's numpad (views); many laptops have none.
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

    // What was open last and how the tools and the asset browser were set.
    std::string last_project, last_map, last_prototype; // UTF-8; the last two are vfs paths
    bool last_was_map = true;
    std::uint32_t tool = 1; // editor::Tool
    bool tool_local = false, tool_snap = false, tool_follow = true, tool_grid = false;
    bool roads_advanced = false; // the road tools' mode
    float grid_m = 1, angle_degrees = 15;
    std::uint32_t asset_kinds = 63, asset_from = 0;
    std::string asset_folder;
    float asset_icon = 6; // the size of the asset browser's pictures, in text heights
    float ui_scale = 1.0f; // interface scale on top of the display's DPI scale
    // "<numbers> <path>", the latest first: where the camera was left in each view.
    std::vector<std::string> cameras;

    static constexpr std::size_t kCameras = 16;
    // The numbers kept for `path`, or "". `numbers` is nine of them and a space.
    std::string camera(const std::string& path) const;
    void set_camera(const std::string& path, const std::string& numbers);

    static constexpr std::size_t kRecentMods = 8;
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

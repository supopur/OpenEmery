#include "oe/editor/preferences.hpp"

#include <doctest/doctest.h>

#include <filesystem>

using namespace oe::editor;

TEST_CASE("editor preferences survive writing and reading") {
    Preferences p;
    p.window_width = 1920;
    p.window_height = 1080;
    p.show_outliner = false;
    p.show_log = true;
    p.last_map = "mod:Maps/a b.e4m";
    p.last_was_map = false;
    p.tool = 2;
    p.grid_m = 0.25f;
    p.roads_advanced = true;
    p.asset_icon = 8.5f;
    p.ui_scale = 1.25f;
    p.set_camera("mod:Maps/a b.e4m", "1 2 3 4 0 0 0 1 0 ");
    p.set_camera("mod:Maps/a b.e4m", "5 2 3 4 0 0 0 1 0 ");
    CHECK(p.cameras.size() == 1);
    CHECK(p.camera("mod:Maps/a b.e4m") == "5 2 3 4 0 0 0 1 0 ");
    CHECK(p.camera("b.e4m").empty());
    p.recent_mods = {"/mods/kh", "/mods/a = b"};
    CHECK(parse_preferences(write_preferences(p)) == p);
}

TEST_CASE("editor preferences keep the defaults for what a damaged file says") {
    const Preferences defaults;
    CHECK(parse_preferences("") == defaults);
    CHECK(parse_preferences("window_width = -5\nwindow_height = 99999999\nshow_log = maybe\n"
                            "ui_scale = 0.1\nui_scale = 5\nui_scale = nan\n"
                            "unknown = 1\nwindow_width\n=\nwindow_width = 800x\n") == defaults);
    CHECK(parse_preferences("  window_width=800\r\nshow_log = false\r\n").window_width == 800);
}

TEST_CASE("editor preferences are saved over the old file") {
    const auto file = std::filesystem::temp_directory_path() / "oe-test-editor-preferences.ini";
    std::filesystem::remove(file);
    CHECK(load_preferences(file) == Preferences{});
    Preferences p;
    p.show_assets = false;
    REQUIRE(save_preferences(file, p));
    p.window_width = 1024;
    REQUIRE(save_preferences(file, p));
    CHECK(load_preferences(file) == p);
    std::filesystem::remove(file);
}

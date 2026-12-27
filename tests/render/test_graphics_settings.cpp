#include "oe/render/graphics_settings.hpp"

#include <string_view>
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {

// A folder of our own that is removed when the test ends.
struct TempFolder {
    std::filesystem::path path;
    TempFolder() {
        std::random_device random;
        path = std::filesystem::temp_directory_path() / ("oe_graphics_test_" + std::to_string(random()));
        std::filesystem::create_directories(path);
    }
    ~TempFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

GraphicsSettingsFile read_ok(const std::string& text) {
    auto read = read_graphics_settings(text);
    REQUIRE(read.ok());
    return *read;
}

} // namespace

TEST_CASE("graphics tier names parse and print, without case") {
    for (const GraphicsTier tier : kGraphicsTiers) {
        CHECK(parse_graphics_tier(to_string(tier)) == tier);
    }
    CHECK(parse_graphics_tier("Ultra") == GraphicsTier::Ultra);
    CHECK(parse_graphics_tier("LOW") == GraphicsTier::Low);
    CHECK_FALSE(parse_graphics_tier("").has_value());
    CHECK_FALSE(parse_graphics_tier("max").has_value());
    CHECK_FALSE(parse_graphics_tier("low ").has_value());
}

TEST_CASE("graphics tiers: Low is SMAA alone, Medium and up add MSAA, High is the default") {
    using Smaa = AntiAliasingSettings::Smaa;
    const GraphicsSettings low = GraphicsSettings::for_tier(GraphicsTier::Low);
    CHECK(low.tier == GraphicsTier::Low);
    CHECK(low.anti_aliasing.msaa_samples == 1);
    CHECK(low.anti_aliasing.smaa == Smaa::Low);
    CHECK(low.resolution.scale < 1); // the scene is drawn smaller; everywhere else at full size
    CHECK(GraphicsSettings{}.resolution.scale == 1);

    std::uint32_t samples = 1;
    for (const GraphicsTier tier : {GraphicsTier::Medium, GraphicsTier::High, GraphicsTier::Ultra}) {
        const GraphicsSettings g = GraphicsSettings::for_tier(tier);
        CHECK(g.tier == tier);
        CHECK(g.anti_aliasing.msaa_samples >= 2);
        CHECK(g.anti_aliasing.msaa_samples >= samples);
        CHECK(g.anti_aliasing.smaa != Smaa::Off);
        samples = g.anti_aliasing.msaa_samples;
    }
    // A struct built without a tier is the High tier.
    CHECK(write_graphics_settings(GraphicsSettings{}) ==
          write_graphics_settings(GraphicsSettings::for_tier(GraphicsTier::High)));
}

TEST_CASE("graphics tiers: Low costs no more than High, Ultra no less") {
    const GraphicsSettings low = GraphicsSettings::for_tier(GraphicsTier::Low);
    const GraphicsSettings high = GraphicsSettings::for_tier(GraphicsTier::High);
    const GraphicsSettings ultra = GraphicsSettings::for_tier(GraphicsTier::Ultra);
    CHECK(low.shadows.sun <= high.shadows.sun);
    CHECK_FALSE(low.shadows.light_shadows);
    CHECK(low.lights.bloom_levels <= high.lights.bloom_levels);
    CHECK(low.lights.fog_divide >= high.lights.fog_divide);
    CHECK(low.water.quality <= high.water.quality);
    CHECK(low.fire.quality <= high.fire.quality);
    CHECK(low.night_windows.density <= high.night_windows.density);
    CHECK(ultra.lights.fog_divide <= high.lights.fog_divide);
    CHECK(ultra.fire.budget_high >= high.fire.budget_high);
    CHECK(ultra.night_windows.density >= high.night_windows.density);
    CHECK(low.combat.max_drops <= high.combat.max_drops);
    CHECK(low.combat.budget <= high.combat.budget);
    CHECK(ultra.combat.max_pools >= high.combat.max_pools);
    CHECK(low.combat.blood); // blood is content, not cost: on at every tier
}

TEST_CASE("graphics settings are Custom when a field differs from the tier") {
    for (const GraphicsTier tier : kGraphicsTiers) {
        GraphicsSettings g = GraphicsSettings::for_tier(tier);
        CHECK_FALSE(g.is_custom());
        g.lights.bloom = g.lights.bloom + 0.5f;
        CHECK(g.is_custom());
        g = GraphicsSettings::for_tier(tier);
        // What no preset chooses is kept by one and does not make it custom.
        g.rays.mode = RayMode::Cpu;
        g.style = SceneStyle::Photographic;
        g.look_preset = LookPreset::Film;
        CHECK_FALSE(g.is_custom());
        CHECK(g.with_tier(GraphicsTier::Low).look_preset == LookPreset::Film);
        CHECK(g.with_tier(GraphicsTier::Low).rays == g.rays);
        CHECK(g.with_tier(GraphicsTier::Low).style == g.style);
        g = GraphicsSettings::for_tier(tier);
        g.shadows.light_shadows = !g.shadows.light_shadows;
        CHECK(g.is_custom());
        CHECK(g.tier == tier); // the tier names the last one applied
    }
}

TEST_CASE("graphics settings survive a TOML round trip, byte for byte") {
    GraphicsSettings custom = GraphicsSettings::for_tier(GraphicsTier::Medium);
    custom.style = SceneStyle::Photographic;
    custom.look_preset = LookPreset::Photoreal;
    custom.mod_shaders = true;
    custom.rays = {RayMode::Gpu, RayQuality::High, false, true, false, false, false};
    custom.lights.bloom = 1.25f;
    custom.shadows.emergency = ShadowSettings::Emergency::All;
    custom.fire.budget_low = 3000;
    custom.night_windows.density = 0.3f;
    custom.water.quality = WaterQuality::Off;

    std::vector<GraphicsSettings> all;
    for (const GraphicsTier tier : kGraphicsTiers) {
        all.push_back(GraphicsSettings::for_tier(tier));
    }
    all.push_back(custom);
    for (const GraphicsSettings& g : all) {
        const std::string text = write_graphics_settings(g);
        const GraphicsSettingsFile back = read_ok(text);
        CHECK(back.warnings.empty());
        CHECK(back.settings.tier == g.tier);
        CHECK(back.settings.is_custom() == g.is_custom());
        CHECK(write_graphics_settings(back.settings) == text);
    }
    const GraphicsSettingsFile back = read_ok(write_graphics_settings(custom));
    CHECK(back.settings.tier == GraphicsTier::Medium);
    CHECK(back.settings.style == custom.style);
    CHECK(back.settings.look_preset == custom.look_preset);
    CHECK(back.settings.mod_shaders);
    CHECK(back.settings.rays == custom.rays);
    CHECK(back.settings.lights.bloom == 1.25f);
    CHECK(back.settings.shadows.emergency == ShadowSettings::Emergency::All);
    CHECK(back.settings.fire.budget_low == 3000);
    CHECK(back.settings.night_windows.density == 0.3f);
    CHECK(back.settings.water.quality == WaterQuality::Off);
    CHECK(back.settings.is_custom());
}

TEST_CASE("graphics settings file: the text is the canonical TOML") {
    const std::string text = write_graphics_settings(GraphicsSettings::for_tier(GraphicsTier::Low));
    CHECK(text.starts_with("schema = 1\nkind = \"graphics\"\ntier = \"low\"\n"));
    CHECK(text.find("[anti_aliasing]\nmsaa_samples = 1\nsmaa = \"low\"\n") != std::string::npos);
    CHECK(text.find("\r") == std::string::npos);
}

TEST_CASE("graphics settings file: missing keys keep the tier's value") {
    const GraphicsSettingsFile file = read_ok("tier = \"low\"\n[lights]\nbloom = 0.5\n");
    CHECK(file.warnings.empty());
    CHECK(file.settings.tier == GraphicsTier::Low);
    CHECK(file.settings.lights.bloom == 0.5f);
    CHECK(file.settings.anti_aliasing.msaa_samples == 1);
    CHECK(file.settings.shadows.sun == GraphicsSettings::for_tier(GraphicsTier::Low).shadows.sun);
    CHECK(file.settings.is_custom());

    // Nothing at all: the High tier.
    const GraphicsSettingsFile empty = read_ok("");
    CHECK(empty.settings.tier == GraphicsTier::High);
    CHECK_FALSE(empty.settings.is_custom());
}

TEST_CASE("graphics settings file: unknown keys, groups and values are ignored") {
    const GraphicsSettingsFile file = read_ok(
        "schema = 1\nkind = \"graphics\"\ntier = \"ultra\"\nfuture_top_level = 7\n"
        "[anti_aliasing]\nmsaa_samples = 4\ntaa = true\n"
        "[ray_tracing]\nenabled = true\n"
        "[lights]\nfuture_knob = \"x\"\n");
    CHECK(file.warnings.empty());
    CHECK(file.settings.tier == GraphicsTier::Ultra);
    CHECK(file.settings.anti_aliasing.msaa_samples == 4);
    CHECK(file.settings.lights.bloom == GraphicsSettings::for_tier(GraphicsTier::Ultra).lights.bloom);
}

TEST_CASE("graphics settings file: bad values never crash and keep or clamp") {
    const GraphicsSettingsFile file = read_ok(
        "tier = \"banana\"\n"
        "[anti_aliasing]\nmsaa_samples = 3\nsmaa = \"extreme\"\n"
        "[shadows]\nsun = 5\nlight_shadows = \"yes\"\nemergency = \"all\"\n"
        "[lights]\nbloom = 99.0\nbloom_levels = -4\nfog_divide = 1000\nbeacons = 1.5\n"
        "[fire]\nbudget_high = 1\nquality = []\n"
        "[night_windows]\ndensity = -2\non = \"maybe\"\n");
    CHECK(file.warnings.size() >= 8);
    CHECK(file.warnings.size() <= 32);
    const GraphicsSettings high = GraphicsSettings::for_tier(GraphicsTier::High);
    CHECK(file.settings.tier == GraphicsTier::High); // unknown tier name: High
    CHECK(file.settings.anti_aliasing.msaa_samples == 2); // 3 is no sample count: the nearest below
    CHECK(file.settings.anti_aliasing.smaa == high.anti_aliasing.smaa);
    CHECK(file.settings.shadows.sun == high.shadows.sun);
    CHECK(file.settings.shadows.light_shadows == high.shadows.light_shadows);
    CHECK(file.settings.shadows.emergency == ShadowSettings::Emergency::All); // the good key still works
    CHECK(file.settings.lights.bloom == 4.0f);
    CHECK(file.settings.lights.bloom_levels == 1);
    CHECK(file.settings.lights.fog_divide == 16);
    CHECK(file.settings.lights.beacons == high.lights.beacons);
    CHECK(file.settings.fire.budget_high == 1024);
    CHECK(file.settings.fire.quality == high.fire.quality);
    CHECK(file.settings.night_windows.density == 0.0f);
    CHECK(file.settings.night_windows.on == high.night_windows.on);
}

TEST_CASE("graphics settings file: whole files that cannot be used are errors") {
    CHECK_FALSE(read_graphics_settings("tier = [").ok());                 // bad TOML
    CHECK_FALSE(read_graphics_settings("kind = \"lights\"\n").ok());      // another kind of file
    CHECK_FALSE(read_graphics_settings("schema = 2\n").ok());             // a newer program wrote it
    CHECK_FALSE(read_graphics_settings(std::string(100000, '#')).ok());   // far too large
    CHECK(read_graphics_settings("schema = 1\nkind = \"graphics\"\n").ok());
    // Binary garbage.
    CHECK_FALSE(read_graphics_settings(std::string("\x00\xff\xfe[[[", 6)).ok());
}

TEST_CASE("graphics settings sanitize clamps numbers and snaps the sample count") {
    GraphicsSettings g;
    g.anti_aliasing.msaa_samples = 0;
    g.lights.bloom_levels = 99;
    g.lights.bloom = -1;
    g.fire.lights_high = 500;
    g.night_windows.density = 7;
    g.sanitize();
    CHECK(g.anti_aliasing.msaa_samples == 1);
    CHECK(g.lights.bloom_levels == 6);
    CHECK(g.lights.bloom == 0.0f);
    CHECK(g.fire.lights_high == 16);
    CHECK(g.night_windows.density == 1.0f);
    g.anti_aliasing.msaa_samples = 64;
    g.sanitize();
    CHECK(g.anti_aliasing.msaa_samples == 8);
}

TEST_CASE("graphics settings save to a file and load again") {
    TempFolder folder;
    const std::filesystem::path file = folder.path / "prefs" / "graphics.toml"; // the folder is made

    const GraphicsSettingsLoad none = load_graphics_settings(file);
    CHECK_FALSE(none.found);
    CHECK(none.warnings.empty());
    CHECK(none.settings.tier == GraphicsTier::High);

    GraphicsSettings g = GraphicsSettings::for_tier(GraphicsTier::Ultra);
    g.lights.wet_roads = false;
    CHECK(g.vehicle_mesh_picking);
    g.vehicle_mesh_picking = false;
    REQUIRE(save_graphics_settings(file, g).ok());
    CHECK_FALSE(std::filesystem::exists(file.string() + ".tmp"));
    const GraphicsSettingsLoad loaded = load_graphics_settings(file);
    CHECK(loaded.found);
    CHECK(loaded.warnings.empty());
    CHECK_FALSE(loaded.settings.vehicle_mesh_picking);
    CHECK(write_graphics_settings(loaded.settings) == write_graphics_settings(g));

    // Saving again replaces it.
    g.anti_aliasing.msaa_samples = 2;
    REQUIRE(save_graphics_settings(file, g).ok());
    CHECK(load_graphics_settings(file).settings.anti_aliasing.msaa_samples == 2);
}

TEST_CASE("graphics settings load: a bad file gives the defaults and a warning") {
    TempFolder folder;
    const std::filesystem::path file = folder.path / "graphics.toml";
    {
        std::ofstream out(file, std::ios::binary);
        out << "this is [not toml";
    }
    const GraphicsSettingsLoad loaded = load_graphics_settings(file);
    CHECK_FALSE(loaded.found);
    CHECK(loaded.warnings.size() == 1);
    CHECK(loaded.settings.tier == GraphicsTier::High);
    CHECK_FALSE(loaded.settings.is_custom());

    CHECK_FALSE(load_graphics_settings(std::filesystem::path()).found); // no path: no file
    CHECK_FALSE(load_graphics_settings(folder.path).found);             // a folder is no file
}

TEST_CASE("scene style is classic in every tier and menus have titles for every choice") {
    for (const GraphicsTier tier : kGraphicsTiers) {
        CHECK(GraphicsSettings::for_tier(tier).style == SceneStyle::Classic);
    }
    CHECK(std::string_view(graphics_choice_title("gpu")) == "GPU");
    CHECK(std::string_view(graphics_group_title("ray_tracing")) == "Ray tracing");
    CHECK(std::string_view(graphics_group_title("later_stage")) == "later_stage");
}

TEST_CASE("mesh detail increases with the preset and follows a saved custom tier") {
    const auto high = mesh_lod_thresholds(GraphicsTier::High);
    CHECK(high.coarse_px == 24);
    CHECK(high.medium_px == 48);
    MeshLodThresholds previous{1000, 1000};
    for (const auto tier : kGraphicsTiers) {
        auto settings = GraphicsSettings{}.with_tier(tier);
        settings.lights.bloom = 0.25f;
        const auto saved = read_ok(write_graphics_settings(settings));
        const auto lod = saved.settings.mesh_detail;
        settings.mesh_detail = {17, 95};
        const auto custom = read_ok(write_graphics_settings(settings));
        CHECK(custom.settings.mesh_detail == settings.mesh_detail);
        CHECK(custom.settings.with_tier(tier).mesh_detail == lod);
        settings.mesh_detail = {130, 80};
        settings.sanitize();
        CHECK(settings.mesh_detail.medium_px == 130);
        CHECK(lod.coarse_px > 0);
        CHECK(lod.medium_px > lod.coarse_px);
        CHECK(lod.coarse_px < previous.coarse_px);
        CHECK(lod.medium_px < previous.medium_px);
        previous = lod;
    }
}

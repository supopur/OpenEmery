// Every light of the base game and the test mods reads, and the counts agree with
// docs/legacy/light-survey.md (tools/light_survey.py). Needs OE_GAME_DIR; skipped otherwise. Mods
// are looked for in OE_MODS_DIR, or else in reference/mods next to the game, and skipped if missing.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/lights.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdlib>
#include <filesystem>

using namespace oe;

namespace {

struct Counts {
    std::size_t lights = 0, corona = 0, glow = 0, with_polygons = 0, flashing = 0;
    std::array<std::size_t, model::kLightGroupCount> group{};
};

std::filesystem::path mods_dir() {
    if (const char* d = std::getenv("OE_MODS_DIR")) {
        return d;
    }
    return std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods";
}

Counts count(const std::filesystem::path& dir) {
    Counts c;
    auto mount = vfs::DirectoryMount::open(dir);
    if (!mount.ok()) {
        return c;
    }
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    for (const auto& rel : v.list()) {
        const std::string folded = vfs::fold_case(rel);
        if (!folded.starts_with("prototypes") || !folded.ends_with(".e4p")) {
            continue;
        }
        auto data = v.read(rel);
        REQUIRE(data.ok());
        auto doc = codec::legacy::read_e4p(*data);
        if (!doc.ok()) {
            continue; // counted by the e4p tests
        }
        const model::PropertyNode* proto = doc->root.child("Prototype");
        if (!proto) {
            continue;
        }
        for (const model::Light& l : codec::legacy::read_lights(*proto)) {
            ++c.lights;
            ++c.group[static_cast<std::size_t>(l.group)];
            c.corona += l.corona ? 1 : 0;
            c.glow += l.glow ? 1 : 0;
            c.with_polygons += l.polygons.empty() ? 0 : 1;
            c.flashing += l.flash.rate_hz > 0 ? 1 : 0;
        }
    }
    MESSAGE(dir.string(), ": lights ", c.lights, ", coronas ", c.corona, ", radiation ", c.glow, ", with polygons ",
            c.with_polygons, ", flashing ", c.flashing);
    return c;
}

} // namespace

TEST_CASE("lights of the base game" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const Counts c = count(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    CHECK(c.lights == 2838);
    CHECK(c.flashing == 881);
    const std::array<std::size_t, model::kLightGroupCount> groups{948, 347, 127, 749, 24, 7, 6, 8, 311, 311};
    CHECK(c.group == groups);
}

TEST_CASE("lights of the test mods" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const struct {
        const char* folder;
        std::size_t lights, flashing;
        std::array<std::size_t, model::kLightGroupCount> groups;
    } mods[] = {{"BFERF v1.0.2", 9720, 5800, {1103, 672, 2871, 2058, 1240, 14, 14, 19, 864, 865}},
                {"Kralovske Hradiste mod", 8993, 5464, {858, 703, 3503, 1620, 623, 15, 67, 20, 797, 787}}};
    for (const auto& m : mods) {
        if (!std::filesystem::exists(mods_dir() / m.folder)) {
            MESSAGE(m.folder, " missing, skipped");
            continue;
        }
        CAPTURE(m.folder);
        const Counts c = count(mods_dir() / m.folder);
        CHECK(c.lights == m.lights);
        CHECK(c.flashing == m.flashing);
        CHECK(c.group == m.groups);
    }
}

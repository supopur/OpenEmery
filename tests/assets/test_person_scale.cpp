#include "oe/assets/assets.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>

namespace {
using namespace oe;

void mount_game(vfs::Vfs& fs) {
    auto base = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(base);
    fs.add_mount("base", std::move(*base));
}

void check_scale(assets::AssetLoader& loader, const std::string& path, float scale) {
    CAPTURE(path);
    const auto prototype = loader.prototype(path);
    REQUIRE(prototype);
    REQUIRE_FALSE(prototype->parts.empty());
    const auto& part = prototype->parts.front();
    const auto point = render::transform_point(part.transform, {1, 2, 3});
    CHECK(point.x == doctest::Approx(scale));
    CHECK(point.y == doctest::Approx(2 * scale));
    CHECK(point.z == doctest::Approx(3 * scale));

    // Loading the same model directly must still produce a full-size instance.
    const auto raw = loader.prototype(part.model->path);
    REQUIRE(raw);
    REQUIRE_FALSE(raw->parts.empty());
    CHECK(render::transform_point(raw->parts.front().transform, {0, 0, 1}).z == doctest::Approx(1));
}

TEST_CASE("person prototypes scale children and leave adults unchanged" *
          doctest::skip(!std::getenv("OE_GAME_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    assets::AssetLoader loader(fs, 1);
    check_scale(loader, "mod:Prototypes/Persons/Civil/civilboy01_blue.e4p", 0.7f);
    check_scale(loader, "mod:Prototypes/Persons/Police/policeman_m.e4p", 1.0f);
}

TEST_CASE("person prototypes distinguish squad equipment from civilian props" *
          doctest::skip(!std::getenv("OE_GAME_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    assets::AssetLoader loader(fs, 1);
    const auto officer = loader.prototype("mod:Prototypes/Persons/Police/policeman_m.e4p");
    const auto civilian = loader.prototype("mod:Prototypes/Persons/Civil/civilboy01_blue.e4p");
    REQUIRE(officer);
    REQUIRE(civilian);
    CHECK(officer->squad_member);
    CHECK_FALSE(civilian->squad_member);
}

TEST_CASE("Poland Mod: Skoda wheels supply only their own meshes" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_POLAND_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    auto mod = vfs::DirectoryMount::open(std::getenv("OE_POLAND_DIR"));
    REQUIRE(mod);
    fs.add_mount("mod", std::move(*mod));
    assets::AssetLoader loader(fs, 1);
    const auto car = loader.prototype("mod:Prototypes/Vehicles/Policja/SkodaOPI.e4p");
    REQUIRE(car);
    CHECK(car->parts.size() == 5);
    CHECK(std::count_if(car->parts.begin(), car->parts.end(), [](const auto& p) { return p.wheel; }) == 4);
    REQUIRE(car->lights.size() == 1);
    CHECK(car->lights.front().own);
    CHECK(car->lights.front().lights.size() == 24);
}

TEST_CASE("AUBMP scales its firefighters independently of vehicles" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_AUBMP_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    auto mod = vfs::DirectoryMount::open(std::getenv("OE_AUBMP_DIR"));
    REQUIRE(mod);
    fs.add_mount("mod", std::move(*mod));
    assets::AssetLoader loader(fs, 1);
    check_scale(loader, "mod:Prototypes/Persons/01 Feuerwehr Auenburg/FWM.e4p", 0.7f);
    check_scale(loader, "mod:Prototypes/Vehicles/Zivilfahrzeuge/BMW_X1_Schwarz.e4p", 1.0f);
}

TEST_CASE("AUBMP: stowed hydraulic hoses on the first engine start hidden" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_AUBMP_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    auto mod = vfs::DirectoryMount::open(std::getenv("OE_AUBMP_DIR"));
    REQUIRE(mod);
    fs.add_mount("mod", std::move(*mod));
    assets::AssetLoader loader(fs, 1);
    const auto engine = loader.prototype("mod:Prototypes/Vehicles/01 Feuerwehr Auenburg/1_HLF_1.e4p");
    REQUIRE(engine);
    for (const auto* name : {"TH/h0", "TH/h1"}) {
        CAPTURE(name);
        bool found = false;
        for (const auto& part : engine->parts) {
            for (const auto& child : part.mounts) {
                if (child.name != name) continue;
                found = true;
                CHECK_FALSE(part.initially_visible());
            }
        }
        CHECK(found);
    }
}

TEST_CASE("airfield lights: the fixture tip survives a lights-only prototype copy" *
          doctest::skip(!std::getenv("OE_GAME_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    assets::AssetLoader loader(fs, 1);
    for (const char* path : {"mod:Prototypes/Objects/Missionspec/signallamp10.e4p",
                             "mod:Prototypes/Objects/Missionspec/signallamp11.e4p"}) {
        CAPTURE(path);
        const auto lamp = loader.prototype(path);
        REQUIRE(lamp);
        REQUIRE(lamp->parts.size() == 1);
        const auto& part = lamp->parts.front();
        const auto& vertices = part.model->render.vertices;
        REQUIRE_FALSE(vertices.empty());
        assets::Prototype lit = *lamp;
        lit.parts.clear();
        REQUIRE(lit.light_peak);
        const auto& top = *std::max_element(vertices.begin(), vertices.end(), [](const auto& a, const auto& b) {
            return a.position.z < b.position.z;
        });
        const Vec3 tip = render::transform_point(part.transform, top.position);
        CHECK(lit.light_peak->x == doctest::Approx(tip.x));
        CHECK(lit.light_peak->y == doctest::Approx(tip.y));
        CHECK(lit.light_peak->z == doctest::Approx(tip.z));
    }
}

TEST_CASE("open house: the door track leaves the hinge fixed while the leaf swings" *
          doctest::skip(!std::getenv("OE_GAME_DIR"))) {
    vfs::Vfs fs;
    mount_game(fs);
    assets::AssetLoader loader(fs, 1);
    const auto house = loader.prototype("mod:Prototypes/OpenHouses/holidayhouse/holidayhouse_floor.e4p");
    REQUIRE(house);
    const auto door = std::ranges::find(house->parts, 6800, &assets::PrototypePart::door);
    REQUIRE(door != house->parts.end());
    REQUIRE(door->tracks);
    REQUIRE_FALSE(door->tracks->empty());
    const auto& track = door->tracks->front();
    CHECK(track.channel == "house:6800");
    const auto hinge = render::transform_point(door->transform, {});
    const auto open = track.sample(1);
    const auto fixed = render::transform_point(open, hinge);
    CHECK(fixed.x == doctest::Approx(hinge.x).epsilon(0.001));
    CHECK(fixed.y == doctest::Approx(hinge.y).epsilon(0.001));
    const auto tip = render::transform_point(open, {hinge.x + 10, hinge.y, hinge.z});
    CHECK(tip.y == doctest::Approx(hinge.y + 10));
}
} // namespace

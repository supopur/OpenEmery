#include "oe/assets/assets.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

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
} // namespace

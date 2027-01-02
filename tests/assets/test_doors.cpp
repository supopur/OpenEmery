#include "oe/assets/assets.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/model/mesh.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
using namespace oe;
namespace fs = std::filesystem;

model::PropertyNode make_door_child(float ax, float ay, float az, float angle, int type = 0) {
    model::PropertyNode child;
    child.name = "Child";
    child.set("PosX", 10.0f);
    child.set("PosY", 20.0f);
    child.set("PosZ", 30.0f);
    model::PropertyNode door;
    door.name = "Door";
    door.set("Type", type);
    door.set("AxisX", ax);
    door.set("AxisY", ay);
    door.set("AxisZ", az);
    door.set("OpenAngle", angle);
    child.children.push_back(std::move(door));
    return child;
}

TEST_CASE("hinge_track supports X, Y and Z axes and rejects Type != 0 or zero axis") {
    const auto z_hinge = assets::hinge_track(make_door_child(0, 0, 1, 90), 68.0f);
    REQUIRE(z_hinge);
    const Vec3 z_turned = render::transform_point(z_hinge->sample(1.0f), {11, 20, 30});
    CHECK(z_turned.x == doctest::Approx(10.0f + std::cos(68.0f * 3.14159265f / 180.0f)).epsilon(0.01));
    CHECK(z_turned.y == doctest::Approx(20.0f + std::sin(68.0f * 3.14159265f / 180.0f)).epsilon(0.01));
    CHECK(z_turned.z == doctest::Approx(30.0f).epsilon(0.01));

    const auto y_trunk = assets::hinge_track(make_door_child(0, 1, 0, 90), 180.0f);
    REQUIRE(y_trunk);
    // Point at (10, 20, 31) rotated +90 deg about Y at (10, 20, 30) moves to +X: (11, 20, 30).
    const Vec3 y_turned = render::transform_point(y_trunk->sample(1.0f), {10, 20, 31});
    CHECK(y_turned.x == doctest::Approx(11.0f).epsilon(0.01));
    CHECK(y_turned.y == doctest::Approx(20.0f).epsilon(0.01));
    CHECK(y_turned.z == doctest::Approx(30.0f).epsilon(0.01));

    const auto x_hatch = assets::hinge_track(make_door_child(1, 0, 0, -90), 180.0f);
    REQUIRE(x_hatch);
    const Vec3 x_turned = render::transform_point(x_hatch->sample(1.0f), {10, 21, 30});
    CHECK(x_turned.x == doctest::Approx(10.0f).epsilon(0.01));
    CHECK(x_turned.y == doctest::Approx(20.0f).epsilon(0.01));
    CHECK(x_turned.z == doctest::Approx(29.0f).epsilon(0.01));

    CHECK_FALSE(assets::hinge_track(make_door_child(0, 0, 0, 90), 180.0f).has_value());
    CHECK_FALSE(assets::hinge_track(make_door_child(0, 0, 1, 90, 1), 180.0f).has_value());
}

TEST_CASE("native oeproto.toml doors work without explicit ID and with Y-axis trunk hinges") {
    const fs::path root =
        fs::temp_directory_path() /
        ("oe-doors-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Prototypes/Vehicles");
    fs::create_directories(root / "Models");

    model::Mesh box;
    box.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}}, {{10, 0, 0}, {0, 0, 1}, {1, 0}}, {{0, 10, 0}, {0, 0, 1}, {0, 1}}};
    box.triangles = {{0, 1, 2}};
    box.surfaces = {{0, 1, ""}};
    box.bounds = {{0, 0, 0}, {10, 10, 1}};
    const Bytes baked = codec::native::write_baked_mesh(box, {});
    {
        std::ofstream f(root / "Models/part.oemesh", std::ios::binary);
        f.write(reinterpret_cast<const char*>(baked.data()), static_cast<std::streamsize>(baked.size()));
    }
    {
        std::ofstream f(root / "Prototypes/Vehicles/trunk.oeproto.toml");
        f << "schema = 1\nkind = \"prototype\"\n"
             "[[node]]\nname = \"Prototype\"\n[node.props]\nName = \"trunk\"\nModelName = \"mod:Models/part.glb\"\n";
    }
    {
        std::ofstream f(root / "Prototypes/Vehicles/car.oeproto.toml");
        f << R"(schema = 1
kind = "prototype"

[[node]]
name = "Prototype"
[node.props]
Name = "car"
ModelName = "mod:Models/part.glb"

[[node.child]]
name = "Doors"

[[node.child.child]]
name = "Child"
[node.child.child.props]
Type = 3
Name = "trunk"
Filename = "mod:Prototypes/Vehicles/trunk.oeproto.toml"
PosX = -100.0
PosY = 0.0
PosZ = 50.0
Rotation = "1 0 0 0 1 0 0 0 1"

[[node.child.child.child]]
name = "Door"
[node.child.child.child.props]
ActionType = 1
Entrance = 0
Type = 0
AxisX = 0.0
AxisY = 1.0
AxisZ = 0.0
OpenAngle = 90.0
)";
    }

    vfs::Vfs files;
    auto mount = vfs::DirectoryMount::open(root);
    REQUIRE(mount);
    files.add_mount("mod", std::move(*mount));

    assets::AssetLoader loader(files, 1);
    const auto proto = loader.prototype("mod:Prototypes/Vehicles/car.oeproto.toml");
    REQUIRE(proto);
    REQUIRE(proto->parts.size() == 2);
    const auto& trunk = proto->parts[1];
    CHECK(trunk.door == 1);
    REQUIRE(trunk.tracks);
    REQUIRE(trunk.tracks->size() == 1);
    CHECK(trunk.tracks->front().channel == "door:1");

    std::error_code ignored;
    fs::remove_all(root, ignored);
}

} // namespace

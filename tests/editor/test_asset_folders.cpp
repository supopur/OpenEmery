#include "oe/editor/asset_folders.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using editor::Asset;
using editor::AssetFolders;
using editor::AssetFrom;

namespace {
Asset asset(const char* path, model::AssetKind kind, bool mod) {
    Asset a;
    a.path = path;
    a.kind = kind;
    a.mod = mod;
    return a;
}
} // namespace

TEST_CASE("asset folders merge the game and the mod and count what is below") {
    editor::AssetIndex index;
    index.add(asset("Prototypes/vehicles/Police/a.e4p", model::AssetKind::Prototype, false));
    index.add(asset("Prototypes/Vehicles/b.e4p", model::AssetKind::Prototype, true));
    index.add(asset("Models/c.v3o", model::AssetKind::Model, false));
    index.add(asset("Maps/first/map.toml", model::AssetKind::Map, true));
    index.link();
    AssetFolders folders;
    folders.build(index, editor::kAllAssetKinds, AssetFrom::All);

    CHECK(folders.folders()[0].total == 4);
    const auto& vehicles = folders.folders()[folders.find("prototypes/VEHICLES")];
    CHECK(vehicles.name == "Vehicles"); // the mod's spelling
    CHECK(vehicles.total == 2);
    CHECK(vehicles.mod);
    CHECK(vehicles.assets.size() == 1);
    CHECK(vehicles.folders.size() == 1);
    CHECK_FALSE(folders.folders()[folders.find("Models")].mod);
    // A native map is one thing in Maps, not a folder.
    CHECK(folders.folders()[folders.find("Maps")].assets.size() == 1);
    // A folder that is not there gives the nearest above.
    CHECK(folders.folders()[folders.find("Prototypes/Vehicles/Gone/deeper")].name == "Vehicles");

    folders.build(index, editor::asset_kind_bit(model::AssetKind::Model), AssetFrom::All);
    CHECK(folders.folders()[0].total == 1);
    CHECK(folders.find("Prototypes") == 0);
}

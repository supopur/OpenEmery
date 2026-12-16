#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/editor/asset_index.hpp"
#include "oe/editor/preferences.hpp"
#include "oe/editor/selection.hpp"
#include "oe/editor/thumbnail_cache.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <fstream>

using namespace oe;
using namespace oe::editor;
using model::AssetKind;

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() : path(std::filesystem::temp_directory_path() / ("oe-test-" + to_string(make_element_id()))) {
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

void write(const std::filesystem::path& file, const Bytes& data) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}
void write(const std::filesystem::path& file, const std::string& text) {
    write(file, Bytes(text.begin(), text.end()));
}

Bytes prototype(const std::string& model, const std::string& child = {}) {
    model::PropertyDocument doc;
    doc.path = "p";
    model::PropertyNode proto{
        "Prototype", {{"ModelName", model}, {"Sound", std::string("horn.wav")}}, {}, {}};
    if (!child.empty()) {
        proto.children.push_back({"Children", {}, {{"Child", {{"Filename", child}}, {}, {}}}, {}});
    }
    doc.root.children.push_back(std::move(proto));
    auto bytes = codec::legacy::write_e4p_binary(doc);
    REQUIRE(bytes.ok());
    return std::move(*bytes);
}

const std::string kModel = "[VNUM=1.43]\n[NUMSURFACES=1]\n[NUMVERTICES=3]\n"
                           "SRF, 19 - Default, 0, 0, 0, wall.dds, 517, 2, 0, 0, , 0, 1, 0, 0, 0, 0, 0, 0\n"
                           "D, 0, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\n"
                           "D, 100, 0, 0, 0, 0, 256, 1024, 0, 0, 0, 0, 0\n"
                           "D, 100, 100, 0, 0, 0, 256, 1024, 1024, 0, 0, 0, 0\n"
                           "P, 3, 1, 2, 3, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\n";

// A base game and a mod over it.
std::vector<AssetRoot> fixture(const std::filesystem::path& dir) {
    write(dir / "base" / "Prototypes" / "Objects" / "house.e4p", prototype("mod:Models/house.v3o"));
    write(dir / "base" / "Models" / "house.v3o", kModel);
    write(dir / "base" / "Models" / "wall.png", std::string("base picture"));
    write(dir / "base" / "Audio" / "horn.wav", std::string("sound"));
    write(dir / "base" / "Scripts" / "a.script", std::string("not an asset"));
    write(dir / "mod" / "Prototypes" / "Vehicles" / "car.e4p",
          prototype("mod:Models/missing.v3o", "mod:Prototypes/Objects/house.e4p"));
    write(dir / "mod" / "Prototypes" / "Vehicles" / "bad.e4p", std::string("not a prototype"));
    write(dir / "mod" / "models" / "WALL.png", std::string("the mod's picture")); // hides the base one
    write(dir / "mod" / ".oe-editor" / "cache" / "thumb.png", std::string("not an asset"));
    return {{dir / "base", false}, {dir / "mod", true}};
}

AssetIndex read(const std::vector<AssetRoot>& roots, const AssetIndex* cache = nullptr) {
    AssetIndex index = list_assets(roots);
    std::atomic<std::size_t> done{0};
    const std::atomic<bool> stop{false};
    read_asset_references(index, roots, cache, 3, done, stop);
    CHECK(done == index.size());
    return index;
}

std::vector<std::string> paths(const AssetIndex& index, const std::vector<std::uint32_t>& assets) {
    std::vector<std::string> out;
    for (const auto a : assets) {
        out.push_back(index.assets()[a].path);
    }
    return out;
}
using Paths = std::vector<std::string>;

} // namespace

TEST_CASE("editor assets: a mod over the base game, and where each thing is used") {
    TempDir dir;
    const AssetIndex index = read(fixture(dir.path));
    CHECK(index.size() == 6);
    const auto at = [&](const char* path) {
        const std::size_t i = index.find(path);
        REQUIRE_MESSAGE(i < index.size(), path);
        return index.assets()[i];
    };
    CHECK(at("mod:models/wall.png").mod);
    CHECK_FALSE(at("Prototypes/Objects/House.e4p").mod);
    CHECK(at("Prototypes/Vehicles/bad.e4p").broken);

    // The model names wall.dds: the game takes the .png beside it, here the mod's.
    CHECK(paths(index, at("Models/house.v3o").uses) == Paths{"models/WALL.png"});
    CHECK(paths(index, at("models/wall.png").used_by) == Paths{"Models/house.v3o"});
    CHECK(paths(index, at("Models/house.v3o").used_by) == Paths{"Prototypes/Objects/house.e4p"});
    CHECK(paths(index, at("Prototypes/Objects/house.e4p").used_by) == Paths{"Prototypes/Vehicles/car.e4p"});
    const Asset car = at("Prototypes/Vehicles/car.e4p");
    REQUIRE(car.missing.size() == 1);
    CHECK(car.references[car.missing[0]] == "mod:Models/missing.v3o");
    CHECK(paths(index, at("Audio/horn.wav").used_by).size() == 2); // a bare sound name is in Audio
}

TEST_CASE("editor assets: search by words, kind and origin") {
    TempDir dir;
    const AssetIndex index = list_assets(fixture(dir.path));
    std::vector<std::uint32_t> found;
    const auto search = [&](const char* query, unsigned kinds = kAllAssetKinds,
                            AssetFrom from = AssetFrom::All) {
        index.search(query, kinds, from, found);
        return paths(index, found);
    };
    CHECK(search("").size() == 6);
    CHECK(search("HOUSE") == Paths{"Models/house.v3o", "Prototypes/Objects/house.e4p"});
    CHECK(search("house proto") == Paths{"Prototypes/Objects/house.e4p"});
    CHECK(search("house", asset_kind_bit(AssetKind::Model)) == Paths{"Models/house.v3o"});
    CHECK(search("", kAllAssetKinds, AssetFrom::Mod).size() == 3);
    CHECK(search("", asset_kind_bit(AssetKind::Sound), AssetFrom::Base) == Paths{"Audio/horn.wav"});
    CHECK(search("zzz").empty());
}

TEST_CASE("editor assets: the cache gives the same index and a changed file is read again") {
    TempDir dir;
    const auto roots = fixture(dir.path);
    const AssetIndex first = read(roots);
    REQUIRE(first.save(dir.path / "assets.bin").ok());
    auto cached = AssetIndex::load(dir.path / "assets.bin");
    REQUIRE(cached.ok());
    REQUIRE(cached->size() == first.size());
    for (std::size_t i = 0; i < first.size(); ++i) {
        CHECK(cached->assets()[i].path == first.assets()[i].path);
        CHECK(cached->assets()[i].references == first.assets()[i].references);
        CHECK(cached->assets()[i].used_by == first.assets()[i].used_by);
    }
    write(dir.path / "base" / "Prototypes" / "Objects" / "house.e4p", prototype("mod:Models/other_name.v3o"));
    const AssetIndex second = read(roots, &*cached);
    CHECK(second.assets()[second.find("Models/house.v3o")].used_by.empty());

    write(dir.path / "assets.bin", std::string("OEASSET1\x05\x00\x00\x00 cut short"));
    CHECK_FALSE(AssetIndex::load(dir.path / "assets.bin").ok());
}

TEST_CASE("editor assets: a background scan gives a listing and then references") {
    TempDir dir;
    AssetScan scan(fixture(dir.path), dir.path / "cache" / "assets.bin");
    const auto start = std::chrono::steady_clock::now();
    while (!scan.done() && std::chrono::steady_clock::now() - start < std::chrono::seconds(30)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(scan.done());
    const auto index = scan.take();
    REQUIRE(index);
    CHECK(index->size() == 6);
    CHECK_FALSE(index->assets()[index->find("Models/house.v3o")].used_by.empty());
    CHECK(std::filesystem::exists(dir.path / "cache" / "assets.bin"));
}

TEST_CASE("editor assets: whoever takes the index with references finds the scan done") {
    TempDir dir;
    const auto roots = fixture(dir.path);
    for (int run = 0; run < 20; ++run) { // the second and later runs read the cache
        AssetScan scan(roots, dir.path / "cache" / "assets.bin");
        const auto start = std::chrono::steady_clock::now();
        while (std::chrono::steady_clock::now() - start < std::chrono::seconds(30)) {
            const auto index = scan.take();
            if (index && !index->assets()[index->find("Models/house.v3o")].used_by.empty()) {
                CHECK(scan.done());
                break;
            }
        }
        CHECK(scan.done());
    }
}

TEST_CASE("editor assets: 10,000 assets are searched in under 50 ms") {
    AssetIndex index;
    for (int i = 0; i < 10000; ++i) {
        Asset a;
        a.path =
            "Prototypes/Vehicles/Group " + std::to_string(i % 40) + "/vehicle_" + std::to_string(i) + ".e4p";
        a.mod = i % 3 == 0;
        index.add(std::move(a));
    }
    index.link();
    std::vector<std::uint32_t> found;
    for (const char* query : {"", "vehicle", "vehicle_99", "group 3 hicle", "nothing at all", "e4p 1 2 3"}) {
        const auto from = std::chrono::steady_clock::now();
        index.search(query, kAllAssetKinds, AssetFrom::All, found);
        const double ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        CHECK_MESSAGE(ms < 50, query, ": ", ms, " ms");
    }
    index.search("vehicle_99", kAllAssetKinds, AssetFrom::All, found);
    CHECK(found.size() == 111);
}

TEST_CASE("editor assets: thumbnails keep their shape, and their names follow what they show") {
    model::Image wide{4, 2, std::vector<std::uint8_t>(32, 200)};
    const model::Image small = fit_thumbnail(wide, 8);
    REQUIRE(small.width == 8);
    CHECK(small.rgba[3] == 0);                 // above the picture: see-through
    CHECK(small.rgba[(3 * 8 + 4) * 4] == 200); // in the middle

    TempDir dir;
    const auto roots = fixture(dir.path);
    const AssetIndex before = read(roots);
    const ThumbnailCache cache(dir.path / "thumbs");
    const auto name = [&](const AssetIndex& index) {
        return cache.file_for(index, index.find("Prototypes/Objects/house.e4p"));
    };
    write(dir.path / "mod" / "models" / "WALL.png", std::string("a new picture of another length"));
    CHECK(name(before) != name(read(roots))); // its model's texture changed
    CHECK(ThumbnailCache().file_for(before, 0).empty());
}

TEST_CASE("editor preferences: the game folder and recent mods") {
    Preferences p;
    p.game_dir = "/games/911 - First Responders/Data";
    p.add_recent_mod("/mods/a");
    p.add_recent_mod("/mods/b b");
    p.add_recent_mod("/mods/a");
    CHECK(p.recent_mods == Paths{"/mods/a", "/mods/b b"});
    CHECK(parse_preferences(write_preferences(p)) == p);
    for (int i = 0; i < 20; ++i) {
        p.add_recent_mod(std::to_string(i));
    }
    CHECK(p.recent_mods.size() == Preferences::kRecentMods);
}

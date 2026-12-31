// The native map's folder: what is written reads back the same, in the same bytes. The game-data
// case needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <random>

namespace {

using namespace oe;
using codec::native::FileSet;
using codec::native::NativeMap;

std::string text_of(const Bytes& b) {
    return std::string(b.begin(), b.end());
}
Bytes bytes_of(const std::string& s) {
    return Bytes(s.begin(), s.end());
}

void replace(FileSet& files, const std::string& path, const std::string& from, const std::string& to) {
    REQUIRE(files.contains(path));
    std::string text = text_of(files[path]);
    const auto at = text.find(from);
    REQUIRE_MESSAGE(at != std::string::npos, path << " has no " << from);
    text.replace(at, from.size(), to);
    files[path] = bytes_of(text);
}

model::PropertyNode awkward_node() {
    model::PropertyNode n;
    n.name = "root";
    n.properties = {{"a", std::int32_t{-5}},
                    {"a", std::string("again, \"quoted\"\n")},
                    {"f", 0.1f},
                    {"nan", std::numeric_limits<float>::quiet_NaN()},
                    {"big", 3.4e38f},
                    {"minus_zero", -0.0f},
                    {"whole", 2.0f}};
    model::PropertyNode child;
    child.name = "rec";
    child.properties = {{"data", std::string("00ff")}};
    n.children = {child, child, model::PropertyNode{}};
    n.child_groups = {2, 1};
    return n;
}

// A map with something of everything.
NativeMap full_map() {
    NativeMap native;
    model::Map& map = native.map;
    auto& t = map.terrain;
    t.width = 97; // 6144 units: three chunks and the edge sample
    t.height = 65;
    t.spacing = 64;
    t.origin = {-4096, -2048};
    for (std::uint32_t i = 0; i < t.width * t.height; ++i) {
        t.heights.push_back(static_cast<float>(static_cast<int>(i % 700) - 300) / 16.0f);
    }
    map.floor_texture = "mod:Maps/test.eft";
    map.time_gradient = "mod:Textures/day.dds";
    map.start_time = 43200.5;
    map.preset = "summer";
    map.environment.current_direction = {0.6f, -0.8f, 0};
    map.environment.current_min = 0.4f;
    map.environment.current_max = 1.2f;
    map.precache = {"mod:Prototypes/a.e4p", "mod:Prototypes/b.e4p"};
    map.cell_grid.assign(256 * 256, 0);
    for (std::size_t i = 0; i < map.cell_grid.size(); i += 7) {
        map.cell_grid[i] = static_cast<std::uint8_t>(i);
    }
    map.extra = awkward_node();
    model::MapPolygon boundary;
    boundary.points = {{0, 0, 0}, {100.25f, 0, 0}, {100, 100, -1.5f}};
    boundary.bounds = Aabb{{0, 0, -1.5f}, {100.25f, 100, 0}};
    boundary.extra.set("version", std::int32_t{3});
    map.boundaries = {boundary, model::MapPolygon{}};
    map.groups = {{"crew", {"a", "b"}}, {"", {}}};
    map.regions = {{"centre", {1, 2, 3}, 77}};

    model::MapObject o;
    o.id = 4;
    o.name = "Engine \xc5\xa1";
    o.category = "Street";
    o.prototype = "mod:Prototypes/a.e4p";
    o.kind = model::MapObjectKind::Vehicle;
    o.position = {0.1f, -12.7f, 3};
    o.rotation.m = {{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}};
    o.bounds = {{-1, -2, -3}, {1, 2, 3}};
    o.children = {5, 6};
    o.animation = "idle";
    o.commands = {"Command_A", "Command_B"};
    o.path = "route";
    o.parked = true;
    o.object_flags = 0x80000011u;
    o.linked_object = "driver";
    o.extra = awkward_node();
    map.objects.push_back(o);
    model::MapObject plain;
    plain.position = {3000, 100, 0}; // another chunk
    map.objects.push_back(plain);
    model::MapObject far = plain;
    far.kind = model::MapObjectKind::Person;
    far.position = {-90000, 50000, 0}; // outside the terrain
    map.objects.push_back(far);
    native.objects = {
        {1, {1, 1, 1}, 0, false, false}, {2, {2, 0.5f, 1}, 9, true, true}, {50, {1, 1, 1}, 0, false, true}};

    using K = model::MapEntityKind;
    std::uint64_t id = 100;
    for (const K kind :
         {K::Liquid, K::VirtualObject, K::Path, K::FireObject, K::Trigger, K::Street, K::SpawnPoint,
          K::DetailPolygon, K::WaitingPoint, K::Sound, K::Volume, K::StoppingPoint, K::Decal}) {
        model::MapEntity e;
        e.kind = kind;
        e.id = static_cast<std::uint32_t>(id);
        e.name = "e";
        e.reference = "mod:Audio/x.ogg";
        e.points = {{2100, -100, 4}, {0, 1, 2}};
        e.widths = {100, 0};
        e.path_mode = 2;
        if (kind == K::Trigger) {
            e.area = boundary;
            e.bounds = boundary.bounds;
        }
        if (kind == K::SpawnPoint) {
            e.spawns = {{"mod:Prototypes/b.e4p", 0.25f}, {"", 1}};
            e.spawn = {1, 14, 5, 6, 0};
        }
        if (kind == K::WaitingPoint) {
            e.waiting = model::MapWaitingPoint{{1, 0, 0}, {5, 6, 7}, 80, 6, 150, false};
        }
        if (kind == K::Decal || kind == K::DetailPolygon) {
            model::Mesh mesh;
            mesh.materials = {{"m", "Textures/decal.dds", awkward_node()}};
            mesh.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                             {{1, 0, 0}, {0, 0, 1}, {1, 0}},
                             {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
            mesh.triangles = {{{0, 1, 2}, 0}};
            mesh.vertex_colors = {0xffffffffu, 0x01020304u, 0};
            mesh.bounds = {{0, 0, 0}, {1, 1, 0}};
            mesh.sphere_center = {0.5f, 0.5f, 0};
            mesh.sphere_radius = 0.75f;
            e.mesh = mesh;
        }
        e.extra.set("data", std::string("0102"));
        map.entities.push_back(e);
        native.entity_ids.push_back(id++);
    }

    model::TerrainTexture floor;
    floor.tiles_x = 2;
    floor.tiles_y = 1;
    for (std::size_t i = 0; i < floor.chunk_tiles.size(); ++i) {
        floor.chunk_tiles[i] = static_cast<std::int32_t>(i % 2);
    }
    for (int i = 0; i < 2; ++i) {
        model::Texture tile;
        tile.format = model::PixelFormat::Bc1;
        tile.width = tile.height = 8;
        tile.data.edit().assign(32, static_cast<std::uint8_t>(17 + i));
        floor.tiles.push_back(tile);
    }
    native.floor = floor;
    return native;
}

// Equality that takes a float for its bits, since a NaN is not equal to itself.
model::Map without_nan(model::Map map) {
    const auto clean = [](auto&& self, model::PropertyNode& n) -> void {
        for (auto& p : n.properties) {
            if (auto* f = std::get_if<float>(&p.value)) {
                p.value = static_cast<std::int32_t>(std::bit_cast<std::uint32_t>(*f));
            }
        }
        for (auto& c : n.children) {
            self(self, c);
        }
    };
    clean(clean, map.extra);
    for (auto& o : map.objects) {
        clean(clean, o.extra);
    }
    for (auto& e : map.entities) {
        if (e.mesh) {
            for (auto& m : e.mesh->materials) {
                clean(clean, m.extra);
            }
        }
    }
    return map;
}

} // namespace

TEST_CASE("native map: everything reads back the same, in the same bytes") {
    const NativeMap map = full_map();
    const auto files = codec::native::write_map(map);
    REQUIRE_MESSAGE(files.ok(), files.error().message);
    for (const auto& [path, bytes] : *files) {
        CHECK_MESSAGE(codec::native::is_map_file(path), path);
    }
    const auto read = codec::native::read_map(*files);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    CHECK(without_nan(read->map) == without_nan(map.map));
    CHECK(read->objects == map.objects);
    CHECK(read->entity_ids == map.entity_ids);
    CHECK(read->floor == map.floor);
    CHECK(read->unknown.empty());
    CHECK(read->unknown_of_file.empty());

    const auto again = codec::native::write_map(*read);
    REQUIRE(again.ok());
    CHECK(*again == *files);
    CHECK(*codec::native::write_map(map) == *files);
}

TEST_CASE("native map: early conversions keep vehicle flags and the trapped person's name") {
    NativeMap map = full_map();
    auto& car = map.map.objects.front();
    car.parked = false;
    car.extra.set("vehicle_a", std::string("00409c4500409c450001"));
    car.object_flags = 0;
    car.linked_object.clear();
    car.extra.set("gover", 0x118);
    car.extra.set("sub_ver", 0x108);
    car.extra.set("flags", 2449);
    car.extra.set("linked_object", std::string("driver"));
    const auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    const auto read = codec::native::read_map(*files);
    REQUIRE(read.ok());
    const auto& restored = read->map.objects.front();
    CHECK(restored.parked);
    CHECK(restored.extra.get_string("vehicle_a") == "00409c4500409c4500");
    CHECK(restored.object_flags == 2449);
    CHECK(restored.linked_object == "driver");
    CHECK_FALSE(restored.extra.find("flags"));
    CHECK_FALSE(restored.extra.find("linked_object"));
}

TEST_CASE("native map: an earlier liquid conversion recovers the open river widths") {
    auto map = full_map();
    auto& river = map.map.entities.front();
    REQUIRE(river.kind == model::MapEntityKind::Liquid);
    river.widths.clear();
    river.extra.set("u0", std::int32_t{0x105});
    river.extra.set("b12", std::string("000016430000484201000000"));
    const auto files = codec::native::write_map(map);
    REQUIRE(files);
    const auto read = codec::native::read_map(*files);
    REQUIRE(read);
    const auto& restored = read->map.entities.front();
    REQUIRE(restored.widths.size() == 2);
    CHECK(restored.widths[0] == 150);
    CHECK(restored.widths[1] == 50);
    CHECK_FALSE(restored.extra.find("b12"));
}

TEST_CASE("native map: heights keep the original's code, and mountains take a coarser one") {
    using codec::native::HeightCode;
    using codec::native::height_code;
    CHECK(height_code(std::vector<float>{-2032, 2063.9375f}) == HeightCode{});
    CHECK(height_code(std::vector<float>{0, 4000}) == HeightCode{32512, 8});
    CHECK(height_code(std::vector<float>{0, 6000}) == HeightCode{12288, 8});
    CHECK(height_code(std::vector<float>{-12000, 41000}) == HeightCode{12288, 1});
    CHECK_FALSE(height_code(std::vector<float>{0, 60000}));
    CHECK_FALSE(height_code(std::vector<float>{0, std::nanf("")}));

    NativeMap native = full_map();
    native.map.terrain.heights[5] = 40300.5f; // 806 m
    native.map.terrain.heights[6] = -10000;
    const auto files = write_map(native);
    REQUIRE(files);
    const auto back = codec::native::read_map(*files);
    REQUIRE(back);
    for (std::size_t i = 0; i < native.map.terrain.heights.size(); ++i) {
        REQUIRE(std::abs(back->map.terrain.heights[i] - native.map.terrain.heights[i]) <= 0.5f);
    }
    const auto again = write_map(*back); // settled after one round
    REQUIRE(again);
    CHECK(*again == *files);
    native.map.terrain.heights[5] = 60000;
    CHECK_FALSE(write_map(native));
}

TEST_CASE("native map: moving an object changes one chunk file, or two across chunks") {
    NativeMap map = full_map();
    const auto before = *codec::native::write_map(map);
    const auto changed = [&] {
        const auto after = *codec::native::write_map(map);
        std::vector<std::string> out;
        for (const auto& [path, bytes] : after) {
            if (!before.contains(path) || before.at(path) != bytes) {
                out.push_back(path);
            }
        }
        for (const auto& [path, bytes] : before) {
            if (!after.contains(path)) {
                out.push_back("-" + path);
            }
        }
        return out;
    };
    map.map.objects[0].position.x += 1;
    CHECK(changed() == std::vector<std::string>{"chunks/x000_y-01/chunk.toml"});
    map.map.objects[0].position = {3001, 101, 0};
    CHECK(changed() ==
          std::vector<std::string>{"chunks/x001_y000/chunk.toml", "-chunks/x000_y-01/chunk.toml"});
}

TEST_CASE("native map: keys of a hand edit or a later version are kept") {
    FileSet files = *codec::native::write_map(full_map());
    replace(files, "map.toml", "preset = \"summer\"\n", "preset = \"summer\"\nweather = \"rain\"\n");
    replace(files, "chunks/x000_y-01/chunk.toml", "map_id = 4\n", "map_id = 4\nnote = \"mine\"\n");
    const auto read = codec::native::read_map(files);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    CHECK(read->unknown.at(1).get_string("note") == "mine");
    const auto written = *codec::native::write_map(*read);
    CHECK(text_of(written.at("map.toml")).find("weather = \"rain\"") != std::string::npos);
    CHECK(text_of(written.at("chunks/x000_y-01/chunk.toml")).find("note = \"mine\"") != std::string::npos);
}

TEST_CASE("native map: what cannot be read whole is an error that says where") {
    const FileSet good = *codec::native::write_map(full_map());
    const auto fails = [&](const std::string& path, const std::string& from, const std::string& to,
                           const std::string& says) {
        FileSet files = good;
        replace(files, path, from, to);
        const auto read = codec::native::read_map(files);
        REQUIRE_FALSE(read.ok());
        CHECK_MESSAGE(read.error().message.find(says) != std::string::npos, read.error().message);
    };
    fails("map.toml", "schema = 1", "schema = 2", "newer OpenEmery");
    fails("map.toml", "kind = \"map\"", "kind = \"mod\"", "kind");
    fails("chunks/x000_y-01/chunk.toml", "map_id = 4", "map_id = -4", "map_id");
    fails("chunks/x000_y-01/chunk.toml", "kind = \"vehicle\"", "kind = \"boat\"", "kind");
    fails("network/paths.toml", "[[path]]", "[[path", "network/paths.toml");
    FileSet cut = good;
    for (auto& [path, bytes] : cut) {
        if (path.ends_with(".mesh")) {
            bytes.pop_back();
        }
    }
    CHECK_FALSE(codec::native::read_map(cut).ok());
    FileSet files = good;
    files.erase("chunks/x000_y000/height.png");
    CHECK_FALSE(codec::native::read_map(files).ok());
    files = good;
    files.erase("map.toml");
    CHECK_FALSE(codec::native::read_map(files).ok());
}

TEST_CASE("native map: damaged files are an error or a map, never a crash") {
    const FileSet good = *codec::native::write_map(full_map());
    std::vector<std::string> paths;
    for (const auto& [path, bytes] : good) {
        paths.push_back(path);
    }
    std::mt19937 random(7);
    for (int i = 0; i < 1500; ++i) {
        FileSet files = good;
        Bytes& data = files[paths[random() % paths.size()]];
        for (int n = 1 + static_cast<int>(random() % 4); n > 0 && !data.empty(); --n) {
            const std::size_t at = random() % data.size();
            switch (random() % 3) {
            case 0:
                data[at] = static_cast<std::uint8_t>(random());
                break;
            case 1:
                data.resize(at);
                break;
            default:
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(at), "0-[]=\"{}."[random() % 9]);
            }
        }
        (void)codec::native::read_map(files);
    }
}

TEST_CASE("native map: a file of schema 1 is brought up to a later one step by step") {
    using codec::native::Table;
    using codec::native::Value;
    const codec::native::Upgrade chain[] = {
        [](Table& t) { t.set("name", Value(t.get_string("title"))); }, // 1 to 2: a key renamed
        [](Table& t) { t.set("size", Value(64)); },                    // 2 to 3: a key added
    };
    auto file = codec::native::parse_toml("schema = 1\ntitle = \"old\"\n");
    REQUIRE(file.ok());
    REQUIRE(codec::native::upgrade_schema(*file, chain).ok());
    CHECK(file->get_int("schema") == 3);
    CHECK(file->get_string("name") == "old");
    CHECK(file->get_int("size") == 64);
    Table newer;
    newer.set("schema", Value(4));
    CHECK_FALSE(codec::native::upgrade_schema(newer, chain).ok());
    Table none;
    CHECK_FALSE(codec::native::upgrade_schema(none, chain).ok());
}

TEST_CASE("native map: changing references reaches every place a map names a file") {
    NativeMap map = full_map();
    const auto n =
        codec::native::change_references(map.map, [](const std::string& r) -> std::optional<std::string> {
            if (r == "mod:Prototypes/b.e4p") {
                return "mod:Prototypes/c.e4p";
            }
            return std::nullopt;
        });
    CHECK(n == 2); // the precache and a spawn point
    CHECK(map.map.precache[1] == "mod:Prototypes/c.e4p");
}

TEST_CASE("native map: every base game map and floor converts and reads back the same" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs files;
    files.add_mount("base", std::move(*mount));
    int maps = 0;
    for (const auto& rel : files.list()) {
        const std::string folded = vfs::fold_case(rel);
        if (!folded.ends_with(".e4m")) {
            continue;
        }
        const auto data = files.read(rel);
        REQUIRE(data.ok());
        auto map = codec::legacy::read_e4m(*data);
        REQUIRE(map.ok());
        NativeMap native;
        native.map = std::move(*map);
        std::uint64_t id = 0;
        for (std::size_t i = 0; i < native.map.objects.size(); ++i) {
            native.objects.push_back({++id});
        }
        for (std::size_t i = 0; i < native.map.entities.size(); ++i) {
            native.entity_ids.push_back(++id);
        }
        if (const auto floor = files.read(native.map.floor_texture)) {
            if (auto eft = codec::legacy::read_eft(*floor)) {
                native.floor = std::move(*eft);
            }
        }
        const auto written = codec::native::write_map(native);
        REQUIRE_MESSAGE(written.ok(), rel << ": " << (written.ok() ? "" : written.error().message));
        const auto read = codec::native::read_map(*written);
        REQUIRE_MESSAGE(read.ok(), rel << ": " << (read.ok() ? "" : read.error().message));
        // The legacy writer makes the file anew from the model: the same bytes, the same map.
        const auto back = codec::legacy::write_e4m(read->map);
        REQUIRE(back.ok());
        CHECK_MESSAGE(*back == *data, rel);
        CHECK_MESSAGE(read->floor == native.floor, rel);
        CHECK_MESSAGE(*codec::native::write_map(*read) == *written, rel);
        ++maps;
    }
    CHECK(maps >= 20);
}

TEST_CASE("native map recovery accepts only canonical floor tile paths") {
    using oe::codec::native::is_map_file;
    CHECK(is_map_file("floor/tile_000.dds"));
    CHECK(is_map_file("floor/tile_4095.dds"));
    CHECK_FALSE(is_map_file("floor/tile_4096.dds"));
    CHECK_FALSE(is_map_file("floor/tile_custom.dds"));
    CHECK_FALSE(is_map_file("floor/tile_000/other.dds"));
}

TEST_CASE("native map: painted ground is written and read back, and its files are the map's") {
    codec::native::NativeMap map;
    map.map.terrain = {3, 3, 50, {0, 0}, std::vector<float>(9)};
    model::PaintTile tile(model::kPaintSamples);
    for (std::size_t i = 0; i < tile.size(); ++i) tile[i] = static_cast<std::uint8_t>(i * 7);
    map.map.paint.layers = {{1, "Materials/a.oemat.toml", {{{0, -1}, tile}}}, {7, "Materials/b.oemat.toml", {{{0, 0}, tile}}}};
    auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    REQUIRE(files->contains("chunks/x000_y-01/paint_001.png"));
    for (const auto& [path, bytes] : *files) CHECK(codec::native::is_map_file(path));
    CHECK_FALSE(codec::native::is_map_file("chunks/x000_y000/paint_1.png"));
    CHECK_FALSE(codec::native::is_map_file("chunks/x000_y000/paint_000.png"));
    const auto read = codec::native::read_map(*files);
    REQUIRE(read.ok());
    CHECK(read->map.paint == map.map.paint);
    files->erase("paint.toml");
    CHECK_FALSE(codec::native::read_map(*files).ok()); // weights without a material
}

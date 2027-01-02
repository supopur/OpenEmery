// Maps (.e4m) and floor textures (.eft): layout details and round trips on
// synthetic data. Game data is covered by test_e4m_game_data.cpp.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/units.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <string>

using namespace oe;
using namespace oe::codec::legacy;
using model::Map;
using model::MapEntity;
using model::MapEntityKind;
using model::MapObject;
using model::MapObjectKind;
using model::PropertyNode;

namespace {

void set_ints(PropertyNode& n, std::initializer_list<std::pair<const char*, std::int32_t>> values) {
    for (const auto& [k, v] : values) {
        n.set(k, v);
    }
}

void set_hex(PropertyNode& n, const char* key, std::size_t bytes) {
    n.set(key, std::string(bytes * 2, '0'));
}

model::MapPolygon square(float size) {
    model::MapPolygon p;
    p.points = {{0, 0, 0}, {size, 0, 0}, {size, size, 0}, {0, size, 0}};
    p.bounds = Aabb{{0, 0, 0}, {size, size, 0}};
    set_ints(p.extra, {{"version", 0x102}, {"flag", 1}});
    p.extra.set("tint", std::string("ffffff"));
    return p;
}

// A version 0x124 map with a 3 x 2 terrain, no objects and no entities.
Map minimal_map() {
    Map m;
    set_ints(m.extra, {{"v1", 0x103}, {"v2", 0x124}, {"hdr_byte", 0}, {"v3", 7}, {"pairs_flag", 0}});
    for (const auto& [key, size] : {std::pair{"time", 12}, {"env_a", 23}, {"start_camera", 24}, {"minimap", 16},
                                    {"environment", 125}, {"freeplay_bounds", 20}, {"freeplay_camera", 24},
                                    {"trailer", 16}}) {
        set_hex(m.extra, key, static_cast<std::size_t>(size));
    }
    for (const char* key : {"entry_points", "pairs_0", "pairs_1", "pairs_2", "pairs_3"}) {
        m.extra.set(key, std::string());
    }
    m.terrain = {3, 2, 64, {-64, -32}, {-782, -782, -781.9375f, 0, 1, 2}};
    m.floor_texture = "mod:Maps/test.eft";
    m.boundaries = {square(100), square(50)};
    m.cell_grid.assign(256 * 256, 0);
    m.time_gradient = "Textures/Timegradients/timegradient_satur.tga";
    m.preset = "default";
    m.start_time = 0; // the "time" record above, read back
    return m;
}

MapObject object(MapObjectKind kind, std::uint32_t id) {
    MapObject o;
    o.kind = kind;
    o.id = id;
    o.name = "Unnamed";
    o.category = "Street";
    o.prototype = "mod:Prototypes/Objects/bench.e4p";
    o.position = {10, 20, -782};
    o.commands = {"Move"};
    o.object_flags = 0x80;
    set_ints(o.extra, {{"aver", 0x103}, {"gover", 0x118}, {"gflag", 0}, {"u_placed", 0}, {"ua", 1}, {"ub", 0},
                       {"uc", 0}, {"m1", -1}, {"u1", 1}, {"b0", 0}, {"m2", -1},
                       {"b_has_lights", 0}, {"b1", 0}, {"b2", 0}});
    for (const char* key : {"l1", "l2", "lights", "tname"}) {
        o.extra.set(key, std::string());
    }
    return o;
}

MapEntity entity(MapEntityKind kind, std::uint32_t id) {
    MapEntity e;
    e.kind = kind;
    e.id = id;
    e.name = "e" + std::to_string(id);
    e.extra.set("aver", 0x103);
    return e;
}

// The reader stores extra values in file order; tests build them in any order.
void sort_extra(PropertyNode& n) {
    std::stable_sort(n.properties.begin(), n.properties.end(),
                     [](const model::Property& a, const model::Property& b) { return a.key < b.key; });
    for (auto& c : n.children) {
        sort_extra(c);
    }
}

Map canonical(Map m) {
    sort_extra(m.extra);
    m.legacy_scoring = {};
    for (auto& p : m.boundaries) {
        sort_extra(p.extra);
    }
    for (auto& o : m.objects) {
        sort_extra(o.extra);
    }
    for (auto& e : m.entities) {
        // Read from the bytes in `extra` for looking at, never written (model::MapEntity).
        if (e.kind == MapEntityKind::Decal || e.kind == MapEntityKind::FireObject) {
            e.points.clear();
        }
        if (e.kind == MapEntityKind::FireObject || e.kind == MapEntityKind::Volume) {
            e.bounds.reset();
        }
        sort_extra(e.extra);
        if (e.area) {
            sort_extra(e.area->extra);
        }
    }
    return m;
}

std::uint32_t u32_at(const Bytes& b, std::size_t at) {
    std::uint32_t v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

} // namespace

TEST_CASE("e4m: rotated bridge site exposes both banks and keeps its raw record") {
    auto map = minimal_map();
    auto site = entity(MapEntityKind::Volume, 84);
    site.extra.set("sub_ver", 0x102);
    std::string bytes(118 * 2, '0');
    bytes.replace(24 * 2, 8, "0000c842"); // half-length 100
    bytes.replace(36 * 2, 8, "00002041"); // centre (10,0,0)
    bytes.replace(60 * 2, 8, "0000803f"); // rotated +Y
    bytes.replace(84 * 2, 8, "000020c1"); // minimum x -10
    site.extra.set("data", bytes);
    map.entities.push_back(site);
    const auto encoded = write_e4m(map);
    REQUIRE(encoded);
    const auto decoded = read_e4m(*encoded);
    REQUIRE(decoded);
    REQUIRE(decoded->entities.size() == 1);
    const auto& bridge = decoded->entities[0];
    REQUIRE(bridge.bounds);
    CHECK(bridge.bounds->min.x == -10);
    REQUIRE(bridge.points.size() == 2);
    CHECK(bridge.points[0] == Vec3{10, -100, 0});
    CHECK(bridge.points[1] == Vec3{10, 100, 0});
    const auto saved = write_e4m(*decoded);
    REQUIRE(saved);
    CHECK(*saved == *encoded);
}

TEST_CASE("e4m: a nonempty label after the three pair lists keeps the grid aligned") {
    auto map = minimal_map();
    map.extra.set("minimap_label", std::string("ID_TEST"));
    map.cell_grid.back() = 17;
    const auto bytes = write_e4m(map);
    REQUIRE(bytes);
    const auto decoded = read_e4m(*bytes);
    REQUIRE(decoded);
    CHECK(decoded->extra.get_string("minimap_label") == "ID_TEST");
    CHECK(decoded->cell_grid == map.cell_grid);
    const auto saved = write_e4m(*decoded);
    REQUIRE(saved);
    CHECK(*saved == *bytes);
}

TEST_CASE("e4m: an E4M+ expanded map has a 512 x 512 area grid") {
    Map map = minimal_map();
    map.terrain = {1025, 1025, 64, {-32768, -32768}, std::vector<float>(1025 * 1025, -782)};
    map.cell_grid.assign(512 * 512, 0);
    map.cell_grid.back() = 17;
    const auto bytes = write_e4m(map);
    REQUIRE(bytes);
    const auto decoded = read_e4m(*bytes);
    REQUIRE(decoded);
    CHECK(decoded->terrain.origin.x == -32768);
    CHECK(decoded->cell_grid == map.cell_grid);
    CHECK(model::cell_grid_size(*decoded) == model::GridSize{512, 512});
    const auto saved = write_e4m(*decoded);
    REQUIRE(saved);
    CHECK(*saved == *bytes);

    map.cell_grid.assign(256 * 256, 0); // the usual size does not fit this terrain
    CHECK_FALSE(write_e4m(map).ok());
}

TEST_CASE("e4m: mission conditions in the map trailer") {
    Map map = minimal_map();
    set_hex(map.extra, "trailer_prefix", 4);
    set_hex(map.extra, "trailer_suffix", 8);
    PropertyNode condition;
    condition.name = "mission_condition";
    condition.set("name", std::string("test"));
    condition.set("label", std::string("LIMIT"));
    condition.set("message", std::string("WARNING"));
    set_ints(condition, {{"type", 4}, {"flag", 0}});
    set_hex(condition, "parameters", 12);
    map.extra.children.push_back(condition);
    auto bytes = write_e4m(map);
    REQUIRE(bytes);
    const auto decoded = read_e4m(*bytes);
    REQUIRE(decoded);
    REQUIRE_FALSE(decoded->extra.children.empty());
    CHECK(decoded->extra.children.back().get_string("label") == "LIMIT");
    const auto saved = write_e4m(*decoded);
    REQUIRE(saved);
    CHECK(*saved == *bytes);
    bytes->pop_back();
    CHECK_FALSE(read_e4m(*bytes));
}

TEST_CASE("e4m: header and terrain layout") {
    const Map m = minimal_map();
    auto bytes = write_e4m(m);
    REQUIRE(bytes.ok());
    CHECK(std::memcmp(bytes->data(), "EM3M", 4) == 0);
    CHECK(u32_at(*bytes, 4) == 0x103);
    CHECK(u32_at(*bytes, 8) == 0x124);
    CHECK((*bytes)[12] == 0); // header byte of version 0x124
    CHECK(u32_at(*bytes, 13) == 7);
    CHECK(u32_at(*bytes, 17) == 3);
    CHECK(u32_at(*bytes, 21) == 2);
    // File rows run from +Y to -Y: the model's last row comes first.
    // Height z is stored as z * 16 + 32512.
    auto sample = [&](std::size_t i) {
        return static_cast<std::uint16_t>((*bytes)[25 + 2 * i] | ((*bytes)[26 + 2 * i] << 8));
    };
    CHECK(sample(0) == 32512);
    CHECK(sample(1) == 32528);
    CHECK(sample(2) == 32544);
    CHECK(sample(3) == 20000);
    CHECK(sample(5) == 20001);

    auto back = read_e4m(*bytes);
    REQUIRE(back.ok());
    CHECK(canonical(*back) == canonical(m));
}

TEST_CASE("e4m: the map's start time is written and read") {
    Map m = minimal_map();
    m.start_time = 22 * 3600 + 50 * 60 + 5;
    const auto bytes = write_e4m(m);
    REQUIRE(bytes);
    const auto back = read_e4m(*bytes);
    REQUIRE(back);
    REQUIRE(back->start_time);
    CHECK(*back->start_time == *m.start_time);
}

TEST_CASE("e4m: older native vehicle imports store an empty middle string as bytes") {
    Map m = minimal_map();
    MapObject car = object(MapObjectKind::Vehicle, 1);
    set_ints(car.extra, {{"sub_ver", 0x108}});
    set_hex(car.extra, "vehicle_a", 9);
    set_hex(car.extra, "vehicle_b", 6);
    set_hex(car.extra, "vehicle_c", 8);
    car.linked_object = "patient";
    m.objects.push_back(car);
    const auto bytes = write_e4m(m);
    REQUIRE(bytes);
    const auto back = read_e4m(*bytes);
    REQUIRE(back);
    REQUIRE(back->objects.size() == 1);
    CHECK(back->objects[0].extra.get_string("vehicle_str2") == "");
    CHECK(back->objects[0].linked_object == "patient");
}

TEST_CASE("e4m: every record kind round-trips") {
    Map m = minimal_map();
    m.precache = {"mod:Prototypes/Objects/bench.e4p"};
    m.objects.push_back(object(MapObjectKind::Object, 1));
    m.objects.push_back(object(MapObjectKind::House, 2));
    m.objects.back().children = {1};

    MapObject car = object(MapObjectKind::Vehicle, 3);
    car.parked = true;
    car.path = "traffic_car04";
    set_ints(car.extra, {{"sub_ver", 0x108}});
    set_hex(car.extra, "vehicle_a", 9);
    car.extra.set("vehicle_str2", std::string("second_path"));
    set_hex(car.extra, "vehicle_c", 8);
    car.linked_object = "ccarp_10";
    m.objects.push_back(car);

    for (std::int32_t mode : {1, 3, 4}) {
        MapObject person = object(MapObjectKind::Person, 10 + static_cast<std::uint32_t>(mode));
        set_ints(person.extra, {{"sub_ver", 0x10C}, {"pver", 0x101}, {"pmode", mode}});
        set_hex(person.extra, "person_a", 120);
        person.extra.set("person_str2", std::string());
        if (mode == 1) {
            set_hex(person.extra, "person_b", 5);
            person.extra.set("b_no_hall", 0);
            person.extra.set("waiting_point", std::string("wp_1"));
            set_hex(person.extra, "person_c", 9);
        } else {
            set_hex(person.extra, "person_b", mode == 3 ? 48 : 16);
        }
        m.objects.push_back(person);
    }
    for (auto& o : m.objects) {
        if (!o.extra.find("sub_ver")) {
            o.extra.set("sub_ver", 0x101);
        }
    }

    MapEntity path = entity(MapEntityKind::Path, 20);
    path.bounds = Aabb{};
    path.points = {{0, 0, 0}, {1, 1, 0}, {2, 0, 0}};
    set_hex(path.extra, "b8", 8);
    set_hex(path.extra, "b28", 28);
    path.path_mode = 1;
    path.widths = {125, 175};
    path.extra.set("speed", 6.f);
    path.extra.set("flag", 1);
    m.entities.push_back(path);

    MapEntity trigger = entity(MapEntityKind::Trigger, 21);
    trigger.bounds = Aabb{{0, 0, -781}, {5, 5, 719}};
    trigger.area = square(5);
    trigger.reference = "fire_zone";
    set_ints(trigger.extra, {{"ver", 0x102}, {"flags", 0x30}});
    trigger.extra.set("height", 1500.0f);
    m.entities.push_back(trigger);

    MapEntity street = entity(MapEntityKind::Street, 26);
    street.bounds = Aabb{};
    street.points = {{0, 0, -781}, {100, 0, -781}, {100, 50, -781}};
    street.widths = {120.5f, 99.0f, 0.0f};
    set_hex(street.extra, "b8", 8);
    set_hex(street.extra, "b28", 28);
    m.entities.push_back(street);

    MapEntity spawn = entity(MapEntityKind::SpawnPoint, 22);
    spawn.spawns = {{"mod:Prototypes/Persons/civil.e4p", 0.5f}};
    spawn.reference = "traffic_person01";
    spawn.points = {{-16061, 8156, -700}};
    spawn.spawn = {0, 14, 5, 2, 0};
    set_hex(spawn.extra, "b24", 24);
    set_ints(spawn.extra, {{"sver", 0x103}, {"tail_u32", 0}, {"flag_a", 1}});
    spawn.extra.set("str2", std::string());
    spawn.extra.set("radius", 100.0f);
    m.entities.push_back(spawn);

    MapEntity detail = entity(MapEntityKind::DetailPolygon, 23);
    detail.area = square(4);
    set_hex(detail.extra, "b28", 28);
    set_hex(detail.extra, "b20", 20);
    set_hex(detail.extra, "b5", 5);
    detail.mesh.emplace();
    detail.mesh->materials.push_back({"", "detail_512_grass10.dds", {}});
    detail.mesh->vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}}, {{4, 0, 0}, {0, 0, 1}, {1, 0}},
                             {{0, 4, 0}, {0, 0, 1}, {0, 1}}};
    detail.mesh->vertex_colors = {0xFFFFFFFF, 0xFF808080, 0x80FFFFFF};
    detail.mesh->triangles = {{{0, 1, 2}, 0}};
    m.entities.push_back(detail);

    MapEntity decal = entity(MapEntityKind::Decal, 24);
    decal.bounds = Aabb{};
    decal.extra.set("dver", 0x102);
    set_hex(decal.extra, "placement", 24);
    decal.mesh.emplace();
    decal.mesh->materials.push_back({"", "mod:/Textures/Decals/oil.dds", {}});
    decal.mesh->vertices = detail.mesh->vertices;
    decal.mesh->triangles = {{{0, 1, 2}, 0}, {{2, 1, 0}, 0}};
    decal.mesh->bounds = Aabb{{0, 0, 0}, {4, 4, 0}};
    m.entities.push_back(decal);

    MapEntity fire = entity(MapEntityKind::FireObject, 25);
    fire.reference = "kazonka8";
    set_hex(fire.extra, "b48", 48);
    set_hex(fire.extra, "b4", 4);
    PropertyNode particle;
    particle.name = "particles_b";
    particle.set("name", std::string("smoke01"));
    set_hex(particle, "data", 24);
    fire.extra.children.push_back(particle);
    m.entities.push_back(fire);

    m.groups = {{"squad", {"unit_1", "unit_2"}}};
    m.regions = {{"Downtown", {1, 2, 3}, 4}};

    auto bytes = write_e4m(m);
    REQUIRE_MESSAGE(bytes.ok(), (bytes.ok() ? "" : bytes.error().message));
    auto back = read_e4m(*bytes);
    REQUIRE_MESSAGE(back.ok(), (back.ok() ? "" : back.error().message));
    // Entities come back grouped by section, in section order.
    std::stable_sort(m.entities.begin(), m.entities.end(), [](const MapEntity& a, const MapEntity& b) {
        auto rank = [](MapEntityKind k) {
            constexpr MapEntityKind kOrder[] = {MapEntityKind::Path, MapEntityKind::FireObject, MapEntityKind::Trigger,
                                                MapEntityKind::Street, MapEntityKind::SpawnPoint, MapEntityKind::DetailPolygon,
                                                MapEntityKind::Decal};
            return std::find(std::begin(kOrder), std::end(kOrder), k) - std::begin(kOrder);
        };
        return rank(a.kind) < rank(b.kind);
    });
    CHECK(canonical(*back) == canonical(m));
    auto again = write_e4m(*back);
    REQUIRE(again.ok());
    CHECK(*again == *bytes);
}

TEST_CASE("e4m: version 0x105 template map") {
    Map m;
    set_ints(m.extra, {{"v1", 0x102}, {"v2", 0x105}, {"v3", 0}});
    set_hex(m.extra, "legacy_tail", 52);
    m.terrain = {2, 2, 64, {-32, -32}, {-782, -782, -782, -782}};
    m.floor_texture = "base:/maps/default/default.eft";
    auto bytes = write_e4m(m);
    REQUIRE(bytes.ok());
    CHECK(bytes->size() == 12 + 4 + 8 + 8 + 4 + m.floor_texture.size() + 1 + 52);
    auto back = read_e4m(*bytes);
    REQUIRE(back.ok());
    CHECK(canonical(*back) == canonical(m));
}

TEST_CASE("e4m: virtual object names after the polygon keep the next actor aligned") {
    auto m = minimal_map();
    auto vo = entity(MapEntityKind::VirtualObject, 1);
    vo.bounds = Aabb{};
    vo.area = square(4);
    vo.extra.set("height", 2.f);
    vo.extra.set("vover", 0x104);
    vo.extra.set("tail_prefix", std::string("010001"));
    vo.extra.set("tail_name", std::string("dust"));
    m.entities.push_back(vo);

    auto old = entity(MapEntityKind::VirtualObject, 2);
    old.bounds = vo.bounds;
    old.area = vo.area;
    old.extra.set("height", 2.f);
    old.extra.set("vover", 0x104);
    set_hex(old.extra, "tail", 8); // Earlier native imports.
    m.entities.push_back(old);
    old.id = 3;
    old.extra.set("vover", 0x103);
    set_hex(old.extra, "tail", 2);
    m.entities.push_back(old);

    auto bytes = write_e4m(m);
    REQUIRE(bytes.ok());
    auto back = read_e4m(*bytes);
    REQUIRE(back.ok());
    REQUIRE(back->entities.size() == 3);
    CHECK(back->entities[0].extra.get_string("tail_name") == "dust");
    CHECK(back->entities[1].extra.get_string("tail_name") == "");
    CHECK(back->entities[2].id == 3);
    auto written = write_e4m(*back);
    REQUIRE(written.ok());
    CHECK(*written == *bytes);

    const std::array<std::uint8_t, 4> name{'d', 'u', 's', 't'};
    auto pos = std::search(bytes->begin(), bytes->end(), name.begin(), name.end());
    REQUIRE(pos != bytes->end());
    REQUIRE(pos - bytes->begin() >= 4);
    pos[-1] = 0xff; // Length exceeds the remaining file.
    CHECK_FALSE(read_e4m(*bytes).ok());
}

TEST_CASE("e4m: open 0x102 detail polygons still carry tint and bounds") {
    auto m = minimal_map();
    auto detail = entity(MapEntityKind::DetailPolygon, 24);
    model::MapPolygon open;
    open.points = {{0, 0, 0}, {10, 0, 0}};
    open.bounds = Aabb{{0, 0, 0}, {10, 0, 0}};
    set_ints(open.extra, {{"version", 0x102}, {"flag", 0}});
    open.extra.set("tint", std::string("ffffff"));
    detail.area = open;
    set_hex(detail.extra, "b28", 28);
    set_hex(detail.extra, "b20", 20);
    set_hex(detail.extra, "b5", 5);
    detail.mesh.emplace();
    detail.mesh->materials.emplace_back().texture = "dp_cbble_8.dds";
    m.entities.push_back(detail);

    // 0x101 polygon omits tint and bounds.
    model::MapPolygon v101;
    set_ints(v101.extra, {{"version", 0x101}, {"flag", 0}});
    m.boundaries[1] = v101;

    auto bytes = write_e4m(m);
    REQUIRE(bytes.ok());
    auto back = read_e4m(*bytes);
    REQUIRE(back.ok());
    REQUIRE(back->entities.size() == 1);
    REQUIRE(back->entities[0].mesh);
    CHECK(back->entities[0].mesh->materials[0].texture == "dp_cbble_8.dds");
    CHECK(back->entities[0].area->bounds == open.bounds);
    CHECK_FALSE(back->boundaries[1].bounds.has_value());
    CHECK(canonical(*back) == canonical(m));
}

TEST_CASE("e4m: the closing lane offset comes after the path speed") {
    auto m = minimal_map();
    auto path = entity(MapEntityKind::Path, 20);
    path.bounds = Aabb{};
    path.points = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}};
    path.path_mode = 2;
    set_hex(path.extra, "b8", 8);
    set_hex(path.extra, "b28", 28);
    // Previous imports kept the bytes together: 100, 0, speed 5, closing 200, flag 1.
    path.extra.set("tail", std::string("0000c842000000000000a0400000484301"));
    m.entities.push_back(path);
    auto bytes = write_e4m(m);
    REQUIRE(bytes.ok());
    auto back = read_e4m(*bytes);
    REQUIRE(back.ok());
    auto& p = back->entities.front();
    CHECK(p.widths == std::vector<float>{100, 0, 200});
    CHECK(p.extra.get_float("speed") == 5.f);
    auto written = write_e4m(*back);
    REQUIRE(written.ok());
    CHECK(*written == *bytes);
    p.widths.pop_back();
    CHECK_FALSE(write_e4m(*back).ok());
}

TEST_CASE("e4m: malformed input fails cleanly") {
    auto bytes = write_e4m(minimal_map());
    REQUIRE(bytes.ok());

    Bytes truncated(bytes->begin(), bytes->end() - 1);
    CHECK_FALSE(read_e4m(truncated).ok());
    Bytes extended = *bytes;
    extended.push_back(0);
    auto e = read_e4m(extended);
    REQUIRE_FALSE(e.ok());
    CHECK(e.error().message.find("unread") != std::string::npos);
    Bytes bad_magic = *bytes;
    bad_magic[0] = 'X';
    CHECK_FALSE(read_e4m(bad_magic).ok());
    Bytes bad_version = *bytes;
    bad_version[8] = 0x30;
    CHECK_FALSE(read_e4m(bad_version).ok());
    Bytes huge_terrain = *bytes;
    huge_terrain[19] = 0x7F; // width
    CHECK_FALSE(read_e4m(huge_terrain).ok());
    for (std::size_t n = 0; n < bytes->size(); n += 997) {
        CHECK_FALSE(read_e4m(ByteView(bytes->data(), n)).ok());
    }
}

TEST_CASE("e4m: maps the format cannot hold are refused") {
    Map m = minimal_map();
    m.terrain.heights[0] = 0.01f; // not a multiple of 1/16
    CHECK_FALSE(write_e4m(m).ok());

    m = minimal_map();
    m.extra.properties.erase(m.extra.properties.begin()); // "v1"
    auto r = write_e4m(m);
    REQUIRE_FALSE(r.ok());
    CHECK(r.error().message.find("'v1'") != std::string::npos);

    m = minimal_map();
    m.time_gradient = "\xC4\x8D"; // U+010D has no Windows-1252 byte
    CHECK_FALSE(write_e4m(m).ok());

    m = minimal_map();
    m.boundaries.pop_back();
    CHECK_FALSE(write_e4m(m).ok());
}

TEST_CASE("eft: layout and round trip") {
    model::TerrainTexture t;
    t.tiles_x = 2;
    t.tiles_y = 1;
    t.chunk_tiles.assign(256, 1);
    t.chunk_tiles[0] = 0;
    for (std::uint8_t fill : {std::uint8_t{0x11}, std::uint8_t{0x22}}) {
        t.tiles.push_back({model::PixelFormat::Bc1, 512, 512, Bytes(131072, fill)});
    }
    auto bytes = write_eft(t);
    REQUIRE(bytes.ok());
    CHECK(bytes->size() == 1040 + 2 * 131072);
    CHECK(u32_at(*bytes, 4) == 0x101);
    CHECK(u32_at(*bytes, 8) == 2);
    CHECK(u32_at(*bytes, 20) == 1);
    CHECK((*bytes)[1040] == 0x11);
    auto back = read_eft(*bytes);
    REQUIRE(back.ok());
    CHECK(*back == t);

    Bytes short_file(bytes->begin(), bytes->end() - 8);
    CHECK_FALSE(read_eft(short_file).ok());
    t.tiles[1].width = 256;
    CHECK_FALSE(write_eft(t).ok());
}

TEST_CASE("eft: an E4M+ floor of 32 x 32 tiles in row order") {
    model::TerrainTexture t;
    t.tiles_x = t.tiles_y = 32;
    t.chunks = {32, 32};
    t.chunk_tiles.resize(1024);
    for (std::size_t i = 0; i < 1024; ++i) {
        t.chunk_tiles[i] = static_cast<std::int32_t>(i);
        t.tiles.push_back({model::PixelFormat::Bc1, 512, 512,
                           Bytes(131072, static_cast<std::uint8_t>(i / 32))});
    }
    const auto bytes = write_eft(t);
    REQUIRE(bytes);
    CHECK(bytes->size() == 1040 + std::size_t{1024} * 131072); // the table stays 256 entries
    CHECK(u32_at(*bytes, 16 + 255 * 4) == 255);
    const auto back = read_eft(*bytes);
    REQUIRE(back);
    CHECK(back->chunks == model::GridSize{32, 32});
    CHECK(back->chunk_tiles == t.chunk_tiles);
    CHECK((back->tiles == t.tiles));

    std::swap(t.chunk_tiles[0], t.chunk_tiles[1]); // the table cannot say this
    CHECK_FALSE(write_eft(t).ok());
}

TEST_CASE("e4m: entry points of called units") {
    // Two records of 44 bytes as the map stores them: an entry (drives 1193 in along +x)
    // and one whose distance is not a number seen in maps (BFERF holds such a record).
    auto record = [](float x, float y, float z, float dx, float dy, float distance,
                     std::uint32_t exit = 0, std::uint32_t medium = 0, std::uint32_t vt = 0) {
        float f[11] = {0, 0, 0, x, y, z, dx, dy, 0, distance, 0};
        std::string bytes(sizeof f, '\0');
        std::memcpy(bytes.data(), f, sizeof f);
        const std::uint32_t u[3] = {258, exit, medium};
        std::memcpy(bytes.data(), u, sizeof u);
        std::memcpy(bytes.data() + 40, &vt, 4);
        return bytes;
    };
    const std::string raw = record(-15706.9f, 1491.7f, -784.2f, 1, 0, 1193, 0, 0, 8) +
                            record(16112.1f, 1453.2f, -784.2f, 1, 0, 1.9e31f, 1, 0, 500) +
                            record(-16161.4f, 2103.6f, -784.2f, -1, 0, 0, 1, 1, 500);
    std::string hex;
    for (const char c : raw) {
        static constexpr char kDigits[] = "0123456789abcdef";
        hex += kDigits[(static_cast<unsigned char>(c) >> 4) & 15];
        hex += kDigits[static_cast<unsigned char>(c) & 15];
    }
    oe::model::Map map;
    map.extra.set("entry_points", hex);
    const auto points = oe::codec::legacy::map_entry_points(map);
    REQUIRE(points.size() == 2);
    CHECK(points[0].position.x == doctest::Approx(-15706.9f));
    CHECK(points[0].direction.x == doctest::Approx(1));
    CHECK(points[0].distance == doctest::Approx(1193));
    CHECK(points[0].kind == 258);
    CHECK_FALSE(points[0].exit);
    CHECK(points[0].medium == 0);
    CHECK(points[0].vehicle_type == 8);
    CHECK(points[1].distance == 0); // an exit
    CHECK(points[1].exit);
    CHECK(points[1].medium == 1);
    CHECK(points[1].vehicle_type == 500);
    // Nothing stored, or not hex: none.
    CHECK(oe::codec::legacy::map_entry_points(oe::model::Map{}).empty());
    map.extra.set("entry_points", std::string("xyz"));
    CHECK(oe::codec::legacy::map_entry_points(map).empty());
}

TEST_CASE("e4m: person traits from the person record") {
    // A 120-byte record laid out as docs/formats/e4m.md "Person traits" describes.
    std::array<std::uint8_t, 120> b{};
    auto put_u32 = [&](std::size_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            b[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
        }
    };
    auto put_f32 = [&](std::size_t at, float v) { put_u32(at, std::bit_cast<std::uint32_t>(v)); };
    put_u32(4, 1);       // injured
    put_f32(8, 0);       // health
    put_f32(12, 650);    // life
    put_u32(16, 2);      // INJUREREASON_SHOT
    put_u32(20, 3);
    put_u32(39, 8);      // resistances
    for (std::uint32_t i = 0; i < 8; ++i) {
        put_u32(43 + i * 8, i);
        put_f32(47 + i * 8, i == 1 ? 3000.0f : 0.0f);
    }
    put_f32(107, 0.5f);  // injured life drain
    put_f32(111, 2.0f);  // contamination life drain
    put_f32(115, 7.0f);  // medical life gain
    b[119] = 1;          // blood puddle
    static const char* kHex = "0123456789abcdef";
    std::string hex;
    for (const std::uint8_t c : b) {
        hex += kHex[c >> 4];
        hex += kHex[c & 15];
    }
    MapObject p = object(MapObjectKind::Person, 5);
    p.extra.set("person_a", hex);
    REQUIRE(oe::codec::legacy::person_traits(p));
    CHECK_FALSE(oe::codec::legacy::person_traits(p)->message_group);
    p.extra.set("b_no_hall", std::int32_t{0});
    p.extra.set("waiting_point", std::string("witnesses"));
    const auto t = oe::codec::legacy::person_traits(p);
    REQUIRE(t);
    CHECK(t->message_group == "witnesses");
    CHECK(t->injured);
    CHECK(t->health == 0);
    CHECK(t->life == 650);
    CHECK(t->injury_reason == 2);
    CHECK(t->resistance[1] == 3000);
    CHECK(t->injured_life_drain == 0.5f);
    CHECK(t->contamination_life_drain == 2);
    CHECK(t->medical_life_gain == 7);
    CHECK(t->blood_puddle);
    CHECK(t->role == 0);
    p.extra.set("pmode", std::int32_t{1});
    p.extra.set("person_b", std::string(10, '0'));
    CHECK(oe::codec::legacy::person_traits(p)->role == 1);
    p.extra.set("person_b", std::string(8, '0'));
    CHECK(oe::codec::legacy::person_traits(p)->role == 0);
    p.extra.set("pmode", std::int32_t{3});
    std::string block(96, '0');
    block[51] = '5'; // behaviour 5 at offset 25
    p.extra.set("person_b", block);
    const auto gangster = oe::codec::legacy::person_traits(p);
    REQUIRE(gangster);
    CHECK(gangster->role == 3);
    CHECK(gangster->behaviour == 5);
    p.extra.set("pmode", std::int32_t{4});
    p.extra.set("person_b", std::string(32, '0'));
    const auto swimmer = oe::codec::legacy::person_traits(p);
    REQUIRE(swimmer);
    CHECK(swimmer->role == 4);
    CHECK(swimmer->behaviour == -1);
    p.extra.set("pmode", std::int32_t{5});
    p.extra.set("person_b", std::string("0009000000"));
    const auto bird = oe::codec::legacy::person_traits(p);
    REQUIRE(bird);
    CHECK(bird->role == 5);
    CHECK(bird->behaviour == 9);
    p.extra.set("person_b", std::string("0009000100"));
    CHECK(oe::codec::legacy::person_traits(p)->behaviour == -1);

    // Not a person, or a broken record: nothing.
    MapObject o = object(MapObjectKind::Object, 6);
    o.extra.set("person_a", hex);
    CHECK_FALSE(oe::codec::legacy::person_traits(o));
    p.extra.set("person_a", std::string("00ff"));
    CHECK_FALSE(oe::codec::legacy::person_traits(p));
}

TEST_CASE("e4m: legacy scoring table is decoded from environment bytes") {
    Map m = minimal_map();
    std::vector<std::uint8_t> env(125, 0);
    auto put_i32 = [&](std::size_t index, std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        for (std::size_t k = 0; k < 4; ++k) {
            env[index * 4 + k] = static_cast<std::uint8_t>((u >> (8 * k)) & 0xff);
        }
    };
    put_i32(0, 0);
    put_i32(1, 10);
    put_i32(2, 2);
    put_i32(3, 0);
    put_i32(4, 2);
    put_i32(5, 5);
    put_i32(15, 5);
    put_i32(16, 25);
    put_i32(17, 3);
    put_i32(21, 3);
    put_i32(22, 90);
    static const char* kHex = "0123456789abcdef";
    std::string hex;
    for (const std::uint8_t c : env) {
        hex += kHex[c >> 4];
        hex += kHex[c & 15];
    }
    m.extra.set("environment", hex);
    const auto bytes = write_e4m(m);
    REQUIRE(bytes);
    const auto back = read_e4m(*bytes);
    REQUIRE(back);
    CHECK(back->legacy_scoring.valid);
    CHECK(back->legacy_scoring.injuries == model::LegacyScoreRow{0, 10, 2});
    CHECK(back->legacy_scoring.deaths == model::LegacyScoreRow{0, 2, 5});
    CHECK(back->legacy_scoring.minutes == model::LegacyScoreRow{5, 25, 3});
    CHECK(back->legacy_scoring.medal == 3);
    CHECK(back->legacy_scoring.medal_score == 90);
    const auto again = write_e4m(*back);
    REQUIRE(again);
    CHECK(*again == *bytes);
}

TEST_CASE("e4m: water current has a direction and two independent speed factors") {
    auto map = minimal_map();
    map.environment.current_direction = {0, -1, 0};
    map.environment.current_min = 0.4f;
    map.environment.current_max = 1.4f;
    auto bytes = write_e4m(map);
    REQUIRE(bytes);
    const auto decoded = read_e4m(*bytes);
    REQUIRE(decoded);
    CHECK(decoded->environment == map.environment);
    const auto saved = write_e4m(*decoded);
    REQUIRE(saved);
    CHECK(*saved == *bytes);
}

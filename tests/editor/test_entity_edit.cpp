// Editing a map's areas, lines and points (docs/editor-plan.md, phase 4): the kinds and their
// fields, polygon operations, the commands and what a saved native map keeps.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/editor/entity_edit.hpp"
#include "oe/editor/map_commands.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/editor/map_edit.hpp"
#include "oe/editor/map_files.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

using namespace oe;
using editor::ElementId;
using editor::EntityShape;
using editor::MapDocument;
using editor::MapEdit;
using K = model::MapEntityKind;

// 65 x 65 samples, 64 apart; the ground rises 10 units per sample to the east.
model::Heightfield slope() {
    model::Heightfield t;
    t.width = t.height = 65;
    t.spacing = 64;
    t.origin = {-2048, -2048};
    t.heights.resize(65 * 65);
    for (std::uint32_t row = 0; row < 65; ++row) {
        for (std::uint32_t column = 0; column < 65; ++column) {
            t.heights[row * 65 + column] = static_cast<float>(column) * 10;
        }
    }
    return t;
}

model::Map empty_map() {
    model::Map map;
    map.terrain = slope();
    return map;
}

std::vector<Vec3> square(float half = 200, float z = 0, Vec3 at = {}) {
    return {{at.x - half, at.y - half, z}, {at.x + half, at.y - half, z}, {at.x + half, at.y + half, z},
            {at.x - half, at.y + half, z}};
}

float area_xy(const model::Mesh& m) {
    double sum = 0;
    for (const auto& t : m.triangles) {
        const Vec3 &a = m.vertices[t.vertices[0]].position, &b = m.vertices[t.vertices[1]].position,
                   &c = m.vertices[t.vertices[2]].position;
        sum += std::abs((b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y)) / 2.0;
    }
    return static_cast<float>(sum);
}

// Which members of two entities differ, for a failure message (doctest cannot print the entities).
std::string differing(const model::MapEntity& a, const model::MapEntity& b) {
    std::string out;
    const auto note = [&](bool same, const char* name) {
        if (!same) {
            out += std::string(out.empty() ? "" : ", ") + name;
        }
    };
    note(a.kind == b.kind, "kind");
    note(a.id == b.id, "id");
    note(a.name == b.name, "name");
    note(a.bounds == b.bounds, "bounds");
    note(a.area == b.area, "area");
    note(a.points == b.points, "points");
    note(a.widths == b.widths, "widths");
    note(a.path_mode == b.path_mode, "path_mode");
    note(a.reference == b.reference, "reference");
    note(a.spawns == b.spawns, "spawns");
    note(a.spawn == b.spawn, "spawn");
    note(a.mesh == b.mesh, "mesh");
    note(a.waiting == b.waiting, "waiting");
    note(a.extra == b.extra, "extra");
    return out.empty() ? "nothing" : out;
}

struct Fixture {
    MapDocument d;
    editor::CommandStack history;
    MapEdit edit;
    explicit Fixture(model::Map map = empty_map())
        : history((d.set_map(std::move(map)), d), {}), edit(d, history) {}
};

} // namespace

TEST_CASE("entity edit: every kind is known, with the shape it is drawn in") {
    CHECK(editor::entity_kinds().size() == 13);
    for (const editor::EntityKindInfo& k : editor::entity_kinds()) {
        CHECK(editor::entity_info(k.kind) == &k);
        CHECK(std::string(k.name).size() > 0);
        CHECK(k.min_points >= 1);
        CHECK(editor::has_area(k.kind) == (k.shape == EntityShape::Polygon));
        // Every kind has a name field, and field ids are unique within a kind.
        const auto& fields = editor::entity_fields(k.kind);
        REQUIRE(!fields.empty());
        CHECK(std::string(fields[0].id) == "name");
        for (std::size_t i = 0; i < fields.size(); ++i) {
            for (std::size_t j = i + 1; j < fields.size(); ++j) {
                CHECK(std::string(fields[i].id) != fields[j].id);
            }
            CHECK(editor::find_field(k.kind, fields[i].id) == &fields[i]);
        }
    }
}

TEST_CASE("entity edit: a new trigger and a new virtual object start the way the game reads them") {
    const model::Heightfield terrain = slope();
    const model::MapEntity t = editor::new_entity(K::Trigger, square(), 7, terrain);
    CHECK(t.kind == K::Trigger);
    CHECK(t.id == 7);
    CHECK(t.name == "Trigger 7");
    REQUIRE(t.area);
    CHECK(t.area->points.size() == 4);
    REQUIRE(t.bounds);
    CHECK(t.bounds->min.x == -200);
    CHECK(t.bounds->max.x == 200);
    CHECK(t.bounds->max.z == doctest::Approx(5 * editor::kUnitsPerMetre)); // the height lifts the top
    CHECK(*t.extra.get_float("height") == doctest::Approx(250));
    CHECK(t.extra.get_int("flags").has_value());
    CHECK(t.points.empty()); // an area keeps its corners in `area`

    const model::MapEntity v = editor::new_entity(K::VirtualObject, square(), 8, terrain);
    CHECK(v.reference.empty());
    CHECK(!editor::entity_problem(v).empty()); // no terrain type yet
    model::MapEntity typed = v;
    typed.reference = "Deep Water";
    CHECK(editor::entity_problem(typed).empty());

    // Finishing twice changes nothing more.
    model::MapEntity again = t;
    editor::finish_entity(again, terrain);
    CHECK(again == t);
}

TEST_CASE("entity edit: fields read and write what the game reads, in metres where it is a length") {
    const model::Heightfield terrain = slope();
    model::MapEntity t = editor::new_entity(K::Trigger, square(), 1, terrain);
    const auto* height = editor::find_field(K::Trigger, "height");
    REQUIRE(height);
    CHECK(height->number(t) == doctest::Approx(5));
    CHECK(editor::set_field(t, *height, "8"));
    CHECK(*t.extra.get_float("height") == doctest::Approx(8 * editor::kUnitsPerMetre));
    CHECK(editor::set_field(t, *height, "100000")); // clamped to the field's range
    CHECK(height->number(t) == doctest::Approx(height->max));
    CHECK_FALSE(editor::set_field(t, *height, "tall"));
    CHECK_FALSE(editor::set_field(t, *height, "3 m"));
    CHECK(height->number(t) == doctest::Approx(height->max)); // a bad text changes nothing

    const auto* target = editor::find_field(K::Trigger, "target");
    REQUIRE(target);
    CHECK(editor::set_field(t, *target, "fire_engine_1"));
    CHECK(t.reference == "fire_engine_1");
    CHECK(target->text(t) == "fire_engine_1");

    // Every field of every kind: what it gets, it gives back.
    for (const editor::EntityKindInfo& k : editor::entity_kinds()) {
        model::MapEntity e = editor::new_entity(k.kind, square(), 9, terrain);
        for (const editor::EntityField& f : editor::entity_fields(k.kind)) {
            if (f.type == editor::FieldType::Text) {
                REQUIRE(f.text);
                const std::string value = std::string(f.id) == "choices" ? "a.e4p=2" : "x y";
                CHECK(editor::set_field(e, f, value));
                CHECK(f.text(e) == value);
            } else {
                REQUIRE(f.number);
                CHECK(editor::set_field(e, f, std::to_string(f.min)));
                CHECK(f.number(e) == doctest::Approx(f.min).epsilon(0.001));
            }
        }
    }
}

TEST_CASE("entity edit: points are inserted, moved and removed; a shape keeps its least") {
    const model::Heightfield terrain = slope();
    model::MapEntity t = editor::new_entity(K::Trigger, square(), 1, terrain);
    REQUIRE(editor::insert_point(t, 1, {0, -200, 0}));
    CHECK(t.area->points.size() == 5);
    CHECK(t.area->points[1].x == 0);
    CHECK_FALSE(editor::insert_point(t, 99, {}));

    const std::size_t two[] = {0, 2};
    editor::move_points(t, two, {10, 20, 30});
    CHECK(t.area->points[0].x == -190);
    CHECK(t.area->points[0].z == 30);
    CHECK(t.area->points[1].x == 0); // not moved

    CHECK(editor::remove_points(t, {4, 4, 7}) == 1); // repeats and what is not there are ignored
    CHECK(t.area->points.size() == 4);
    CHECK(editor::remove_points(t, {0}) == 1);
    CHECK(t.area->points.size() == 3);
    CHECK(editor::remove_points(t, {0, 1}) == 0); // three corners are the least of an area
    CHECK(t.area->points.size() == 3);

    // A street has a width for every point, and keeps it so.
    model::MapEntity s = editor::new_entity(K::Street, {{0, 0, 0}, {100, 0, 0}, {200, 0, 0}}, 2, terrain);
    s.widths = {10, 20, 30};
    REQUIRE(editor::insert_point(s, 1, {50, 0, 0}));
    REQUIRE(s.widths.size() == 4);
    CHECK(s.widths[0] == 10);
    CHECK(s.widths[1] == 10); // the new one has its neighbour's
    CHECK(s.widths[3] == 30);
    CHECK(editor::remove_points(s, {0}) == 1);
    CHECK(s.widths.size() == s.points.size());
    editor::reverse_points(s);
    CHECK(s.points.front().x == 200);
    CHECK(s.widths.front() == 30);
}

TEST_CASE("entity edit: path lane offsets stay with their segments") {
    const auto terrain = slope();
    auto path = editor::new_entity(K::Path, {{0, 0, 0}, {100, 0, 0}, {200, 0, 0}}, 1, terrain);
    path.widths = {50, 80};
    REQUIRE(editor::insert_point(path, 1, {50, 0, 0}));
    CHECK(path.widths == std::vector<float>{50, 50, 80});
    CHECK(editor::remove_points(path, {1}) == 1);
    path.path_mode = 2;
    editor::finish_entity(path, terrain);
    CHECK(path.widths == std::vector<float>{50, 80, 80});
    editor::reverse_points(path);
    CHECK(path.widths == std::vector<float>{80, 50, 80});
    path.path_mode = 1;
    editor::finish_entity(path, terrain);
    CHECK(path.widths == std::vector<float>{80, 50});
}

TEST_CASE("entity edit: points snap to the terrain, off the terrain they stay") {
    const model::Heightfield terrain = slope();
    // The ground rises 10 per 64 units: x = -2048 + 10 * 64 = -1408 stands on sample column 10.
    std::vector<Vec3> p = {{-1408, 0, 777}, {99999, 0, 5}};
    editor::snap_to_terrain(p, terrain);
    CHECK(p[0].z == doctest::Approx(100));
    CHECK(p[1].z == 5); // off the map
    editor::snap_to_terrain(p, terrain, 20);
    CHECK(p[0].z == doctest::Approx(120));
    CHECK(editor::ground_z(terrain, -1408, 0, -1) == doctest::Approx(100));
    CHECK(editor::ground_z(terrain, 99999, 0, -1) == -1);
}

TEST_CASE("entity edit: outlines are tested, cut into triangles and laid on the ground") {
    CHECK_FALSE(editor::self_intersects(square()));
    std::vector<Vec3> bow = {{0, 0, 0}, {100, 100, 0}, {100, 0, 0}, {0, 100, 0}};
    CHECK(editor::self_intersects(bow));
    CHECK(editor::inside_polygon(square(), 0, 0));
    CHECK_FALSE(editor::inside_polygon(square(), 500, 0));
    const auto edge = editor::nearest_edge(square(), true, {0, -500, 0});
    REQUIRE(edge);
    CHECK(edge->after == 0); // the south edge, between the first and second corner
    CHECK(edge->point.y == doctest::Approx(-200));
    CHECK(edge->distance == doctest::Approx(300));
    CHECK_FALSE(editor::nearest_edge({{0, 0, 0}}, true, {}));

    const model::Heightfield terrain = slope();
    // An L: concave, so a fan would fail. Its area is 3 squares of 100 x 100.
    std::vector<Vec3> ell = {{0, 0, 0}, {200, 0, 0}, {200, 100, 0}, {100, 100, 0}, {100, 200, 0}, {0, 200, 0}};
    const model::Mesh m = editor::polygon_surface(ell, terrain, 1e9f, 1);
    CHECK(m.triangles.size() == 4);
    CHECK(area_xy(m) == doctest::Approx(30000).epsilon(0.001));
    CHECK(m.vertex_colors.size() == m.vertices.size());
    // The same one, either way round.
    std::reverse(ell.begin(), ell.end());
    CHECK(area_xy(editor::polygon_surface(ell, terrain, 1e9f, 1)) == doctest::Approx(30000).epsilon(0.001));
    // Cut finer, it follows the ground: every vertex stands on it.
    const model::Mesh fine = editor::polygon_surface(square(300, 0, {-1408, 0, 0}), terrain, 64, 1);
    CHECK(fine.triangles.size() > 2);
    CHECK(area_xy(fine) == doctest::Approx(600.0f * 600.0f).epsilon(0.001));
    for (const auto& v : fine.vertices) {
        CHECK(v.position.z == doctest::Approx(editor::ground_z(terrain, v.position.x, v.position.y, 0)));
    }
    CHECK(editor::polygon_surface({{0, 0, 0}, {1, 0, 0}}, terrain, 64, 1).triangles.empty());
}

TEST_CASE("entity edit: creating, editing and removing entities are undoable steps") {
    Fixture f;
    const ElementId id = f.edit.create_entity(K::Trigger, square(), true, "Add trigger");
    REQUIRE(id);
    REQUIRE(f.d.map_entity(id));
    CHECK(f.d.count(editor::MapLayer::Triggers) == 1);
    CHECK(f.d.selection().contains(id));
    // On the ground: the east side stands higher on this slope.
    const model::MapEntity& made = *f.d.map_entity(id);
    CHECK(made.area->points[1].z > made.area->points[0].z);
    CHECK(made.id >= 1); // a map id of its own

    CHECK(f.edit.edit_entities({id}, [](model::MapEntity& e) { e.reference = "fire_engine_1"; }, "Set target"));
    CHECK(f.d.map_entity(id)->reference == "fire_engine_1");
    CHECK(f.d.find(id)->source == "fire_engine_1");
    // No change, no step.
    const std::size_t steps = f.history.size();
    CHECK_FALSE(f.edit.edit_entities({id}, [](model::MapEntity&) {}, "Nothing"));
    CHECK(f.history.size() == steps);

    // A gesture of many moves is one step.
    const std::uint64_t gesture = f.edit.new_gesture();
    CHECK(f.edit.move_entities({id}, {10, 0, 0}, gesture));
    const std::size_t after_first = f.history.size();
    CHECK(f.edit.move_entities({id}, {10, 0, 0}, gesture));
    CHECK(f.history.size() == after_first);
    CHECK(f.d.map_entity(id)->bounds->min.x == doctest::Approx(-180));
    REQUIRE(f.history.undo());
    CHECK(f.d.map_entity(id)->bounds->min.x == doctest::Approx(-200));
    REQUIRE(f.history.redo());
    CHECK(f.d.map_entity(id)->bounds->min.x == doctest::Approx(-180));

    f.d.selection().set(id);
    CHECK(f.edit.remove_selected());
    CHECK(f.d.find(id) == nullptr);
    CHECK(f.d.count(editor::MapLayer::Triggers) == 0);
    CHECK(f.d.native().map.entities.empty()); // a removed element is not saved
    REQUIRE(f.history.undo());
    CHECK(f.d.find(id) != nullptr);
    CHECK(f.d.native().map.entities.size() == 1);
    REQUIRE(f.history.undo()); // the moves
    REQUIRE(f.history.undo()); // the target
    REQUIRE(f.history.undo()); // the creation
    CHECK(f.d.find(id) == nullptr);
    CHECK(f.d.native().map.entities.empty());
    REQUIRE(f.history.redo());
    CHECK(f.d.find(id) != nullptr);
}

TEST_CASE("entity edit: an entity is found by name and target in the outliner's search") {
    Fixture f;
    const ElementId id = f.edit.create_entity(K::Trigger, square(), true, "Add trigger");
    f.edit.edit_entities({id}, [](model::MapEntity& e) {
        e.name = "Gate alarm";
        e.reference = "ladder_truck";
    }, "Set");
    std::vector<std::uint32_t> found;
    f.d.search("gate alarm", found);
    CHECK(found.size() == 1);
    f.d.search("ladder", found);
    CHECK(found.size() == 1);
    f.d.search("nothing like it", found);
    CHECK(found.empty());
}

TEST_CASE("entity edit: the commands are written and read back, meshes and all") {
    model::MapEntity e = editor::new_entity(K::Trigger, square(), 3, slope());
    e.mesh.emplace(editor::polygon_surface(square(), slope(), 128, 2));
    e.mesh->materials[0].texture = "mod:Textures/Detailpoly/mud.dds";
    e.mesh->materials[0].extra.set("k", std::int32_t{4});
    e.spawns = {{"mod:Prototypes/Vehicles/car.e4p", 0.5f}};
    e.waiting = model::MapWaitingPoint{{1, 0, 0}, {5, 6, 7}, 300, 6};
    e.widths = {1, 2};
    e.extra.set("text", std::string("hello"));

    editor::EntityState state{ElementId{99}, e};
    editor::ByteWriter out;
    editor::write_entity_state(out, state);
    ByteReader in(out.data());
    const auto back = editor::read_entity_state(in);
    REQUIRE(back);
    CHECK_MESSAGE(back->entity == state.entity, "differs in: " << differing(back->entity, state.entity));
    CHECK(*back == state);
    CHECK(in.at_end());

    // As commands, through the registry a journal uses.
    Fixture f;
    const auto add = editor::add_entities({state}, "Add");
    editor::ByteWriter written;
    add->write(written);
    const auto* loader = editor::map_commands().find(std::string(add->type()));
    REQUIRE(loader);
    ByteReader reader(written.data());
    const auto loaded = (*loader)(reader);
    REQUIRE(loaded);
    loaded->apply(f.d);
    REQUIRE(f.d.map_entity(ElementId{99}));
    CHECK_MESSAGE(*f.d.map_entity(ElementId{99}) == e, "differs in: " << differing(*f.d.map_entity(ElementId{99}), e));
    model::MapEntity changed = e;
    changed.name = "Renamed";
    const auto set = editor::set_entities({{ElementId{99}, e, changed}}, "Set", 5);
    editor::ByteWriter written_set;
    set->write(written_set);
    const auto* set_loader = editor::map_commands().find(std::string(set->type()));
    REQUIRE(set_loader);
    ByteReader set_reader(written_set.data());
    const auto set_loaded = (*set_loader)(set_reader);
    REQUIRE(set_loaded);
    set_loaded->apply(f.d);
    CHECK(f.d.map_entity(ElementId{99})->name == "Renamed");
    set_loaded->revert(f.d);
    CHECK(f.d.map_entity(ElementId{99})->name == e.name);
    loaded->revert(f.d);
    CHECK(f.d.find(ElementId{99}) == nullptr);

    // Cut short, it is not an entity.
    for (std::size_t n = 0; n + 1 < out.data().size(); n += 7) {
        ByteReader cut(ByteView(out.data().data(), n));
        CHECK_FALSE(editor::read_entity_state(cut).has_value());
    }
}

TEST_CASE("entity edit: made entities are the same after a native save and read") {
    Fixture f;
    const ElementId a = f.edit.create_entity(K::Trigger, square(), true, "Add");
    f.edit.edit_entities({a}, [](model::MapEntity& e) {
        e.name = "Gate alarm";
        e.reference = "ladder_truck";
        e.extra.set("height", 400.0f);
    }, "Set");
    const ElementId b = f.edit.create_entity(K::VirtualObject, square(100, 0, {500, 500, 0}), true, "Add");
    f.edit.edit_entities({b}, [](model::MapEntity& e) { e.reference = "Deep Water"; }, "Set");

    const auto files = codec::native::write_map(f.d.native());
    REQUIRE_MESSAGE(files.ok(), files.error().message);
    const auto read = codec::native::read_map(*files);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    CHECK(read->map.entities == f.d.native().map.entities);
    REQUIRE(read->map.entities.size() == 2);
    CHECK(read->map.entities[0].name == "Gate alarm");
    CHECK(*read->map.entities[0].extra.get_float("height") == doctest::Approx(400));
    CHECK(read->map.entities[1].reference == "Deep Water");

    MapDocument reopened;
    REQUIRE(reopened.read(editor::pack_map_files(*files)).ok());
    CHECK(reopened.map().entities == f.d.native().map.entities);
    CHECK(reopened.count(editor::MapLayer::Triggers) == 1);
    CHECK(reopened.count(editor::MapLayer::VirtualObjects) == 1);
}

namespace {

// The bytes of a record kept as hex in an element's extra values.
Bytes bytes_of(const model::MapEntity& e, const char* key) {
    const std::string hex = e.extra.get_string(key).value_or("");
    Bytes out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

float float_at(const Bytes& b, std::size_t at) {
    float v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

} // namespace

TEST_CASE("entity edit: a waiting point keeps its 77 bytes in step with its fields") {
    const model::Heightfield terrain = slope();
    model::MapEntity e = editor::new_entity(K::WaitingPoint, {{100, 200, 5}}, 1, terrain);
    REQUIRE(e.waiting);
    Bytes b = bytes_of(e, "data");
    REQUIRE(b.size() == 77);
    CHECK(float_at(b, 40) == doctest::Approx(100));
    CHECK(float_at(b, 44) == doctest::Approx(200));
    CHECK(float_at(b, 52) == doctest::Approx(e.waiting->radius));
    CHECK(b[57] == 0);

    CHECK(editor::set_field(e, *editor::find_field(K::WaitingPoint, "type"), "1"));
    CHECK(e.waiting->type == 6);
    CHECK(editor::set_field(e, *editor::find_field(K::WaitingPoint, "type"), "2"));
    CHECK(e.waiting->type == 7);
    CHECK(editor::set_field(e, *editor::find_field(K::WaitingPoint, "look"), "90"));
    editor::translate_entity(e, {10, 0, 0});
    editor::finish_entity(e, terrain);
    b = bytes_of(e, "data");
    REQUIRE(b.size() == 77);
    CHECK(b[57] == 7);
    CHECK(float_at(b, 40) == doctest::Approx(110));
    CHECK(e.waiting->centre.x == doctest::Approx(110));
    CHECK(float_at(b, 32) == doctest::Approx(1)); // looks along +Y
    CHECK(float_at(b, 28) == doctest::Approx(0).epsilon(0.001));
    // A record read from a map keeps the bytes it has besides the ones the fields own.
    b[70] = 0x5a;
    std::string hex;
    for (const std::uint8_t v : b) {
        hex += "0123456789abcdef"[v >> 4];
        hex += "0123456789abcdef"[v & 15];
    }
    e.extra.set("data", hex);
    CHECK(editor::set_field(e, *editor::find_field(K::WaitingPoint, "radius"), "4"));
    editor::finish_entity(e, terrain); // the editor does this after every field it sets
    CHECK(bytes_of(e, "data")[70] == 0x5a);
    CHECK(float_at(bytes_of(e, "data"), 52) == doctest::Approx(4 * editor::kUnitsPerMetre));
}

TEST_CASE("entity edit: spawn choices are written as text and read back") {
    model::MapEntity e = editor::new_entity(K::SpawnPoint, {{0, 0, 0}}, 1, slope());
    const auto* choices = editor::find_field(K::SpawnPoint, "choices");
    REQUIRE(choices);
    CHECK(editor::set_field(e, *choices, "mod:Prototypes/a.e4p=2; b.e4p;  c.e4p = 0.5 ;;"));
    REQUIRE(e.spawns.size() == 3);
    CHECK(e.spawns[0].prototype == "mod:Prototypes/a.e4p");
    CHECK(e.spawns[0].weight == doctest::Approx(2));
    CHECK(e.spawns[1].prototype == "b.e4p");
    CHECK(e.spawns[1].weight == doctest::Approx(1));
    CHECK(e.spawns[2].prototype == "c.e4p");
    CHECK(e.spawns[2].weight == doctest::Approx(0.5));
    const std::string text = choices->text(e);
    CHECK(editor::set_field(e, *choices, text));
    CHECK(choices->text(e) == text);
    CHECK(editor::set_field(e, *choices, ""));
    CHECK(e.spawns.empty());
}

TEST_CASE("entity edit: paths, streets, spawn, waiting, stopping and bridge points are made, saved and read") {
    Fixture f;
    const ElementId path = f.edit.create_entity(K::Path, {{0, 0, 0}, {500, 0, 0}, {500, 500, 0}}, true, "Add");
    const ElementId street = f.edit.create_entity(K::Street, {{0, 0, 0}, {500, 0, 0}}, true, "Add");
    const ElementId spawn = f.edit.create_entity(K::SpawnPoint, {{10, 10, 0}}, true, "Add");
    const ElementId wait = f.edit.create_entity(K::WaitingPoint, {{20, 20, 0}}, true, "Add");
    const ElementId stop = f.edit.create_entity(K::StoppingPoint, square(50, 0, {300, 300, 0}), true, "Add");
    const ElementId bridge = f.edit.create_entity(K::Volume, {{30, 30, 0}}, true, "Add");
    REQUIRE(path);
    REQUIRE(street);
    REQUIRE(spawn);
    REQUIRE(wait);
    REQUIRE(stop);
    REQUIRE(bridge);
    CHECK(f.d.map_entity(path)->points.size() == 3);
    CHECK(f.d.map_entity(street)->widths.size() == 2);
    CHECK(f.d.map_entity(spawn)->points.size() == 1);
    CHECK(f.d.map_entity(stop)->area->points.size() == 4);
    CHECK(f.d.map_entity(bridge)->name.rfind("bridge_install", 0) == 0);
    CHECK(f.d.map_entity(bridge)->points.size() == 2); // one click makes both banks
    CHECK(bytes_of(*f.d.map_entity(bridge), "data").size() == 118);
    CHECK(f.d.map_entity(wait)->waiting->centre.x == doctest::Approx(20));
    // Heights lie on the ground: the slope rises to the east.
    CHECK(f.d.map_entity(path)->points[1].z > f.d.map_entity(path)->points[0].z);

    // A street's width is kept for every point when a point is added.
    f.edit.edit_entities({street}, [](model::MapEntity& e) {
        editor::insert_point(e, 1, {250, 0, 0});
    }, "Add point");
    CHECK(f.d.map_entity(street)->points.size() == 3);
    CHECK(f.d.map_entity(street)->widths.size() == 3);

    const auto files = codec::native::write_map(f.d.native());
    REQUIRE_MESSAGE(files.ok(), files.error().message);
    const auto read = codec::native::read_map(*files);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    CHECK(read->map.entities == f.d.native().map.entities);
    MapDocument reopened;
    REQUIRE(reopened.read(editor::pack_map_files(*files)).ok());
    CHECK(reopened.map().entities == f.d.native().map.entities);
    CHECK(reopened.count(editor::MapLayer::Paths) == 1);
    CHECK(reopened.count(editor::MapLayer::Streets) == 1);
    CHECK(reopened.count(editor::MapLayer::SpawnPoints) == 1);
    CHECK(reopened.count(editor::MapLayer::WaitingPoints) == 1);
    CHECK(reopened.count(editor::MapLayer::StoppingPoints) == 1);
    CHECK(reopened.count(editor::MapLayer::Volumes) == 1);
}

TEST_CASE("entity edit: a bridge point's banks round-trip through the map's bytes") {
    const model::Heightfield terrain = slope();
    model::MapEntity bridge = editor::new_entity(K::Volume, {{0, 0, 0}, {300, 400, 0}}, 7, terrain);
    const auto written = [](const model::MapEntity& e) {
        model::Map map;
        for (const auto& [key, size] :
             {std::pair{"time", 12}, {"env_a", 23}, {"start_camera", 24}, {"minimap", 16},
              {"environment", 125}, {"freeplay_bounds", 20}, {"freeplay_camera", 24}, {"trailer", 16}}) {
            map.extra.set(key, std::string(static_cast<std::size_t>(size) * 2, '0'));
        }
        for (const char* key : {"entry_points", "pairs_0", "pairs_1", "pairs_2", "pairs_3"}) {
            map.extra.set(key, std::string());
        }
        for (const auto& [key, value] : {std::pair{"v1", 0x103}, {"v2", 0x124}, {"hdr_byte", 0}, {"v3", 7},
                                         {"pairs_flag", 0}}) {
            map.extra.set(key, value);
        }
        map.terrain = {3, 2, 64, {-64, -32}, std::vector<float>(6)};
        map.cell_grid.assign(256 * 256, 0);
        model::MapPolygon boundary;
        boundary.points = {{0, 0, 0}, {128, 0, 0}, {128, 64, 0}};
        boundary.bounds = Aabb{{0, 0, 0}, {128, 64, 0}};
        boundary.extra.set("version", 0x102);
        boundary.extra.set("flag", 1);
        boundary.extra.set("tint", std::string("ffffff"));
        map.boundaries = {boundary, boundary};
        map.entities.push_back(e);
        map.entities.back().extra.set("aver", 0x103);
        const auto bytes = codec::legacy::write_e4m(map);
        REQUIRE_MESSAGE(bytes.ok(), bytes.error().message);
        auto read = codec::legacy::read_e4m(*bytes);
        REQUIRE(read);
        REQUIRE(read->entities.size() == 1);
        return read->entities[0];
    };
    const auto check_banks = [](const model::MapEntity& e, Vec3 a, Vec3 b) {
        REQUIRE(e.points.size() == 2);
        CHECK(e.points[0].x == doctest::Approx(a.x));
        CHECK(e.points[0].y == doctest::Approx(a.y));
        CHECK(e.points[1].x == doctest::Approx(b.x));
        CHECK(e.points[1].y == doctest::Approx(b.y));
    };
    check_banks(written(bridge), {0, 0, 0}, {300, 400, 0});
    model::MapEntity third = bridge;
    CHECK_FALSE(editor::insert_point(third, 1, {100, 100, 0})); // two banks, no more
    CHECK(written(bridge).widths == bridge.widths); // half the deck's width

    // Unknown bytes before and after the known fields survive a move.
    std::string data = bridge.extra.get_string("data").value_or("");
    REQUIRE(data.size() == 118 * 2);
    data.replace(0, 2, "7f");
    data.replace(117 * 2, 2, "2a");
    bridge.extra.set("data", data);
    editor::translate_entity(bridge, {100, -50, 0});
    editor::finish_entity(bridge, terrain);
    const auto moved = written(bridge);
    check_banks(moved, {100, -50, 0}, {400, 350, 0});
    const std::string kept = moved.extra.get_string("data").value_or("");
    REQUIRE(kept.size() == 118 * 2);
    CHECK(kept.substr(0, 2) == "7f");
    CHECK(kept.substr(117 * 2, 2) == "2a");
    REQUIRE(moved.bounds);
    CHECK(moved.bounds->min.x < 100);
    CHECK(moved.bounds->max.x > 400);
}

TEST_CASE("entity edit: a two point river liquid extends its bounds to both banks") {
    model::MapEntity river;
    river.kind = K::Liquid;
    river.reference = "stream";
    river.area = model::MapPolygon{{{0, 0, 10}, {400, 0, -20}}, {}, {}};
    river.widths = {150, 50};
    editor::finish_entity(river, slope());
    CHECK(editor::entity_problem(river).empty());
    REQUIRE(river.bounds);
    CHECK(river.bounds->min.y == -200);
    CHECK(river.bounds->max.y == 200);
    CHECK(river.bounds->min.z == -20);
    CHECK(river.bounds->max.z == 10);
    river.widths.clear();
    CHECK_FALSE(editor::entity_problem(river).empty());
}

TEST_CASE("entity edit: a new liquid is flat and can be set to a level") {
    const model::Heightfield terrain = slope();
    model::MapEntity e = editor::new_entity(K::Liquid, {{0, 0, 10}, {400, 0, 30}, {400, 400, 20}, {0, 400, 0}}, 1, terrain);
    CHECK(e.reference == "Liquid0");
    REQUIRE(e.area);
    for (const Vec3& p : e.area->points) {
        CHECK(p.z == doctest::Approx(15));
    }
    const auto* level = editor::find_field(K::Liquid, "level");
    REQUIRE(level);
    CHECK(level->number(e) == doctest::Approx(15 / editor::kUnitsPerMetre));
    CHECK(editor::set_field(e, *level, "2"));
    for (const Vec3& p : e.area->points) {
        CHECK(p.z == doctest::Approx(2 * editor::kUnitsPerMetre));
    }
    e.reference.clear();
    CHECK_FALSE(editor::entity_problem(e).empty());
}

TEST_CASE("entity edit: a detail polygon is cut to the ground, fades at its edge and keeps its mesh unless its outline moves") {
    const model::Heightfield terrain = slope();
    model::MapEntity e = editor::new_entity(K::DetailPolygon, square(300, 0, {-1000, 0, 0}), 1, terrain);
    REQUIRE(e.mesh);
    CHECK(e.mesh->triangles.size() > 2);
    CHECK(editor::entity_problem(e).find("texture") != std::string::npos);
    const auto* texture = editor::find_field(K::DetailPolygon, "texture");
    REQUIRE(texture);
    CHECK(editor::set_field(e, *texture, "dp_asphalt_2.dds"));
    CHECK(editor::entity_problem(e).empty());
    CHECK(e.mesh->materials[0].texture == "dp_asphalt_2.dds");

    // Edge vertices have alpha 0, inner ones 255.
    const auto count = [&](std::uint32_t colour) {
        return std::count(e.mesh->vertex_colors.begin(), e.mesh->vertex_colors.end(), colour);
    };
    CHECK(count(0x00FFFFFFu) > 0);
    CHECK(count(0xFFFFFFFFu) > 0);
    CHECK(count(0x00FFFFFFu) + count(0xFFFFFFFFu) == static_cast<std::ptrdiff_t>(e.mesh->vertices.size()));
    // The texture coordinates are x and y over 2048, the original's.
    for (const auto& v : e.mesh->vertices) {
        CHECK(v.uv.x == doctest::Approx(v.position.x / 2048));
    }
    const auto* repeat = editor::find_field(K::DetailPolygon, "repeat");
    REQUIRE(repeat);
    CHECK(repeat->number(e) == doctest::Approx(4));
    CHECK(editor::set_field(e, *repeat, "8"));
    CHECK(repeat->number(e) == doctest::Approx(8));
    CHECK(editor::set_field(e, *repeat, "9"));

    // The blend mode is the u32 at byte 12; the bytes around it, the unknown flag too, stay.
    const auto* blend = editor::find_field(K::DetailPolygon, "blend");
    REQUIRE(blend);
    CHECK(blend->number(e) == 1); // Detail
    e.extra.set("b20", std::string("000016430000803f0100000001000000") + "00001041");
    CHECK(editor::set_field(e, *blend, "0"));
    CHECK(e.extra.get_string("b20") == "000016430000803f010000000000000000001041");
    CHECK(blend->number(e) == 0);
    CHECK(editor::set_field(e, *blend, "2"));
    CHECK(e.extra.get_string("b20") == "000016430000803f010000000200000000001041");
    CHECK(repeat->number(e) == doctest::Approx(9));
    // A value no map has reads as the usual mode; a polygon without the record gets a whole one.
    e.extra.set("b20", std::string("000016430000803f010000000700000000001041"));
    CHECK(blend->number(e) == 1);
    model::MapEntity bare;
    bare.kind = K::DetailPolygon;
    CHECK(editor::set_field(bare, *blend, "0"));
    CHECK(bare.extra.get_string("b20") == "000016430000803f000000000000000000008040");

    // Finished again with the same outline, the triangles stay (a rename must not replace them).
    model::MapEntity before = e;
    e.mesh->vertices[0].position.z += 7; // as if the original had it so
    const model::Mesh kept = *e.mesh;
    e.name = "Road";
    editor::finish_entity(e, terrain, &before);
    CHECK(*e.mesh == kept);
    // A moved outline makes them again.
    editor::translate_entity(e, {100, 0, 0});
    editor::finish_entity(e, terrain, &before);
    CHECK_FALSE(*e.mesh == kept);
    CHECK(e.mesh->materials[0].texture == "dp_asphalt_2.dds");
    CHECK(e.mesh->bounds.min.x == doctest::Approx(-1300 + 100));
}

TEST_CASE("entity edit: a decal has a quad on the ground and a placement block that follows it") {
    const model::Heightfield terrain = slope();
    model::MapEntity e = editor::new_entity(K::Decal, {{500, 100, 50}}, 1, terrain);
    REQUIRE(e.mesh);
    CHECK(e.mesh->triangles.size() >= 2);
    CHECK(editor::entity_problem(e).find("texture") != std::string::npos);
    CHECK(editor::set_field(e, *editor::find_field(K::Decal, "texture"), "mod:/Textures/Decals/x.dds"));
    CHECK(e.mesh->materials[0].texture == "mod:/Textures/Decals/x.dds");
    Bytes b = bytes_of(e, "placement");
    REQUIRE(b.size() == 24);
    CHECK(float_at(b, 12) == doctest::Approx(500));
    CHECK(float_at(b, 16) == doctest::Approx(100));
    CHECK(float_at(b, 20) == doctest::Approx(50));
    // The world box is the offsets' box moved to the position.
    CHECK(e.bounds->min.x == doctest::Approx(500 - 2 * editor::kUnitsPerMetre));
    CHECK(e.bounds->max.y == doctest::Approx(100 + 2 * editor::kUnitsPerMetre));
    for (const auto& v : e.mesh->vertices) {
        CHECK(std::abs(v.position.x) <= 2 * editor::kUnitsPerMetre + 0.01f);
    }

    // Moved: the offsets stay, the placement and the box follow.
    editor::translate_entity(e, {64, 0, 0});
    editor::finish_entity(e, terrain);
    b = bytes_of(e, "placement");
    CHECK(float_at(b, 12) == doctest::Approx(564));
    CHECK(e.bounds->min.x == doctest::Approx(564 - 2 * editor::kUnitsPerMetre));

    // Size and angle make the quad again.
    CHECK(editor::set_field(e, *editor::find_field(K::Decal, "width"), "10"));
    CHECK(editor::set_field(e, *editor::find_field(K::Decal, "length"), "2"));
    editor::finish_entity(e, terrain);
    CHECK(e.mesh->bounds.max.x - e.mesh->bounds.min.x == doctest::Approx(10 * editor::kUnitsPerMetre));
    CHECK(e.mesh->bounds.max.y - e.mesh->bounds.min.y == doctest::Approx(2 * editor::kUnitsPerMetre));
    CHECK(editor::set_field(e, *editor::find_field(K::Decal, "angle"), "90"));
    editor::finish_entity(e, terrain);
    CHECK(e.mesh->bounds.max.x - e.mesh->bounds.min.x == doctest::Approx(2 * editor::kUnitsPerMetre).epsilon(0.01));
    CHECK(e.mesh->bounds.max.y - e.mesh->bounds.min.y == doctest::Approx(10 * editor::kUnitsPerMetre).epsilon(0.01));
    CHECK(editor::find_field(K::Decal, "angle")->number(e) == doctest::Approx(90).epsilon(0.001));
    // Offsets lie a little above the ground: the ground there is the slope's height at the corner.
    for (const auto& v : e.mesh->vertices) {
        CHECK(v.position.z + 50 > 0);
    }
}

TEST_CASE("entity edit: a burning object keeps its 48 bytes where the fire code reads them") {
    const model::Heightfield terrain = slope();
    model::MapEntity e = editor::new_entity(K::FireObject, {{300, 400, 20}}, 7, terrain);
    e.reference = "kazonka8";
    CHECK(editor::set_field(e, *editor::find_field(K::FireObject, "inner"), "4"));
    CHECK(editor::set_field(e, *editor::find_field(K::FireObject, "outer"), "10"));
    editor::translate_entity(e, {10, 0, 0});
    editor::finish_entity(e, terrain);
    model::Map map;
    map.entities.push_back(e);
    const auto fires = codec::legacy::map_fire_objects(map);
    REQUIRE(fires.size() == 1);
    CHECK(fires[0].position.x == doctest::Approx(310));
    CHECK(fires[0].position.y == doctest::Approx(400));
    CHECK(fires[0].position.z == doctest::Approx(20));
    CHECK(fires[0].inner_radius == doctest::Approx(4 * editor::kUnitsPerMetre));
    CHECK(fires[0].outer_radius == doctest::Approx(10 * editor::kUnitsPerMetre));
    CHECK(fires[0].material == "kazonka8");
    // The inner radius cannot pass the outer one.
    CHECK(editor::set_field(e, *editor::find_field(K::FireObject, "inner"), "30"));
    CHECK(editor::find_field(K::FireObject, "outer")->number(e) >= 30);
}

TEST_CASE("entity edit: liquids, sounds, detail polygons, decals and burning objects are made, saved and read") {
    Fixture f;
    const ElementId liquid = f.edit.create_entity(K::Liquid, square(300, 0, {-500, -500, 0}), true, "Add");
    const ElementId sound = f.edit.create_entity(K::Sound, square(300, 0, {500, 500, 0}), true, "Add");
    const ElementId detail = f.edit.create_entity(K::DetailPolygon, square(200, 0, {0, 0, 0}), true, "Add");
    const ElementId decal = f.edit.create_entity(K::Decal, {{100, -300, 0}}, true, "Add");
    const ElementId fire = f.edit.create_entity(K::FireObject, {{-300, 300, 0}}, true, "Add");
    for (const ElementId id : {liquid, sound, detail, decal, fire}) {
        REQUIRE(id);
    }
    f.edit.edit_entities({sound}, [](model::MapEntity& e) { e.reference = "Wind01.wav"; }, "Set");
    const auto* detail_texture = editor::find_field(K::DetailPolygon, "texture");
    f.edit.edit_entities({detail}, [&](model::MapEntity& e) { editor::set_field(e, *detail_texture, "a.dds"); }, "Set");

    const auto files = codec::native::write_map(f.d.native());
    REQUIRE_MESSAGE(files.ok(), files.error().message);
    const auto read = codec::native::read_map(*files);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    CHECK(read->map.entities == f.d.native().map.entities);
    MapDocument reopened;
    REQUIRE(reopened.read(editor::pack_map_files(*files)).ok());
    CHECK(reopened.map().entities == f.d.native().map.entities);
    CHECK(reopened.count(editor::MapLayer::Liquids) == 1);
    CHECK(reopened.count(editor::MapLayer::Sounds) == 1);
    CHECK(reopened.count(editor::MapLayer::DetailPolygons) == 1);
    CHECK(reopened.count(editor::MapLayer::Decals) == 1);
    CHECK(reopened.count(editor::MapLayer::FireObjects) == 1);

    // Undo takes the detail polygon's texture back, the mesh with it.
    REQUIRE(f.history.undo());
    CHECK(f.d.map_entity(detail)->mesh->materials[0].texture.empty());
}

TEST_CASE("entity edit: entries, exits and cameras are steps of the history and survive a native save") {
    Fixture f;
    CHECK(f.d.header().entry_points.empty());
    const ElementId entry = f.edit.add_entry_point({-1000, 0, 5}, {1, 0, 0}, 6500, 0);
    const ElementId exit = f.edit.add_entry_point({-1000, 100, 5}, {-1, 0, 0}, 0, 2);
    REQUIRE(entry);
    REQUIRE(exit);
    CHECK(f.d.header().entry_points.size() == 2);
    CHECK(f.d.count(editor::MapLayer::EntryPoints) == 2);
    CHECK(f.d.find(entry)->label == "Entry #1");
    CHECK(f.d.find(exit)->label == "Exit #2");
    CHECK(f.d.find(exit)->position.y == doctest::Approx(100));

    model::MapCameraView camera{"cs0", {10, 20, 300}, 45, 30, 0};
    const ElementId cam = f.edit.add_camera(camera, false);
    const ElementId start = f.edit.add_camera({"", {0, 0, 500}, 90, 45, 0}, true);
    REQUIRE(cam);
    REQUIRE(start);
    CHECK(f.d.count(editor::MapLayer::Cameras) == 2);
    CHECK(f.d.find(cam)->label == "cs0");
    CHECK(f.d.find(start)->label == "Start camera");

    // Moving them is one step per gesture.
    f.d.selection().assign({entry, cam});
    const std::uint64_t gesture = f.edit.new_gesture();
    CHECK(f.edit.move_header(f.edit.selected_header(), {10, 0, 0}, gesture));
    const std::size_t steps = f.history.size();
    CHECK(f.edit.move_header(f.edit.selected_header(), {10, 0, 0}, gesture));
    CHECK(f.history.size() == steps);
    CHECK(f.d.header().entry_points[0].position.x == doctest::Approx(-980));
    CHECK(f.d.header().cameras[0].position.x == doctest::Approx(30));
    f.history.seal();

    // Saved into the map's header the way the original keeps it, so it reads back with the codec.
    const auto files = codec::native::write_map(f.d.native());
    REQUIRE_MESSAGE(files.ok(), files.error().message);
    const auto read = codec::native::read_map(*files);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    const auto entries = codec::legacy::map_entry_points(read->map);
    REQUIRE(entries.size() == 2);
    CHECK(entries[0] == f.d.header().entry_points[0]);
    CHECK(entries[1].kind == 2);
    CHECK(entries[1].distance == 0);
    const auto cameras = codec::legacy::map_cameras(read->map);
    REQUIRE(cameras.size() == 1);
    CHECK(cameras[0] == f.d.header().cameras[0]);
    const auto start_camera = codec::legacy::map_start_camera(read->map);
    REQUIRE(start_camera);
    CHECK(start_camera->yaw == doctest::Approx(90));

    MapDocument reopened;
    REQUIRE(reopened.read(editor::pack_map_files(*files)).ok());
    CHECK(reopened.header() == f.d.header());

    // Deleting a selected entry renumbers the rest and deselects the header's elements.
    f.d.selection().set(entry);
    CHECK(f.edit.remove_selected());
    CHECK(f.d.header().entry_points.size() == 1);
    CHECK(f.d.count(editor::MapLayer::EntryPoints) == 1);
    CHECK(f.d.header().entry_points[0].kind == 2);
    CHECK(f.d.selection().empty());
    REQUIRE(f.history.undo());
    CHECK(f.d.header().entry_points.size() == 2);
    CHECK(f.d.header().entry_points[0].distance == doctest::Approx(6500));
    REQUIRE(f.history.redo());
    CHECK(f.d.header().entry_points.size() == 1);
}

TEST_CASE("entity edit: the header's command is written and read back for the journal") {
    editor::HeaderState before, after;
    after.entry_points.push_back({{1, 2, 3}, {0, 1, 0}, 100, 1});
    after.cameras.push_back({"cs1", {4, 5, 6}, 10, 20, 30});
    after.start = model::MapCameraView{"", {7, 8, 9}, 1, 2, 3};
    const auto command = editor::set_header(before, after, "Edit header", 4);
    editor::ByteWriter written;
    command->write(written);
    const auto* loader = editor::map_commands().find(std::string(command->type()));
    REQUIRE(loader);
    ByteReader reader(written.data());
    const auto loaded = (*loader)(reader);
    REQUIRE(loaded);
    Fixture f;
    loaded->apply(f.d);
    CHECK(f.d.header() == after);
    CHECK(f.d.count(editor::MapLayer::EntryPoints) == 1);
    CHECK(f.d.count(editor::MapLayer::Cameras) == 2);
    loaded->revert(f.d);
    CHECK(f.d.header() == before);
    CHECK(f.d.count(editor::MapLayer::EntryPoints) == 0);
    CHECK(f.d.count(editor::MapLayer::Cameras) == 0);
    // Cut short, it is not a command.
    for (std::size_t n = 0; n + 1 < written.data().size(); n += 5) {
        ByteReader cut(ByteView(written.data().data(), n));
        CHECK_FALSE((*loader)(cut));
    }
}

namespace {

std::optional<model::Map> read_mod_map(const char* mod, const char* name) {
    const char* game = std::getenv("OE_GAME_DIR");
    if (!game) {
        return std::nullopt;
    }
    const std::filesystem::path mods = std::getenv("OE_MODS_DIR")
                                           ? std::filesystem::path(std::getenv("OE_MODS_DIR"))
                                           : std::filesystem::path(game).parent_path().parent_path() / "mods";
    std::ifstream in(mods / mod / "Maps" / name, std::ios::binary);
    const Bytes data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (data.empty()) {
        return std::nullopt;
    }
    auto map = codec::legacy::read_e4m(data);
    return map.ok() ? std::optional<model::Map>(std::move(*map)) : std::nullopt;
}

} // namespace

TEST_CASE("entity edit: every area, line and point of a mod's freeplay map survives the editor's own forms" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    for (const char* mod : {"Kralovske Hradiste mod", "BFERF v1.0.2"}) {
        auto map = read_mod_map(mod, "freeplay.e4m");
        if (!map) {
            continue; // the mod is not there
        }
        MESSAGE(mod << ": " << map->entities.size() << " entities");
        MapDocument d;
        d.set_map(*map);
        // Each entity as an undo step's bytes: the same record comes back.
        std::size_t meshes = 0, counted = 0;
        for (const editor::MapElement& e : d.elements()) {
            const model::MapEntity* entity = d.map_entity(e.id);
            if (!entity) {
                continue;
            }
            ++counted;
            meshes += entity->mesh ? 1 : 0;
            editor::ByteWriter out;
            editor::write_entity_state(out, *d.entity_state(e.id));
            ByteReader in(out.data());
            const auto back = editor::read_entity_state(in);
            REQUIRE(back);
            CHECK_MESSAGE(back->entity == *entity, e.label << " differs in: " << differing(back->entity, *entity));
        }
        CHECK(counted == map->entities.size());
        // The map through the document, a native save and a read: the same map, the same entities.
        const auto files = codec::native::write_map(d.native());
        REQUIRE_MESSAGE(files.ok(), files.error().message);
        const auto read = codec::native::read_map(*files);
        REQUIRE_MESSAGE(read.ok(), read.error().message);
        // The legacy writer makes the file anew from the model: the same bytes from both.
        const auto from_native = codec::legacy::write_e4m(read->map);
        const auto from_legacy = codec::legacy::write_e4m(*map);
        REQUIRE(from_native.ok());
        REQUIRE(from_legacy.ok());
        CHECK(*from_native == *from_legacy);
        CHECK(meshes > 0);
        // Removing and bringing back every entity leaves the same map.
        std::vector<ElementId> all;
        for (const editor::MapElement& e : d.elements()) {
            if (d.map_entity(e.id)) {
                all.push_back(e.id);
            }
        }
        for (const ElementId id : all) {
            d.set_removed(id, true);
        }
        CHECK(d.native().map.entities.empty());
        for (const ElementId id : all) {
            d.set_removed(id, false);
        }
        CHECK(d.native().map == *map);
    }
}

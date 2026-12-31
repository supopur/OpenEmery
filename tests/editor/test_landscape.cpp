#include "oe/editor/ground_paint.hpp"
#include "oe/editor/landscape.hpp"
#include "oe/editor/entity_edit.hpp"

#include <doctest/doctest.h>
#include <algorithm>
#include <cmath>

namespace {
using namespace oe;
using namespace oe::editor;
using K = model::MapEntityKind;

model::Map ground() {
    model::Map map;
    map.terrain = {33, 33, 50, {-800, -800}, std::vector<float>(33 * 33)};
    return map;
}

TEST_CASE("Landscape strokes are continuous, reversible, journalled and native-safe") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    Bytes bytes;
    stack.set_listener([&](Change, std::uint64_t, const Bytes& command) { bytes = command; });
    Stroke stroke;
    Brush brush;
    brush.radius = 150;
    brush.amount = 37.123f;
    stroke.sweep(doc.map().terrain, {-600, 0, 0}, {600, 0, 0}, brush);
    stroke.sweep(doc.map().terrain, {}, {}, brush);
    apply_heights(edit, stroke.changes(), "Sculpt");
    const auto sculpted = doc.map().terrain;
    for (int i = 4; i <= 28; ++i) CHECK(sculpted.heights[16 * 33 + i] == 37.125f);
    CHECK(sculpted.heights[18 * 33 + 16] < 37);
    CHECK(sculpted.heights[18 * 33 + 16] > 0);
    CHECK(sculpted.heights.front() == 0);
    auto replay = CommandStack::read_command(bytes, doc.commands());
    REQUIRE(replay);
    bytes.pop_back();
    CHECK_FALSE(CommandStack::read_command(bytes, doc.commands()));
    MapDocument saved;
    REQUIRE(saved.read(doc.write()).ok());
    CHECK(saved.map().terrain == sculpted);
    REQUIRE(stack.undo());
    CHECK(doc.map().terrain == ground().terrain);
    REQUIRE(stack.redo());
    CHECK(doc.map().terrain == sculpted);
    replay->revert(saved);
    CHECK(saved.map().terrain == ground().terrain);
    replay->apply(saved);
    CHECK(saved.map().terrain == sculpted);
}

TEST_CASE("Landscape masks, saturation, smoothing and deterministic noise") {
    auto field = ground().terrain;
    field.heights[544] = 100;
    Brush b;
    b.radius = 110;
    b.mode = Sculpt::Smooth;
    b.minimum = 10;
    Stroke smooth;
    smooth.sweep(field, {}, {}, b);
    REQUIRE(smooth.changes().size() == 1);
    CHECK(smooth.changes().front().after == 25);
    b.mode = Sculpt::Raise;
    b.amount = 60000;
    Stroke raise;
    raise.sweep(field, {}, {}, b);
    REQUIRE(raise.changes().size() == 1);
    CHECK(raise.changes()[0].after == kMaxHeight);
    b.minimum = -100;
    b.mode = Sculpt::Noise;
    b.amount = 10;
    Stroke a, c;
    a.sweep(field, {}, {}, b);
    c.sweep(field, {}, {}, b);
    const auto first = a.changes(), second = c.changes();
    REQUIRE(first.size() == second.size());
    REQUIRE_FALSE(first.empty());
    for (std::size_t i = 0; i < first.size(); ++i) CHECK(first[i].after == second[i].after);
}

TEST_CASE("Heightmap import interpolates north-first rows and signed levels") {
    const auto field = ground().terrain;
    codec::image::GrayImage image{2, 2, 16, {0, 0, 65535, 65535}};
    const auto changes = heightmap_changes(field, image, -100, 200, true);
    REQUIRE(changes.size() == field.heights.size());
    CHECK(changes.front().after == 200);
    CHECK(changes[544].after == 50);
    CHECK(changes.back().after == -100);
    image.samples.clear();
    CHECK(heightmap_changes(field, image, 0, 1, true).empty());
}

TEST_CASE("Road operations preserve endpoints, widths and grade terrain with shoulders") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    auto road = new_entity(K::Street, {{-500, 0, 0}, {500, 0, 100}}, 1, doc.map().terrain);
    road.widths = {50, 100};
    REQUIRE(shape_road(road, RoadShape::Subdivide, 100, doc.map().terrain));
    REQUIRE(road.points.size() == 11);
    CHECK(road.widths.at(5) == 75);
    CHECK(parallel_line(road, -100).at(5).y == -100);
    CHECK(road_outline(road).size() == 22);
    grade_road(edit, road, 0, 100);
    CHECK(doc.map().terrain.heights[544] == 50);
    CHECK(doc.map().terrain.heights.front() == 0);
    REQUIRE(stack.undo());
    CHECK(doc.map().terrain == ground().terrain);
    const auto start = road.points.front(), end = road.points.back();
    REQUIRE(shape_road(road, RoadShape::Round, 50, doc.map().terrain));
    CHECK(road.points.front() == start);
    CHECK(road.points.back() == end);
    CHECK(road.points.size() == road.widths.size());
}

TEST_CASE("Grading ground to a street leaves the street and what lies on its profile in place") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    const auto street = edit.create_entity(K::Street, {{-500, 0, 80}, {500, 0, 80}}, false, "street");
    const auto lane = edit.create_entity(K::Path, {{-300, 20, 80}, {300, 20, 80}}, false, "lane");
    const auto walk = edit.create_entity(K::Path, {{-300, 40, 0}, {300, 40, 0}}, false, "on the ground");
    const auto before = doc.map_entity(street)->points;
    grade_road(edit, *doc.map_entity(street), 0, 100);
    CHECK(doc.map().terrain.heights[544] == 80);
    CHECK(doc.map_entity(street)->points == before);
    CHECK(doc.map_entity(lane)->points[0].z == 80);
    CHECK(doc.map_entity(walk)->points[0].z == 80);
    REQUIRE(stack.undo());
    CHECK(doc.map().terrain == ground().terrain);
    CHECK(doc.map_entity(street)->points == before);
    CHECK(doc.map_entity(walk)->points[0].z == 0);
}

TEST_CASE("A paint drag that leaves the ground paints nothing across the gap") {
    PaintPath path;
    path.add({0, 0, 0}, 100);
    path.add({10, 0, 0}, 100); // too near the last stamp
    path.add({200, 0, 0}, 100);
    path.lift();
    path.add({2000, 0, 0}, 100);
    REQUIRE(path.pieces().size() == 2);
    CHECK(path.pieces()[0].size() == 2);
    CHECK(path.pieces()[1].size() == 1);
    for (const Vec3& p : stroke_outline(path.pieces()[0], 100)) CHECK(p.x < 1000);
    for (const Vec3& p : stroke_outline(path.pieces()[1], 100)) CHECK(p.x > 1000);
    path.clear();
    CHECK(path.pieces().empty());
}

TEST_CASE("Road junction snapping respects vertical separation and interpolates elevations") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    edit.create_entity(K::Street, {{0, -500, 50}, {0, 500, 150}}, false, "Add");
    auto road = new_entity(K::Street, {{-500, 0, 0}, {-10, 0, 0}}, 2, doc.map().terrain);
    CHECK_FALSE(connect_ends(road, doc, {}, 20, 50));
    REQUIRE(connect_ends(road, doc, {}, 20, 120));
    CHECK(road.points.back().x == 0);
    CHECK(road.points.back().z == 100);
}
} // namespace

TEST_CASE("Road sections follow bends, ignore zero lengths and retain the final usable width") {
    auto road = new_entity(K::Street, {{0, 0, 0}, {0, 0, 0}, {100, 0, 0}, {100, 100, 50}}, 1, ground().terrain);
    road.widths = {50, 50, 100, 0};
    const auto section = road_section(road, 150);
    REQUIRE(section);
    CHECK(section->centre.z == 25);
    CHECK(section->point(0, 50).x == 50);
    CHECK(section->rectangle(20, -100, 0).size() == 4);
    CHECK_FALSE(road_section(road, 201));
    CHECK(parallel_line(road, 1, true).back().x == -100);
}

TEST_CASE("Painted ground follows a sculpted interior and reverts with it in one step") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    const auto id = edit.create_entity(K::DetailPolygon,
        {{-100, -100, 0}, {100, -100, 0}, {100, 100, 0}, {-100, 100, 0}}, true, "Paint");
    edit.edit_entities({id}, [](auto& e) {
        e.extra.set("oe_follow_ground", std::int32_t{1});
        find_field(e.kind, "texture")->set_text(e, "test.dds");
    }, "Texture");
    const auto original = *doc.map_entity(id);
    apply_heights(edit, {{544, 0, 100}}, "Raise");
    REQUIRE(doc.map_entity(id)->mesh);
    CHECK(doc.map_entity(id)->mesh->bounds.max.z == 100);
    CHECK(doc.map_entity(id)->mesh->materials.front().texture == "test.dds");
    MapDocument saved;
    REQUIRE(saved.read(doc.write()).ok());
    REQUIRE(saved.map_entity(id));
    CHECK(saved.map_entity(id)->extra.get_int("oe_follow_ground") == 1);
    REQUIRE(stack.undo());
    CHECK(doc.map().terrain.heights[544] == 0);
    CHECK(*doc.map_entity(id) == original);
}TEST_CASE("Objects and lines follow sculpted ground, water does not, in one undo step") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    const auto path = edit.create_entity(K::Path, {{0, 0, 30}, {700, 700, 30}}, false, "path");
    const auto water = edit.create_entity(K::Liquid, {{-50, -50, 5}, {50, -50, 5}, {0, 50, 5}}, false, "water");
    model::MapObject object;
    object.prototype = "base:Prototypes/x.e4p";
    object.position = {0, 0, 10};
    const auto placed = edit.place({{}, object}, "place");
    Stroke stroke;
    Brush brush;
    brush.radius = 200;
    brush.hardness = 1;
    brush.amount = 100;
    stroke.sweep(doc.map().terrain, {}, {}, brush);
    apply_heights(edit, stroke.changes(), "Sculpt");
    CHECK(doc.placement(placed)->position.z == 110);
    CHECK(doc.map_entity(path)->points[0].z == 130);
    CHECK(doc.map_entity(path)->points[1].z == 30);
    CHECK(doc.map_entity(water)->area->points[0].z == 5);
    REQUIRE(stack.undo());
    CHECK(doc.placement(placed)->position.z == 10);
    CHECK(doc.map_entity(path)->points[0].z == 30);
    CHECK(doc.map().terrain == ground().terrain);
}

TEST_CASE("A paint stroke becomes one simple outline around its path") {
    const std::vector<Vec3> bend{{0, 0, 0}, {1000, 0, 0}, {1000, 800, 0}};
    const auto outline = stroke_outline(bend, 100);
    REQUIRE(outline.size() >= 6);
    CHECK(outline.size() <= 128);
    CHECK_FALSE(self_intersects(outline));
    Vec3 low = outline[0], high = outline[0];
    for (const Vec3& p : outline) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), 0};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), 0};
    }
    CHECK(low.x == doctest::Approx(-100).epsilon(0.3));
    CHECK(high.x == doctest::Approx(1100).epsilon(0.05));
    CHECK(high.y == doctest::Approx(900).epsilon(0.05));
    CHECK(stroke_outline(std::vector<Vec3>{{0, 0, 0}}, 100).size() >= 6);
}


TEST_CASE("Painting ground is one step, blends by weight, and replays from the journal") {
    MapDocument doc;
    doc.set_map(ground());
    CommandStack stack(doc, {});
    Bytes bytes;
    stack.set_listener([&](Change, std::uint64_t, const Bytes& command) { bytes = command; });
    const GroundBrush hard{200, 1, 1}, half{200, 1, 0.5f};
    const auto weight = [&](std::size_t layer, model::PaintChunk c, int x, int y) {
        const auto& tiles = doc.paint().layers.at(layer).tiles;
        const auto at = tiles.find(c);
        return at == tiles.end() ? 0 : int{at->second[static_cast<std::size_t>(y * model::kPaintSide + x)]};
    };
    PaintStroke first(doc.paint(), "Materials/a.oemat.toml");
    first.sweep(doc.map().terrain, {-300, 0, 0}, {300, 0, 0}, hard);
    CHECK(first.take_changed().size() == 4); // across the origin
    stack.push(set_paint(first.change(), "Paint"));
    CHECK(weight(0, {0, 0}, 1, 1) == 255);
    CHECK(painted_material(doc.paint(), {-100, 50, 0}) == "Materials/a.oemat.toml");
    CHECK(painted_material(doc.paint(), {0, 700, 0}).empty());

    // Another material at half strength; passing twice in one stroke adds nothing.
    PaintStroke second(doc.paint(), "Materials/b.oemat.toml");
    second.sweep(doc.map().terrain, {0, 0, 0}, {50, 0, 0}, half);
    second.sweep(doc.map().terrain, {50, 0, 0}, {0, 0, 0}, half);
    stack.push(set_paint(second.change(), "Paint"));
    CHECK(weight(0, {0, 0}, 1, 1) + weight(1, {0, 0}, 1, 1) == 255);
    CHECK(std::abs(weight(1, {0, 0}, 1, 1) - 127) <= 1);
    const auto painted = doc.paint();
    auto replay = CommandStack::read_command(bytes, doc.commands());
    REQUIRE(replay);
    bytes.pop_back();
    CHECK_FALSE(CommandStack::read_command(bytes, doc.commands()));
    REQUIRE(stack.undo());
    CHECK(doc.paint().layers.size() == 1);
    CHECK_FALSE(doc.take_paint().empty());
    replay->apply(doc);
    CHECK(doc.paint() == painted);
    replay->revert(doc);
    REQUIRE(stack.redo());
    CHECK(doc.paint() == painted);
    MapDocument saved;
    REQUIRE(saved.read(doc.write()).ok());
    CHECK(saved.paint() == painted);

    // Wiping all of it leaves no empty layers.
    PaintStroke wipe(doc.paint(), "");
    wipe.sweep(doc.map().terrain, {-300, 0, 0}, {300, 0, 0}, {600, 1, 1});
    stack.push(set_paint(wipe.change(), "Erase"));
    CHECK(doc.paint().empty());
    REQUIRE(stack.undo());
    CHECK(doc.paint() == painted);
}

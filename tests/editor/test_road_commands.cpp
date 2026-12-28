// Road edits in the editor's history.
#include "oe/editor/map_edit.hpp"
#include "oe/roads/edit.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::editor;

TEST_CASE("road edits undo, redo and replay from the journal") {
    MapDocument doc;
    model::Map map;
    map.terrain = {33, 33, 50, {-800, -800}, std::vector<float>(33 * 33)};
    doc.set_map(map);
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    Bytes bytes;
    stack.set_listener([&](Change, std::uint64_t, const Bytes& command) { bytes = command; });
    const auto revision = doc.roads_revision();
    edit.edit_roads(
        [](model::RoadNetwork& r) {
            const auto a = roads::add_node(r, {-500, 0}), b = roads::add_node(r, {500, 0});
            roads::add_segment(r, a, b, roads::straight({-500, 0}, {500, 0}), {roads::presets()[0].presets[0].lanes});
        },
        "Draw road", 0);
    const auto drawn = doc.roads();
    REQUIRE(drawn.segments.size() == 1);
    CHECK(doc.roads_revision() != revision);
    auto replay = CommandStack::read_command(bytes, doc.commands());
    REQUIRE(replay);
    REQUIRE(stack.undo());
    CHECK(doc.roads().empty());
    REQUIRE(stack.redo());
    CHECK(doc.roads() == drawn);

    MapDocument other;
    other.set_map(map);
    replay->apply(other);
    CHECK(other.roads() == drawn);

    MapDocument saved;
    REQUIRE(saved.read(doc.write()).ok());
    CHECK(saved.roads() == drawn);
}

TEST_CASE("one drag of a road is one step back") {
    MapDocument doc;
    model::Map map;
    map.terrain = {33, 33, 50, {-800, -800}, std::vector<float>(33 * 33)};
    roads::add_node(map.roads, {0, 0});
    doc.set_map(map);
    CommandStack stack(doc, {});
    MapEdit edit(doc, stack);
    const auto before = doc.roads();
    const auto gesture = edit.new_gesture();
    for (int i = 1; i <= 5; ++i) {
        edit.edit_roads([&](model::RoadNetwork& r) { r.nodes[0].position.x = static_cast<float>(i * 10); }, "Move node", gesture);
    }
    CHECK(doc.roads().nodes[0].position.x == 50);
    REQUIRE(stack.undo());
    CHECK(doc.roads() == before);
}

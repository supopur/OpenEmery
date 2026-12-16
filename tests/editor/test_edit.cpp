#include "oe/editor/gizmo.hpp"
#include "oe/editor/map_edit.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <numbers>
#include <random>
#include <set>

using namespace oe;
using editor::ElementId;
using editor::MapDocument;
using editor::MapEdit;
using editor::Motion;
using editor::Placement;
using oe::render::operator+;
using oe::render::operator-;
using oe::render::operator*;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

model::MapObject object(std::uint32_t id, const std::string& name, Vec3 at, float half = 50) {
    model::MapObject o;
    o.kind = model::MapObjectKind::Object;
    o.id = id;
    o.name = name;
    o.prototype = "mod:Prototypes/Objects/oak.e4p";
    o.category = "Objects";
    o.commands = {"Look"};
    o.position = at;
    o.bounds = {{at.x - half, at.y - half, at.z}, {at.x + half, at.y + half, at.z + 2 * half}};
    o.extra.name = "object";
    o.extra.properties = {{"a", std::int32_t{3}}, {"b", 1.5f}, {"c", std::string("text")}};
    o.extra.children.push_back({"child", {}, {}, {}});
    o.extra.child_groups = {1};
    return o;
}

model::Map row_of(int n) {
    model::Map map;
    for (int i = 0; i < n; ++i) {
        map.objects.push_back(object(static_cast<std::uint32_t>(i + 1), "Unnamed",
                                     {static_cast<float>(i) * 300, static_cast<float>(i % 3) * 100, 0},
                                     20 + static_cast<float>(i % 4) * 10));
    }
    return map;
}

// Everything that can change, live objects only, by id.
std::vector<editor::ObjectState> snapshot(const MapDocument& d) {
    std::vector<editor::ObjectState> out;
    for (const editor::MapElement& e : d.elements()) {
        if (!e.removed && editor::is_object_layer(e.layer)) {
            out.push_back(*d.state(e.id));
        }
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    return out;
}

ElementId id_of(const MapDocument& d, std::size_t index) {
    return d.object(index)->id;
}

struct Fixture {
    MapDocument d;
    editor::CommandStack history;
    MapEdit edit;
    explicit Fixture(model::Map map, editor::CommandStack::Options options = {})
        : history((d.set_map(std::move(map)), d), std::move(options)), edit(d, history) {}
    void select(std::initializer_list<std::size_t> indices) {
        std::vector<ElementId> ids;
        for (const std::size_t i : indices) {
            ids.push_back(id_of(d, i));
        }
        d.selection().assign(ids, ids.empty() ? ElementId{} : ids.front());
    }
};

// A random run of everything MapEdit does.
void edits(Fixture& f, std::uint32_t seed, int count) {
    std::mt19937 random(seed);
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    for (int i = 0; i < count; ++i) {
        std::vector<ElementId> live;
        for (const editor::MapElement& e : f.d.elements()) {
            if (!e.removed && !e.hidden) {
                live.push_back(e.id);
            }
        }
        if (live.empty()) {
            f.edit.unhide_all();
            continue;
        }
        std::vector<ElementId> some;
        for (std::size_t k = 1 + below(4); k; --k) {
            some.push_back(live[below(live.size())]);
        }
        f.d.selection().assign(some, some.front());
        const Vec3 move{static_cast<float>(below(200)) - 100, static_cast<float>(below(200)) - 100, 0};
        switch (below(12)) {
        case 0:
            f.edit.transform({move, {0, 0, 1}, 0, {1, 1, 1}}, "Move");
            break;
        case 1:
            f.edit.transform({{}, {0, 0, 1}, 0.3f, {1, 1, 1}}, "Rotate");
            break;
        case 2:
            f.edit.transform({{}, {0, 0, 1}, 0, {1.2f, 1.2f, 1.2f}}, "Scale");
            break;
        case 3:
            f.edit.duplicate(move);
            break;
        case 4:
            f.edit.remove_selected();
            break;
        case 5:
            f.edit.group_selected();
            break;
        case 6:
            f.edit.ungroup_selected();
            break;
        case 7:
            f.edit.toggle_locked_selected();
            break;
        case 8:
            f.edit.hide_selected();
            break;
        case 9:
            f.edit.align(static_cast<int>(below(3)), editor::Align::Center);
            break;
        case 10:
            f.edit.distribute(static_cast<int>(below(2)), below(2) == 1);
            break;
        default:
            f.edit.set_objects(
                f.edit.movable(), [&](model::MapObject& o) { o.name = "n" + std::to_string(below(100)); },
                "Rename");
        }
    }
}

} // namespace

TEST_CASE("editor edit: undo and redo give exactly what was there") {
    Fixture f(row_of(20));
    const auto before = snapshot(f.d);
    edits(f, 5, 300);
    const auto after = snapshot(f.d);
    REQUIRE(f.history.size() > 100);
    const std::size_t steps = f.history.size();
    while (f.history.undo()) {
    }
    CHECK(snapshot(f.d) == before);
    CHECK_FALSE(f.history.dirty());
    CHECK(f.d.live_count() == 20);
    while (f.history.redo()) {
    }
    CHECK(f.history.position() == steps);
    CHECK(snapshot(f.d) == after);
}

TEST_CASE("editor edit: old steps go to disk and come back") {
    const auto spill = std::filesystem::temp_directory_path() /
                       ("oe-test-undo-" + editor::to_string(editor::make_element_id()) + ".tmp");
    {
        Fixture f(row_of(20), {.memory_cap = 4096, .spill_file = spill});
        const auto before = snapshot(f.d);
        edits(f, 9, 200);
        const auto after = snapshot(f.d);
        CHECK(f.history.steps_on_disk() > 0);
        while (f.history.undo()) {
        }
        CHECK(snapshot(f.d) == before);
        while (f.history.redo()) {
        }
        CHECK(snapshot(f.d) == after);
        CHECK(f.history.take_problem().empty());
    }
    CHECK_FALSE(std::filesystem::exists(spill));
}

TEST_CASE("editor edit: commands come back from their bytes, and damaged ones are refused") {
    MapDocument d;
    d.set_map(row_of(3));
    const editor::ObjectState state = *d.state(id_of(d, 0));
    editor::ObjectState other = *d.state(id_of(d, 1));
    other.group = 77;
    other.locked = true;
    other.scale = {1, 2, 3};
    const Placement from = *d.placement(state.id);
    Placement to = from;
    to.position.x += 5;
    model::MapObject renamed = state.object;
    renamed.name = "Hydrant";

    std::vector<std::unique_ptr<editor::Command>> commands;
    commands.push_back(editor::add_objects({state, other}, "Place"));
    commands.push_back(editor::remove_objects({state.id, other.id}, "Delete"));
    commands.push_back(editor::set_placements({{state.id, from, to}}, "Move", 4));
    commands.push_back(editor::set_flags({{state.id, false, false, true, false}}, "Hide"));
    commands.push_back(editor::set_groups({{state.id, 0, 9}}, "Group"));
    commands.push_back(editor::set_objects({{state.id, state.object, renamed}}, "Rename"));
    for (const auto& command : commands) {
        CAPTURE(command->label());
        const Bytes bytes = editor::CommandStack::write_command(*command);
        const auto read = editor::CommandStack::read_command(bytes, editor::map_commands());
        REQUIRE(read);
        CHECK(editor::CommandStack::write_command(*read) == bytes);
        CHECK(read->label() == command->label());
        CHECK(command->bytes() > 0);
        for (std::size_t n = 0; n < bytes.size(); ++n) {
            editor::CommandStack::read_command(ByteView(bytes.data(), n), editor::map_commands());
        }
        Bytes damaged = bytes;
        std::mt19937 random(static_cast<std::uint32_t>(bytes.size()));
        for (int i = 0; i < 500; ++i) {
            damaged[random() % damaged.size()] = static_cast<std::uint8_t>(random());
            editor::CommandStack::read_command(damaged, editor::map_commands()); // must not crash
        }
    }
}

TEST_CASE("editor edit: a whole drag is one step; cancelled or dragged back, none") {
    Fixture f(row_of(5));
    f.select({0, 1});
    const auto before = snapshot(f.d);
    REQUIRE(f.edit.begin_gesture("Move"));
    for (int i = 1; i <= 30; ++i) {
        f.edit.apply_gesture({{static_cast<float>(i) * 10, 0, 0}});
    }
    f.edit.end_gesture();
    CHECK(f.history.size() == 1);
    CHECK(f.d.placement(id_of(f.d, 1))->position.x == 600);
    f.history.undo();
    CHECK(snapshot(f.d) == before);
    f.history.redo();

    const auto moved = snapshot(f.d);
    REQUIRE(f.edit.begin_gesture("Move"));
    f.edit.apply_gesture({{0, 50, 0}});
    f.edit.cancel_gesture();
    CHECK(snapshot(f.d) == moved);
    CHECK(f.history.size() == 1);
    CHECK_FALSE(f.history.can_redo());

    REQUIRE(f.edit.begin_gesture("Move"));
    f.edit.apply_gesture({{0, 50, 0}});
    f.edit.apply_gesture({});
    f.edit.end_gesture();
    CHECK(snapshot(f.d) == moved);
    CHECK(f.history.size() == 1);

    // A held key: several presses, one step.
    const std::uint64_t gesture = f.edit.new_gesture();
    f.edit.transform({{10, 0, 0}}, "Nudge", gesture);
    f.edit.transform({{10, 0, 0}}, "Nudge", gesture);
    CHECK(f.history.size() == 2);
    f.history.undo();
    CHECK(snapshot(f.d) == moved);
}

TEST_CASE("editor edit: duplicating and moving the copies is one step") {
    Fixture f(row_of(3));
    f.select({0, 1});
    const auto before = snapshot(f.d);
    for (const bool keep : {true, false}) {
        CAPTURE(keep);
        f.history.begin("Duplicate");
        REQUIRE(f.edit.duplicate({}));
        REQUIRE(f.edit.begin_gesture("Move"));
        for (int i = 1; i <= 20; ++i) {
            f.edit.apply_gesture({{0, static_cast<float>(i) * 10, 0}});
        }
        if (!keep) {
            f.edit.apply_gesture({}); // cancelled: the copies stay where they were made
        }
        f.edit.end_gesture();
        f.history.end();
        CHECK(f.history.size() == 1);
        const auto after = snapshot(f.d);
        CHECK(after.size() == before.size() + 2);
        CHECK(f.d.placement(f.d.selection().primary())->position.y == doctest::Approx(keep ? 200 : 0));
        f.history.undo();
        CHECK(snapshot(f.d) == before);
        f.history.redo();
        CHECK(snapshot(f.d) == after);
        f.history.undo();
    }
}

TEST_CASE("editor edit: moved objects stay as high above the ground") {
    Fixture f(row_of(2));
    f.edit.follow = [](float x, float) { return std::optional<float>(x / 10); };
    f.select({0});
    f.edit.transform({{100, 0, 0}}, "Move");
    CHECK(f.d.placement(id_of(f.d, 0))->position.z == doctest::Approx(10));
    CHECK(f.d.placement(id_of(f.d, 0))->bounds.min.z == doctest::Approx(10));
    f.edit.transform({{0, 0, 7}}, "Up");
    CHECK(f.d.placement(id_of(f.d, 0))->position.z == doctest::Approx(17));
}

TEST_CASE("editor snapping: to the nearest step, a step of 0 is off") {
    CHECK(editor::snap(74, 50) == 50);
    CHECK(editor::snap(76, 50) == 100);
    CHECK(editor::snap(-76, 50) == -100);
    CHECK(editor::snap(76, 0) == 76);
    CHECK(editor::snap(Vec3{24, 26, 100}, 50) == Vec3{0, 50, 100});
}

TEST_CASE("editor transform: turning, scaling and the angles of a rotation") {
    const Mat3 quarter = editor::rotation_about({0, 0, 1}, kPi / 2);
    const Vec3 v = editor::multiply(quarter, Vec3{1, 0, 0});
    CHECK(v.x == doctest::Approx(0));
    CHECK(v.y == doctest::Approx(1));
    for (const Vec3 angles : {Vec3{10, 20, 30}, Vec3{-170, 45, 120}, Vec3{0, 0, -90}, Vec3{0, 90, 40}}) {
        CAPTURE(angles.x);
        CAPTURE(angles.y);
        const Mat3 m = editor::from_euler_degrees(angles);
        const Mat3 back = editor::from_euler_degrees(editor::euler_degrees(m));
        for (std::size_t r = 0; r < 3; ++r) {
            for (std::size_t c = 0; c < 3; ++c) {
                CHECK(back.m[r][c] == doctest::Approx(m.m[r][c]).epsilon(0.001));
            }
        }
    }

    Placement p;
    p.position = {100, 0, 0};
    p.bounds = {{90, -20, 0}, {110, 20, 10}};
    const Aabb local{{-10, -20, 0}, {10, 20, 10}};
    Motion turn;
    turn.angle = kPi / 2;
    const Placement turned = editor::moved(p, turn, {0, 0, 0}, &local);
    CHECK(turned.position.x == doctest::Approx(0).epsilon(0.001));
    CHECK(turned.position.y == doctest::Approx(100));
    CHECK(turned.bounds.max.x == doctest::Approx(20));
    CHECK(turned.bounds.max.y == doctest::Approx(110));
    // About its own place it does not wander.
    CHECK(editor::moved(p, turn, p.position, &local).position == p.position);

    Motion twice;
    twice.factors = {2, 2, 2};
    const Placement scaled = editor::moved(p, twice, p.position, &local);
    CHECK(scaled.scale == Vec3{2, 2, 2});
    CHECK(scaled.bounds.min.x == doctest::Approx(80));
    CHECK(scaled.bounds.max.z == doctest::Approx(20));
    // Without the model's box the old one is scaled about the object.
    CHECK(editor::moved(p, twice, p.position, nullptr).bounds == scaled.bounds);
}

TEST_CASE("editor align and distribute") {
    const std::vector<Aabb> boxes = {
        {{0, 0, 0}, {10, 10, 10}}, {{100, 5, 0}, {130, 25, 10}}, {{20, 0, 0}, {60, 10, 10}}};
    auto low = editor::align_offsets(boxes, 0, editor::Align::Min, boxes[0]);
    CHECK(low[1] == Vec3{-100, 0, 0});
    CHECK(low[2] == Vec3{-20, 0, 0});
    auto high = editor::align_offsets(boxes, 1, editor::Align::Max, boxes[1]);
    CHECK(high[0] == Vec3{0, 15, 0});
    CHECK(high[1] == Vec3{});
    auto middle = editor::align_offsets(boxes, 0, editor::Align::Center, boxes[0]);
    CHECK(middle[1] == Vec3{-110, 0, 0});

    // By middles: 5, 40, 115 -> 5, 60, 115.
    auto spread = editor::distribute_offsets(boxes, 0, false);
    CHECK(spread[0] == Vec3{});
    CHECK(spread[1] == Vec3{});
    CHECK(spread[2] == Vec3{20, 0, 0});
    // By gaps: 130 long, 80 taken, two gaps of 25: the middle box starts at 35.
    spread = editor::distribute_offsets(boxes, 0, true);
    CHECK(spread[2] == Vec3{15, 0, 0});
    CHECK(editor::distribute_offsets({boxes.data(), 2}, 0, false)[1] == Vec3{});

    Fixture f(row_of(4));
    f.select({0, 1, 2, 3});
    REQUIRE(f.edit.align(1, editor::Align::Min));
    const float y = f.d.placement(id_of(f.d, 0))->bounds.min.y; // the primary stays
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(f.d.placement(id_of(f.d, i))->bounds.min.y == doctest::Approx(y));
    }
    REQUIRE(f.edit.distribute(0, true));
    std::vector<Aabb> now;
    for (std::size_t i = 0; i < 4; ++i) {
        now.push_back(f.d.placement(id_of(f.d, i))->bounds);
    }
    const float gap = now[1].min.x - now[0].max.x;
    CHECK(now[2].min.x - now[1].max.x == doctest::Approx(gap));
    CHECK(now[3].min.x - now[2].max.x == doctest::Approx(gap));
    CHECK(f.history.size() == 2);
}

TEST_CASE("editor copy and paste: new ids and names, groups and attachments of the copies") {
    model::Map map = row_of(3);
    map.objects[0].name = "Engine";
    map.objects[1].name = "Engine_2";
    map.objects[0].children = {map.objects[1].id, map.objects[2].id};
    Fixture f(map);
    f.select({0, 1});
    REQUIRE(f.edit.group_selected());
    const std::string text = f.edit.copy();
    REQUIRE(text.starts_with("oe-editor/objects/1:"));
    const auto r = f.edit.paste(text, Vec3{1000, 2000, 30});
    REQUIRE(r);
    CHECK(*r == 2);
    CHECK(f.d.live_count() == 5);
    REQUIRE(f.d.selection().size() == 2);

    std::set<std::uint64_t> ids;
    std::set<std::uint32_t> map_ids;
    std::multiset<std::string> names;
    for (const editor::ObjectState& s : snapshot(f.d)) {
        ids.insert(s.id.value);
        map_ids.insert(s.object.id);
        names.insert(s.object.name);
    }
    CHECK(ids.size() == 5);
    CHECK(map_ids.size() == 5);
    // Names of one object are counted up, not stacked ("Engine_2_2").
    CHECK(names == std::multiset<std::string>{"Engine", "Engine_2", "Engine_3", "Engine_4", "Unnamed"});

    std::vector<editor::ObjectState> copies;
    for (const ElementId id : f.d.selection().ids()) {
        copies.push_back(*f.d.state(id));
    }
    const auto originals = f.d.state(id_of(f.d, 0));
    CHECK(copies[0].group != 0);
    CHECK(copies[0].group == copies[1].group);
    CHECK(copies[0].group != originals->group);
    const auto& with_child = copies[0].object.children.empty() ? copies[1] : copies[0];
    REQUIRE(with_child.object.children.size() == 1); // the one that was copied too
    const auto& child = &with_child == &copies[0] ? copies[1] : copies[0];
    CHECK(with_child.object.children[0] == child.object.id);
    // Their middle at the place pasted to, the lowest on it.
    CHECK((copies[0].object.position.x + copies[1].object.position.x) / 2 == doctest::Approx(1000));
    CHECK(std::min(copies[0].object.position.z, copies[1].object.position.z) == doctest::Approx(30));

    f.history.undo();
    CHECK(f.d.live_count() == 3);

    CHECK_FALSE(f.edit.paste("hello", std::nullopt));
    CHECK_FALSE(f.edit.paste("oe-editor/objects/1:????", std::nullopt));
    CHECK_FALSE(editor::decode_objects(text.substr(0, text.size() / 2)));
}

TEST_CASE("editor duplicate: a name that several share is kept") {
    model::Map map = row_of(3);
    map.objects[0].name = map.objects[1].name = "water";
    map.objects[2].name = "gate_2";
    Fixture f(map);
    f.select({0});
    REQUIRE(f.edit.duplicate({100, 0, 0}));
    REQUIRE(f.d.selection().size() == 1);
    CHECK(f.d.map_object(f.d.selection().primary())->name == "water");
    // Nothing is called "gate": the number is part of the name.
    f.select({2});
    REQUIRE(f.edit.duplicate({100, 0, 0}));
    CHECK(f.d.map_object(f.d.selection().primary())->name == "gate_2_2");
}

TEST_CASE("editor names: the count of each name follows every change") {
    model::Map map = row_of(3);
    map.objects[0].name = "Gate";
    map.objects[1].name = map.objects[2].name = "water";
    Fixture f(map);
    CHECK(f.d.name_count("gate") == 1); // in any case
    CHECK(f.d.name_count("WATER") == 2);
    CHECK(f.d.name_count("Unnamed") == 0); // no name
    f.select({0, 1});
    const std::string text = f.edit.copy();
    for (int i = 0; i < 2; ++i) {
        const auto pasted = f.edit.paste(text, std::nullopt, "Paste");
        REQUIRE(pasted);
        REQUIRE(*pasted == 2);
    }
    CHECK(f.d.name_count("gate") == 1);
    CHECK(f.d.name_count("gate_2") == 1);
    CHECK(f.d.name_count("gate_3") == 1);
    CHECK(f.d.name_count("water") == 4);
    REQUIRE(f.edit.remove_selected()); // the second paste
    CHECK(f.d.name_count("gate_3") == 0);
    CHECK(f.d.name_count("water") == 3);
    f.history.undo(); // the removal
    f.history.undo(); // the second paste
    f.history.undo(); // the first
    CHECK(f.d.name_count("gate_2") == 0);
    CHECK(f.d.name_count("water") == 2);
    f.history.redo();
    CHECK(f.d.name_count("gate_2") == 1);
    CHECK(f.d.name_count("water") == 3);
}

TEST_CASE("editor groups, hiding and locking") {
    Fixture f(row_of(4));
    f.select({0, 1});
    REQUIRE(f.edit.group_selected());
    CHECK(f.edit.with_groups({id_of(f.d, 1)}).size() == 2);
    CHECK(f.edit.with_groups({id_of(f.d, 2)}).size() == 1);

    REQUIRE(f.edit.toggle_locked_selected());
    CHECK(f.edit.movable().empty());
    CHECK_FALSE(f.edit.pivot());
    CHECK_FALSE(f.edit.remove_selected());
    CHECK_FALSE(f.edit.transform({{1, 0, 0}}, "Move"));
    REQUIRE(f.edit.toggle_locked_selected());
    CHECK(f.edit.movable().size() == 2);

    REQUIRE(f.edit.hide_selected());
    CHECK(f.d.selection().empty());
    CHECK(f.d.find(id_of(f.d, 0))->hidden);
    f.history.undo(); // and the selection with it
    CHECK(f.d.selection().size() == 2);
    CHECK_FALSE(f.d.find(id_of(f.d, 0))->hidden);
    f.history.redo();
    REQUIRE(f.edit.unhide_all());
    CHECK_FALSE(f.d.find(id_of(f.d, 1))->hidden);
    f.select({0});
    REQUIRE(f.edit.ungroup_selected());
    CHECK(f.d.find(id_of(f.d, 0))->group == 0);
}

TEST_CASE("editor gizmo: the handle under the pointer and what dragging it does") {
    render::OrbitCamera c;
    c.target = {0, 0, 0};
    c.yaw = 0;
    c.pitch = 60 * kPi / 180;
    c.distance = 2000;
    const editor::PickView view{c.view(), c.projection(1.6f), {1280, 800}};
    editor::Gizmo gizmo;
    gizmo.size = editor::gizmo_size(view, gizmo.pivot, 100);
    const auto at = [&](Vec3 p) { return *editor::project(view, p); };
    const float d = gizmo.size;

    const Vec2 x = at({d * 0.8f, 0, 0}), y = at({0, d * 0.8f, 0});
    CHECK(editor::pick_handle(view, gizmo, editor::Tool::Move, x, 8) == editor::Handle::X);
    CHECK(editor::pick_handle(view, gizmo, editor::Tool::Move, y, 8) == editor::Handle::Y);
    CHECK(editor::pick_handle(view, gizmo, editor::Tool::Move, at({d * 0.37f, d * 0.37f, 0}), 8) ==
          editor::Handle::XY);
    CHECK(editor::pick_handle(view, gizmo, editor::Tool::Move, {5, 5}, 8) == editor::Handle::None);
    CHECK(editor::pick_handle(view, gizmo, editor::Tool::Select, x, 8) == editor::Handle::None);

    const editor::GizmoDrag along(view, gizmo, editor::Tool::Move, editor::Handle::X, x);
    Motion m = along.motion(view, at({d * 0.8f + 130, 0, 0}), {});
    CHECK(m.move.x == doctest::Approx(130).epsilon(0.01));
    CHECK(m.move.y == doctest::Approx(0));
    CHECK(along.motion(view, at({d * 0.8f + 130, 0, 0}), {50, 0, 0}).move.x == doctest::Approx(150));

    const editor::GizmoDrag plane(view, gizmo, editor::Tool::Move, editor::Handle::XY,
                                  at({d * 0.3f, d * 0.3f, 0}));
    m = plane.motion(view, at({d * 0.3f + 100, d * 0.3f - 60, 0}), {});
    CHECK(m.move.x == doctest::Approx(100).epsilon(0.01));
    CHECK(m.move.y == doctest::Approx(-60).epsilon(0.01));
    CHECK(m.move.z == doctest::Approx(0));

    // Seen from above, counter-clockwise on the screen is a positive turn about Z.
    const editor::GizmoDrag ring(view, gizmo, editor::Tool::Rotate, editor::Handle::Z, at({d, 0, 0}));
    m = ring.motion(view, at({0, d, 0}), {});
    CHECK(m.angle > 1.0f);
    CHECK(m.angle < 2.2f);
    CHECK(m.axis.z == doctest::Approx(1));
    CHECK(ring.motion(view, at({0, d, 0}), {0, kPi / 2, 0}).angle == doctest::Approx(kPi / 2));

    const editor::GizmoDrag scale(view, gizmo, editor::Tool::Scale, editor::Handle::X, at({d, 0, 0}));
    CHECK(scale.motion(view, at({2 * d, 0, 0}), {}).factors.x == doctest::Approx(2).epsilon(0.01));
    CHECK(scale.motion(view, at({-9 * d, 0, 0}), {}).factors.x > 0); // never turned inside out
}

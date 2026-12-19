#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/editor/vehicle_edit.hpp"

#include <doctest/doctest.h>

namespace {
using namespace oe;
using editor::VehicleEdit;

TEST_CASE("vehicle attachments preserve nested settings, groups and ids through recovery and native save") {
    model::PrototypeDefinition source;
    auto& root = VehicleEdit::append(source.tree.root, "Prototype");
    auto& children = VehicleEdit::append(root, "Children");
    VehicleEdit::append(children, "FireChild").set("ID", 1);
    VehicleEdit::append(children, "Child").set("ID", 2);
    children.child_groups = {2};
    root.child_groups = {1};
    source.lamps.emplace_back();
    editor::PrototypeDocument doc;
    doc.assign(source);
    editor::CommandStack history(doc, {});
    std::vector<Bytes> records;
    history.set_listener([&](editor::Change change, std::uint64_t, const Bytes& command) {
        if (change == editor::Change::Apply) {
            records.push_back(command);
        }
    });
    VehicleEdit edit(doc);
    CHECK_FALSE(edit.remove("Children", 0));
    REQUIRE(edit.remove("Children", 1));
    CHECK(edit.list("Children")->child_groups == std::vector<std::uint32_t>{1});
    REQUIRE(edit.add("Doors", "mod:door.oeproto.toml") == 0);
    auto* door = edit.part("Doors", 0);
    REQUIRE(door);
    door->children.front().set("ActionType", 3);
    door->set("custom", std::string("preserve"));
    REQUIRE(edit.add("Doors", {}, door) == 1);
    CHECK(edit.part("Doors", 1)->get_int("ID") == 3);
    CHECK(edit.part("Doors", 1)->get_string("custom") == "preserve");
    CHECK(edit.part("Doors", 1)->child("Door")->get_int("ActionType") == 3);
    REQUIRE(edit.commit(doc, history, "Add doors"));
    REQUIRE(history.undo());
    CHECK(doc.definition().tree == source.tree);
    REQUIRE(history.redo());
    CHECK(doc.lamps().size() == 1);
    editor::PrototypeDocument restored;
    restored.assign(source);
    editor::CommandStack replay(restored, {});
    REQUIRE(records.size() == 1);
    auto command = editor::CommandStack::read_command(records.front(), restored.commands());
    REQUIRE(command);
    replay.push(std::move(command));
    CHECK(restored.definition().tree == doc.definition().tree);
    editor::PrototypeDocument reopened;
    REQUIRE(reopened.read(doc.write()).ok());
    CHECK(reopened.definition().tree == doc.definition().tree);
}

TEST_CASE("vehicle locker flags are the inverse of the unit reader") {
    model::PropertyDocument tree;
    auto& node = VehicleEdit::append(tree.root, "Prototype");
    for (const auto item :
         {model::kEquipFireExtinguisher, model::kEquipShears, model::kEquipChainsaw, model::kEquipFireHose,
          model::kEquipJumppad, model::kEquipRoadblock, model::kEquipFlashGrenade, model::kEquipFireAxe}) {
        node.set("Flags", static_cast<std::int32_t>(codec::legacy::equipment_flag(item)));
        CHECK(codec::legacy::unit_prototype(tree).carries == item);
    }
}

TEST_CASE("vehicle repeated prefab placement, wheels and superstructures") {
    model::PrototypeDefinition source;
    VehicleEdit::append(source.tree.root, "Prototype");
    editor::PrototypeDocument doc;
    doc.assign(source);
    VehicleEdit edit(doc);
    CHECK_FALSE(edit.add("Children", ""));
    REQUIRE(edit.add("Children", "mod:bar.oeproto.toml") == 0);
    REQUIRE(edit.add("Children", "mod:bar.oeproto.toml") == 1);
    CHECK(edit.part("Children", 0)->get_int("ID") != edit.part("Children", 1)->get_int("ID"));
    REQUIRE(edit.add("Wheels", "mod:wheel.oeproto.toml") == 0);
    CHECK(edit.part("Wheels", 0)->child("VehicleWheel"));
    REQUIRE(edit.add("Superstructures", "mod:boom.oeproto.toml") == 0);
    CHECK(edit.part("Superstructures", 0)->child("VehicleSuperstructure"));
}
} // namespace

namespace {
TEST_CASE("prototype families follow authored traits and folder conventions") {
    using editor::PrototypeKind;
    model::PropertyNode root;
    CHECK(editor::prototype_kind(root, "mod:Prototypes/Objects/test") == PrototypeKind::Object);
    CHECK(editor::prototype_kind(root, "Prototypes/HOUSES/test") == PrototypeKind::House);
    CHECK(editor::prototype_kind(root, "Prototypes/OpenHouses/test") == PrototypeKind::OpenHouse);
    CHECK(editor::prototype_kind(root, "Prototypes/Vehicles/test") == PrototypeKind::Vehicle);
    root.set("Role", 5);
    CHECK(editor::prototype_kind(root, "custom/dog") == PrototypeKind::Person);
    root.set("isparticle", 1);
    CHECK(editor::prototype_kind(root, "custom/steam") == PrototypeKind::Particle);
}

TEST_CASE("open house walls and ceilings coexist with fire sources") {
    model::PrototypeDefinition source;
    auto& root = VehicleEdit::append(source.tree.root, "Prototype");
    VehicleEdit::append(VehicleEdit::append(root, "Children"), "FireChild").set("ID", 1);
    editor::PrototypeDocument doc;
    doc.assign(source);
    VehicleEdit edit(doc);
    REQUIRE(edit.add("Walls", "wall") == 0);
    REQUIRE(edit.add("Ceiling", "roof") == 0);
    CHECK(edit.part("Walls", 0)->get_int("Type") == 0);
    CHECK(edit.part("Ceiling", 0)->get_int("ID") == 3);
    REQUIRE(edit.add_fire_source());
    REQUIRE(edit.list("Children")->children.size() == 2);
    CHECK(edit.list("Children")->children.back().get_int("ID") == 4);
    CHECK_FALSE(edit.add("Unsupported", "test"));
}

TEST_CASE("person resistance and clip settings persist and support undo") {
    model::PrototypeDefinition source;
    auto& root = VehicleEdit::append(source.tree.root, "Prototype");
    root.set("Role", 2);
    editor::PrototypeDocument doc;
    doc.assign(source);
    editor::CommandStack history(doc, {});
    VehicleEdit edit(doc);
    edit.resistance(2, 5);
    edit.resistance(2, 250);
    edit.resistance(8, 80);
    REQUIRE(edit.list("Resistance")->children.size() == 1);
    VehicleEdit::append(*edit.list("animations", true), "animation").set("name", std::string("Walk"));
    edit.list("defanim", true)->set("name", std::string("Walk"));
    REQUIRE(edit.commit(doc, history, "Edit person"));
    editor::PrototypeDocument reopened;
    REQUIRE(reopened.read(doc.write()).ok());
    auto unit = codec::legacy::unit_prototype(reopened.definition().tree);
    REQUIRE(unit.person);
    CHECK(unit.person->resistance[2] == 250);
    CHECK(unit.animations == std::vector<std::string>{"walk"});
    REQUIRE(history.undo());
    CHECK(doc.definition().tree == source.tree);
}

TEST_CASE("physics shapes survive saving and removing a body remaps router indices") {
    model::PrototypeDefinition source;
    VehicleEdit::append(source.tree.root, "Prototype");
    editor::PrototypeDocument doc;
    doc.assign(source);
    editor::CommandStack history(doc, {});
    VehicleEdit edit(doc);
    edit.add_body();
    auto& body = edit.add_body();
    auto& sphere = VehicleEdit::add_shape(body);
    sphere.set("class", 2);
    sphere.set("radius", 12.0f);
    auto& routes = *edit.list("RouterCollisions", true);
    for (int i = 0; i < 2; ++i) {
        auto& route = VehicleEdit::append(routes, "Collision");
        route.set("body", i);
        route.set("geom", i);
        route.set("collision", 1);
    }
    REQUIRE(edit.remove_physics(0));
    REQUIRE(edit.remove_physics(0, 0));
    REQUIRE(routes.children.size() == 1);
    CHECK(routes.children.front().get_int("body") == 0);
    CHECK(routes.children.front().get_int("geom") == 0);
    CHECK_FALSE(edit.remove_physics(3));
    REQUIRE(edit.commit(doc, history, "Edit physics"));
    editor::PrototypeDocument reopened;
    REQUIRE(reopened.read(doc.write()).ok());
    const auto shapes = codec::legacy::collision_shapes(reopened.definition().tree);
    REQUIRE(shapes.size() == 1);
    CHECK(shapes[0].type == model::CollisionShape::Type::Sphere);
    CHECK(shapes[0].half.x == 12);
    REQUIRE(history.undo());
    CHECK(doc.definition().tree == source.tree);
}
} // namespace

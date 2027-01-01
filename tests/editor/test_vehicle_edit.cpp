#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/vehicle_edit.hpp"
#include "oe/render/lights.hpp"

#include <doctest/doctest.h>
#include <limits>
#include <unordered_map>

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
    // Shown intact, half and fully burnt: with 0 the game would never draw it.
    CHECK(edit.part("Children", 0)->get_int("BurnStatus") == 7);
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

TEST_CASE("fire placement moves and copies a complete source without changing nearby attachments") {
    using editor::FirePlacement;
    using Mode = FirePlacement::Mode;
    model::PrototypeDefinition source;
    auto& root = VehicleEdit::append(source.tree.root, "Prototype");
    auto& group = VehicleEdit::append(root, "Children");
    VehicleEdit::append(group, "Child").set("ID", 1);
    auto& fire = VehicleEdit::append(group, "FireChild");
    fire.set("ID", 2);
    fire.set("Material", std::string("wood"));
    fire.set("OuterRadius", 310.0f);
    VehicleEdit::append(fire, "SmallFire").set("Effect", std::string("smoke"));
    VehicleEdit::append(fire, "Custom").set("Preserve", 7);
    group.child_groups = {2};
    VehicleEdit::append(root, "FireChild").set("ID", 3);
    editor::PrototypeDocument doc;
    doc.assign(source);
    editor::CommandStack history(doc, {});

    const FirePlacement move{Mode::Move, doc.revision(), false, 1};
    REQUIRE(move.apply(doc, history, {12, -5, 37}));
    const auto moved = doc.definition().tree;
    const FirePlacement copy{Mode::Duplicate, doc.revision(), false, 1};
    REQUIRE(copy.apply(doc, history, {-4, 6, 8}));
    VehicleEdit placed(doc);
    const auto* children = placed.list("Children");
    REQUIRE(children);
    REQUIRE(children->children.size() == 3);
    CHECK(children->children[0].name == "Child");
    CHECK(children->children[1].get_float("PosX") == 12);
    CHECK(children->children[1].get_int("ID") == 2);
    const auto& duplicate = children->children.back();
    CHECK(duplicate.get_int("ID") == 4);
    CHECK(duplicate.get_float("PosX") == -4);
    CHECK(duplicate.get_float("PosY") == 6);
    CHECK(duplicate.get_float("PosZ") == 8);
    CHECK(duplicate.get_string("Material") == "wood");
    CHECK(duplicate.get_float("OuterRadius") == 310);
    CHECK(duplicate.children == children->children[1].children);
    editor::PrototypeDocument reopened;
    REQUIRE(reopened.read(doc.write()).ok());
    CHECK(reopened.write() == doc.write());
    REQUIRE(history.undo());
    CHECK(doc.definition().tree == moved);
    CHECK_FALSE(copy.apply(doc, history, {})); // stale even though the same index exists again
    REQUIRE(history.redo());
    CHECK(doc.write() == reopened.write());
    REQUIRE(history.undo());
    REQUIRE(history.undo());
    CHECK(doc.definition().tree == source.tree);
}

TEST_CASE("fire placement supports direct sources and refuses stale or invalid hits without editing") {
    using editor::FirePlacement;
    using Mode = FirePlacement::Mode;
    model::PrototypeDefinition source;
    auto& root = VehicleEdit::append(source.tree.root, "Prototype");
    VehicleEdit::append(root, "FireChild").set("ID", 1);
    editor::PrototypeDocument doc;
    doc.assign(source);
    editor::CommandStack history(doc, {});
    const FirePlacement add{Mode::Add, doc.revision()};
    CHECK_FALSE(add.apply(doc, history, {0, std::numeric_limits<float>::quiet_NaN(), 0}));
    CHECK_FALSE(history.can_undo());
    REQUIRE(add.apply(doc, history, {2, 4, 6}));
    VehicleEdit placed(doc);
    REQUIRE(placed.list("Children"));
    REQUIRE(placed.list("Children")->children.size() == 1);
    const auto& fire = placed.list("Children")->children.front();
    CHECK(fire.get_int("ID") == 2);
    CHECK(fire.get_float("PosZ") == 6);
    CHECK(fire.get_float("InnerRadius") == model::kUnitsPerMetre);
    const FirePlacement wrong{Mode::Move, doc.revision(), true, 1};
    CHECK_FALSE(wrong.apply(doc, history, {})); // the Children container
    const FirePlacement missing{Mode::Duplicate, doc.revision(), false, 20};
    CHECK_FALSE(missing.apply(doc, history, {}));
    const FirePlacement move{Mode::Move, doc.revision(), true, 0};
    REQUIRE(move.apply(doc, history, {1, 2, 3}));
    VehicleEdit moved(doc);
    CHECK(moved.root()->children.front().get_float("PosY") == 2);
    REQUIRE(history.undo());
    REQUIRE(history.undo());
    CHECK(doc.definition().tree == source.tree);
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

TEST_CASE("functional child prototypes: duplicate lightbars scope ids, disable cleanly and compartments merge") {
    // Build a reusable lightbar with a setup light and step pattern.
    model::LightSetup bar;
    model::SetupLight led;
    led.id = "led_left";
    led.position = Vec3{0, 20, 10};
    led.color = model::Color8{40, 90, 255, 255};
    led.range = 200;
    bar.lights.push_back(led);
    model::StepPattern pat;
    pat.id = "flash";
    pat.bpm = 300;
    pat.steps = 2;
    pat.rows.push_back({{"led_left"}, model::WigWag::None, 1u});
    bar.patterns.push_back(pat);
    model::LightGroupDef grp;
    grp.name = "stage3";
    grp.patterns = {"flash"};
    bar.groups.push_back(grp);
    bar.blue_switch = {"stage3"};

    // Attach the same lightbar twice on one vehicle at different X offsets.
    model::LightSetup vehicle_setup;
    Mat4 front = Mat4::identity();
    front.m[0][3] = 100.0f;
    Mat4 rear = Mat4::identity();
    rear.m[0][3] = -100.0f;
    model::merge_child_light_setup(vehicle_setup, bar, front, "c0", "bar_front", true, "front/bar/");
    model::merge_child_light_setup(vehicle_setup, bar, rear, "c1", "bar_rear", true, "rear/bar/");
    REQUIRE(vehicle_setup.lights.size() == 2);
    CHECK(vehicle_setup.lights[0].id == "c0/led_left");
    CHECK(vehicle_setup.lights[1].id == "c1/led_left");
    CHECK(vehicle_setup.lights[0].position->x == doctest::Approx(100.0f));
    CHECK(vehicle_setup.lights[1].position->x == doctest::Approx(-100.0f));
    REQUIRE(vehicle_setup.patterns.size() == 2);
    CHECK(vehicle_setup.patterns[0].id == "c0/flash");
    CHECK(vehicle_setup.patterns[1].id == "c1/flash");
    REQUIRE(vehicle_setup.groups.size() == 1);
    CHECK(vehicle_setup.groups[0].name == "stage3");
    CHECK(vehicle_setup.groups[0].patterns.size() == 2);

    // Bake into LightLibrary and verify disabling bar_front disables only its record.
    render::LightLibrary lib;
    model::Image white;
    white.width = 2;
    white.height = 2;
    white.rgba.assign(16, 255);
    const auto set_id = lib.add({}, Aabb{{-150, -50, 0}, {150, 50, 100}},
                                [&](render::LightTextureKind, const std::string&) { return &white; }, &vehicle_setup);
    REQUIRE(set_id.has_value());
    const auto& range = lib.set(*set_id);
    REQUIRE(range.record_count == 2);
    REQUIRE(range.record_attachments.size() == 2);

    render::LightFrameBuilder builder;
    builder.begin(lib, nullptr, 0.0, 0.0, true);
    render::LightSwitches sw;
    const std::string groups_on[] = {"stage3"};
    const std::string off_att[] = {"bar_front"};
    sw.on_groups = groups_on;
    sw.disabled_attachments = off_att;
    builder.add(*set_id, Mat4::identity(), sw);
    builder.end();
    REQUIRE(builder.frame().objects.size() == 1);
    const auto& obj = builder.frame().objects.front();
    // Exactly one of the two lightbars is disabled.
    const bool r0_off = (obj.disabled[0] & 1u) != 0;
    const bool r1_off = (obj.disabled[0] & 2u) != 0;
    CHECK(r0_off != r1_off);

    // Qualified switches run the same pattern independently and the shared switch still drives both.
    sw.disabled_attachments = {};
    sw.sync = 2;
    const auto check_bars = [&](const std::string& group, double t, float left, float right) {
        sw.on_groups = std::span(&group, 1);
        builder.begin(lib, nullptr, t, 0.016, true);
        const auto* active = builder.add(*set_id, Mat4::identity(), sw);
        REQUIRE(active);
        CHECK(render::linked_light_level(builder.frame(), *active, range.first_record) == left);
        CHECK(render::linked_light_level(builder.frame(), *active, range.first_record + 1) == right);
    };
    check_bars("front/bar/stage3", 0.05, 1, 0);
    check_bars("rear/bar/stage3", 0.05, 0, 1);
    check_bars("rear/bar/stage3", 0.25, 0, 0);
    check_bars("stage3", 0.05, 1, 1);

    // Repeated paths use the same suffixes for beacon switches as for mesh children.
    auto& beacon = bar.beacons.emplace_back();
    beacon.id = "rotor";
    beacon.groups = {"stage3"};
    model::LightSetup twins;
    model::merge_child_light_setup(twins, bar, front, "c0", "bar", true, "bar/");
    model::merge_child_light_setup(twins, bar, rear, "c1", "bar", true, "bar/");
    const auto both = lib.add({}, Aabb{}, [&](render::LightTextureKind, const std::string&) {
        return &white;
    }, &twins);
    REQUIRE(both);
    const auto& twin_set = lib.set(*both);
    CHECK(twin_set.group_names == std::vector<std::string>{"stage3", "bar/stage3", "bar/stage3#2"});
    CHECK(twin_set.beacon_masks == std::vector<std::uint32_t>{0b011, 0b101});

    // Compartment prototype with door, equipment, siren and command merges into parent UnitPrototype.
    model::PrototypeDefinition comp_def;
    auto& comp_root = VehicleEdit::append(comp_def.tree.root, "Prototype");
    comp_root.set("Flags", static_cast<std::int32_t>(1u << 16)); // OF_HAS_FIRE_EXTINGUISHER
    comp_root.set("Siren", std::string("mod:Audio/FX/siren_comp.wav"));
    auto& comp_cmds = VehicleEdit::append(comp_root, "commands");
    VehicleEdit::append(comp_cmds, "command").set("name", std::string("UseComp"));
    auto& comp_doors = VehicleEdit::append(comp_root, "Doors");
    auto& comp_door = VehicleEdit::append(comp_doors, "Child");
    comp_door.set("Name", std::string("shutter"));
    comp_door.set("PosX", 10.0f);
    comp_door.set("PosY", 20.0f);
    auto& door_meta = VehicleEdit::append(comp_door, "Door");
    door_meta.set("ActionType", 1);

    model::PrototypeDefinition bar_def;
    VehicleEdit::append(bar_def.tree.root, "Prototype");
    bar_def.setup = bar;
    auto& mount = VehicleEdit::append(comp_root, "Children");
    for (int i = 0; i < 2; ++i) {
        auto& child = VehicleEdit::append(mount, "Child");
        child.set("Name", std::string("bar"));
        child.set("Filename", std::string("mod:Prototypes/bar.oeproto.toml"));
        child.set("PosX", 10.f * static_cast<float>(i));
        child.set("Instantiate", i);
    }
    const auto bar_text = codec::native::write_prototype(bar_def);
    model::PrototypeDefinition veh_def;
    auto& veh_root = VehicleEdit::append(veh_def.tree.root, "Prototype");
    veh_root.set("NumPassengers", 2);
    auto& veh_children = VehicleEdit::append(veh_root, "Children");
    auto& c_comp = VehicleEdit::append(veh_children, "Child");
    c_comp.set("Name", std::string("comp"));
    c_comp.set("Filename", std::string("mod:Prototypes/comp.oeproto.toml"));
    c_comp.set("PosX", 50.0f);
    c_comp.set("Instantiate", 1);
    // Also test cycle resilience: attach parent to itself.
    auto& c_cycle = VehicleEdit::append(veh_children, "Child");
    c_cycle.set("Name", std::string("self_ref"));
    c_cycle.set("Filename", std::string("mod:Prototypes/veh.oeproto.toml"));

    const std::string comp_text = codec::native::write_prototype(comp_def);
    const std::string veh_text = codec::native::write_prototype(veh_def);
    std::unordered_map<std::string, Bytes> files{
        {"mod:Prototypes/bar.oeproto.toml", Bytes(bar_text.begin(), bar_text.end())},
        {"mod:Prototypes/comp.oeproto.toml", Bytes(comp_text.begin(), comp_text.end())},
        {"mod:Prototypes/veh.oeproto.toml", Bytes(veh_text.begin(), veh_text.end())},
    };
    const auto reader = [&](const std::string& p) -> std::optional<Bytes> {
        if (const auto it = files.find(p); it != files.end()) {
            return it->second;
        }
        return std::nullopt;
    };
    const auto data = codec::legacy::prototype_data(reader, "mod:Prototypes/veh.oeproto.toml", {});
    REQUIRE(data.unit.has_value());
    REQUIRE(data.unit->doors.size() == 1);
    CHECK(data.unit->doors[0].name == "comp/shutter");
    CHECK(data.unit->doors[0].attachment == "comp");
    CHECK(data.unit->doors[0].position.x == doctest::Approx(60.0f));
    CHECK(data.unit->doors[0].position.y == doctest::Approx(20.0f));
    REQUIRE(!data.unit->children.empty());
    CHECK((data.unit->children[0].carries & model::kEquipFireExtinguisher) != 0);
    CHECK(data.unit->children[0].siren == "mod:Audio/FX/siren_comp.wav");
    REQUIRE(data.unit->children[0].commands.size() == 1);
    CHECK(data.unit->children[0].commands[0] == "UseComp");
    REQUIRE(data.unit->children.size() == 4);
    CHECK(data.unit->children[2].name == "comp/bar");
    CHECK_FALSE(data.unit->children[2].instantiate);
    CHECK(data.unit->children[3].name == "comp/bar#2");
    CHECK(data.unit->children[3].mesh);
    CHECK(data.unit->children[3].position.x == doctest::Approx(60));
    CHECK(data.unit->light_groups ==
          std::vector<std::string>{"comp/bar/stage3", "comp/bar/stage3#2", "stage3"});
}
} // namespace

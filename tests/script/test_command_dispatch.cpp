// The command bar, default actions and running commands (legacy_command_dispatch.hpp)
// against small command scripts (scripts/dispatch.script).
#include "oe/model/vehicle_type.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/script/legacy_interface.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdio>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::script;

namespace {

std::string read_script(const char* name) {
    const std::string path = std::string(OE_TEST_SCRIPT_DIR) + "/" + name;
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        std::size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        std::fclose(f);
    }
    return text;
}

std::vector<std::string> names(const std::vector<CommandButton>& bar) {
    std::vector<std::string> out;
    for (const auto& b : bar) out.push_back(b.name);
    return out;
}

} // namespace

TEST_CASE("command dispatch: a self-executing button with floor targets also competes on the map") {
    sim::SimSetup setup;
    setup.units["truck"].commands = {"Toggle", "Direct"};
    sim::Simulation sim(setup);
    const auto truck = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "truck", "", {}, 0, sim::PlayerId{1}});
    const auto other = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "truck", "", {500, 0, 0}, 0, sim::PlayerId{1}});
    vfs::Vfs fs;
    auto created = LegacyScriptHost::create(fs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/map.script", R"(
        object Toggle : CommandScript {
            Toggle() { SetRestrictions(RESTRICT_SELFEXECUTE); SetValidTargets(ACTOR_VEHICLE); }
            void PushActions(GameObject *c, Actor *t, int n) {}
        };
        object Direct : CommandScript {
            Direct() { SetRestrictions(RESTRICT_SELFEXECUTE); SetValidTargets(ACTOR_FLOOR | ACTOR_OBJECT); }
            void PushActions(GameObject *c, Actor *t, int n) {}
        };
    )"));
    CHECK(press_command(host, sim, "Direct", truck).ran);
    CHECK(default_command(host, sim, truck, sim::kNoObject, {}) == "Direct");
    CHECK(run_command(host, sim, "Direct", truck, sim::kNoObject, {}).ran);
    CHECK_FALSE(check_target(host, sim, "Direct", truck, other, {}).valid);
    CHECK_FALSE(check_target(host, sim, "Toggle", truck, other, {}).valid);
    CHECK_FALSE(run_command(host, sim, "Toggle", truck, sim::kNoObject, {}).ran);
}

TEST_CASE("command dispatch: bar, default actions, running commands") {
    sim::SimSetup setup;
    model::UnitPrototype truck, medic;
    truck.commands = {"MoveTo", "EmptyCar", "GoHome", "LightOff", "LightOn", "Hidden", "PersonOnly", "SomeFlag"};
    medic.commands = {"MoveTo", "EnterCar", "Heal", "GetAxe", "GetShears", "PersonOnly"};
    setup.units.emplace("truck.e4p", truck);
    setup.units.emplace("medic.e4p", medic);
    sim::Simulation sim(setup);
    const sim::ObjectId car = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "truck.e4p", "truck", {0, 0, 0}, 0, sim::PlayerId{1}});
    const sim::ObjectId doc = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "medic.e4p", "medic", {500, 0, 0}, 0, sim::PlayerId{1}});
    const sim::ObjectId doc2 = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "medic.e4p", "medic2", {600, 0, 0}, 0, sim::PlayerId{1}});
    REQUIRE(sim.world().exists(doc2));

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/dispatch.script", read_script("dispatch.script")));
    const auto has = [&](sim::ObjectId id, const char* name) {
        return sim.world().find_command(sim.world().slot(id), name) != nullptr;
    };

    SUBCASE("the bar: group order, one member per group, CheckPossible, callers, flags") {
        const sim::ObjectId units[] = {car};
        auto bar = command_bar(host, sim, units);
        // LightOff comes first in the list, but LightOn passes CheckGroupVisibility. Hidden's
        // CheckPossible fails: it keeps its place, greyed (the original: BFERF's VCmdDebug
        // without Shift). PersonOnly is not for a vehicle, SomeFlag has no script.
        CHECK(names(bar) == std::vector<std::string>{"MoveTo", "EmptyCar", "GoHome", "Hidden", "LightOn"});
        CHECK(bar[0].icon == "moveto");
        CHECK(bar[1].icon == "emptycar"); // no SetIcon: the name
        CHECK(bar[1].self_execute);
        CHECK_FALSE(bar[0].self_execute);
        CHECK(bar[3].enabled);
        CHECK_FALSE(bar[3].possible);
        CHECK(bar[2].possible);
        CHECK(bar[4].possible);
        sim.execute(sim::cmd::AssignCommand{car, "LightIsOn"});
        CHECK(names(command_bar(host, sim, units))[4] == "LightOff");
        sim.execute(sim::cmd::EnableCommand{car, "GoHome", false});
        bar = command_bar(host, sim, units);
        REQUIRE(bar.size() == 5);
        CHECK_FALSE(bar[2].enabled);
        CHECK(bar[2].possible); // CheckPossible is not asked for a disabled command

        // Visibility picks LightOff first even when only LightOn is possible.
        sim.execute(sim::cmd::AssignCommand{car, "BothVisible"});
        bar = command_bar(host, sim, units);
        REQUIRE(bar.size() == 5);
        CHECK(bar[4].name == "LightOff");
        CHECK_FALSE(bar[4].possible);
        sim.execute(sim::cmd::EnableCommand{car, "LightOff", false});
        CHECK(names(command_bar(host, sim, units))[4] == "LightOn");

        const sim::ObjectId medics[] = {doc};
        bar = command_bar(host, sim, medics);
        // Ungrouped commands first, then the equipment (group 100), each in list order.
        CHECK(names(bar) ==
              std::vector<std::string>{"MoveTo", "EnterCar", "Heal", "PersonOnly", "GetAxe", "GetShears"});
        CHECK(bar[4].equipment);
        CHECK(bar[5].equipment);
        CHECK(bar[4].label == "FetchAxe");

        // Several units: what they share, in the first unit's order.
        const sim::ObjectId both[] = {doc, car};
        CHECK(names(command_bar(host, sim, both)) == std::vector<std::string>{"MoveTo"});
        const sim::ObjectId two_medics[] = {doc, doc2};
        CHECK(command_bar(host, sim, two_medics).size() == 6);
    }

    SUBCASE("default actions") {
        // On the ground: no self-click command accepts it, so the first command (moving).
        CHECK(default_command(host, sim, doc, sim::kNoObject, {100, 100, 0}) == "MoveTo");
        // A rejected walk to a vehicle falls through to boarding, even with MoveTo picked.
        REQUIRE_FALSE(check_target(host, sim, "MoveTo", doc, car, {}).valid);
        const sim::ObjectId units[] = {doc};
        const auto board = choose_command(host, sim, units, car, {});
        CHECK(board.command == "EnterCar");
        CHECK(board.check.cursor == "entercar");
        CHECK(choose_command(host, sim, units, car, {}, false, "MoveTo").command == "EnterCar");
        sim.execute(sim::cmd::EnableCommand{doc, "EnterCar", false});
        CHECK(default_command(host, sim, doc, car, {}) == "GetAxe");
        sim.execute(sim::cmd::EnableCommand{doc, "EnterCar", true});
        // On a person: Heal (300); EnterCar's valid targets leave it out.
        CHECK(default_command(host, sim, doc, doc2, {600, 0, 0}) == "Heal");
        // On itself: the double-clickable commands; GoHome raises itself when loaded.
        CHECK(default_command(host, sim, car, car, {0, 0, 0}) == "EmptyCar");
        sim.execute(sim::cmd::AssignCommand{car, "Loaded"});
        CHECK(default_command(host, sim, car, car, {0, 0, 0}) == "GoHome");
        // A unit that cannot move has no default on the ground.
        sim.execute(sim::cmd::AssignCommand{doc, "CannotMove"});
        CHECK(default_command(host, sim, doc, sim::kNoObject, {100, 100, 0}).empty());
    }

    SUBCASE("self-click picks the tool while a double-click uses the first double-clickable command") {
        const sim::ObjectId doctors[] = {doc, doc2};
        const auto choice = choose_command(host, sim, doctors, doc2, {});
        CHECK(choice.activate);
        CHECK(choice.command == "Heal");
        CHECK_FALSE(has(doc, "RanHeal"));
        // EnterCar refuses a person as a target but can still be armed on self.
        sim.execute(sim::cmd::EnableCommand{doc, "Heal", false});
        const auto tool = choose_command(host, sim, doctors, doc, {});
        CHECK(tool.activate);
        CHECK(tool.command == "EnterCar");
        CHECK_FALSE(check_target(host, sim, "EnterCar", doc, doc, {}).valid);
        CHECK(choose_command(host, sim, doctors, doc, {}, true).command.empty());
        const sim::ObjectId truck_only[] = {car};
        sim.execute(sim::cmd::AssignCommand{car, "Loaded"});
        CHECK(choose_command(host, sim, truck_only, car, {}).command == "GoHome");
        CHECK(choose_command(host, sim, truck_only, car, {}, true).command == "EmptyCar");
    }

    SUBCASE("one command for the selection, with a representative visible to every caller") {
        const sim::ObjectId mixed[] = {doc, car};
        CHECK(choose_command(host, sim, mixed, doc2, {}).command.empty());
        CHECK(choose_command(host, sim, mixed, sim::kNoObject, {}).command == "MoveTo");
        const sim::ObjectId doctors[] = {doc, doc2};
        for (auto unit : doctors) {
            for (const char* command : {"LightOn", "LightOff", "GroupAlternative"}) {
                sim.execute(sim::cmd::AssignCommand{unit, command});
            }
        }
        sim.execute(sim::cmd::AssignCommand{doc, "LightIsOn"});
        sim.execute(sim::cmd::AssignCommand{doc, "Unavailable"});
        const auto bar = command_bar(host, sim, doctors);
        const auto group = std::find_if(bar.begin(), bar.end(), [](const auto& button) {
            return button.name == "GroupAlternative";
        });
        REQUIRE(group != bar.end());
        CHECK(group->possible);
        CHECK(choose_command(host, sim, doctors, doc, {}).command == "Heal");
        for (auto unit : doctors) {
            for (const char* command : {"Heal", "EnterCar", "PersonOnly"}) {
                sim.execute(sim::cmd::EnableCommand{unit, command, false});
            }
        }
        CHECK(choose_command(host, sim, doctors, doc, {}).command == "GroupAlternative");
    }

    SUBCASE("running a command") {
        CommandRun r = run_command(host, sim, "entercar", doc, car, {0, 0, 0});
        CHECK(r.ran);
        CHECK(r.deselect);
        CHECK_FALSE(r.keep_current);
        CHECK(has(doc, "RanEnterCar"));
        // A target the command refuses: nothing runs.
        r = run_command(host, sim, "EnterCar", doc2, doc, {0, 0, 0});
        CHECK_FALSE(r.ran);
        CHECK_FALSE(has(doc2, "RanEnterCar"));
        // A command the unit does not have.
        CHECK_FALSE(run_command(host, sim, "EmptyCar", doc, doc, {0, 0, 0}).ran);
        r = run_command(host, sim, "Heal", doc, doc2, {0, 0, 0});
        CHECK(r.keep_current);
        r = run_command(host, sim, "MoveTo", doc, sim::kNoObject, {50, 50, 0});
        CHECK(r.ran);
        CHECK_FALSE(r.deselect); // SetDeselectCaller(false)

        const TargetCheck t = check_target(host, sim, "EnterCar", doc, car, {0, 0, 0});
        CHECK(t.valid);
        CHECK(t.cursor == "entercar");
        CHECK(t.priority == 200);
        CHECK_FALSE(check_target(host, sim, "EnterCar", doc, doc2, {0, 0, 0}).valid);
    }
}

TEST_CASE("command dispatch: a click on map objects goes to the first one a command takes") {
    sim::SimSetup setup;
    model::UnitPrototype firefighter, kh_firefighter, bush, hydrant;
    firefighter.commands = {"MoveTo", "UseStandpipe", "EnterCar"};
    // A custom order at 200, an equipment button and a command below zero.
    kh_firefighter.commands = {"WalkTo", "GetAxe", "AskThing", "UseStandpipe"};
    hydrant.hydrant = true;
    hydrant.surface_terrain = "Barricade";
    model::TerrainTypes terrain;
    terrain.types.push_back({"Barricade", {}});
    setup.terrain_types = &terrain;
    setup.units.emplace("ffm.e4p", firefighter);
    setup.units.emplace("khffm.e4p", kh_firefighter);
    setup.units.emplace("bush.e4p", bush);
    setup.units.emplace("hydrant.e4p", hydrant);
    sim::Simulation sim(model::Map{}, setup);
    const auto spawn = [&](sim::ObjectKind kind, const char* prototype, Vec3 at) {
        const sim::ObjectId id = sim.world().next_id();
        sim.execute(sim::cmd::Spawn{kind, prototype, prototype, at, 0, sim::PlayerId{1}});
        REQUIRE(sim.world().exists(id));
        return id;
    };
    const sim::ObjectId ff = spawn(sim::ObjectKind::Person, "ffm.e4p", {0, 0, 0});
    const sim::ObjectId kh = spawn(sim::ObjectKind::Person, "khffm.e4p", {0, 100, 0});
    const sim::ObjectId leaves = spawn(sim::ObjectKind::Object, "bush.e4p", {500, 0, 0});
    const sim::ObjectId water = spawn(sim::ObjectKind::Object, "hydrant.e4p", {520, 0, 0});
    REQUIRE(sim.is_hydrant(water));

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/dispatch.script", read_script("dispatch.script")));
    const Vec3 at{520, 0, 0};

    // The bush's leaves hang over the hydrant: the ray meets the bush first. The picked
    // command refuses the bush and takes the hydrant behind it (KH's standpipe).
    const sim::ObjectId under_bush[] = {leaves, water};
    SceneryClick hit = scenery_click(host, sim, "UseStandpipe", ff, under_bush, at);
    CHECK(hit.target == water);
    CHECK(hit.command == "UseStandpipe");
    CHECK(hit.check.valid);
    CHECK(hit.check.cursor == "install");
    // Only the bush: nothing takes it, so the click is the ground.
    const sim::ObjectId only_bush[] = {leaves};
    CHECK_FALSE(scenery_click(host, sim, "UseStandpipe", ff, only_bush, at).target);
    // A hidden hydrant is not there.
    sim.execute(sim::cmd::SetHidden{water, true});
    CHECK_FALSE(scenery_click(host, sim, "UseStandpipe", ff, under_bush, at).target);
    sim.execute(sim::cmd::SetHidden{water, false});
    // A solid surface rejects walking. The same movement command accepts the leaves.
    CHECK_FALSE(check_target(host, sim, "MoveTo", ff, water, at).valid);
    CHECK(check_target(host, sim, "MoveTo", ff, leaves, at).valid);
    CHECK(default_command(host, sim, ff, water, at) == "UseStandpipe");
    CHECK(default_command(host, sim, ff, sim::kNoObject, at) == "MoveTo");
    CHECK(default_command(host, sim, ff, leaves, at) == "MoveTo");
    hit = scenery_click(host, sim, "", ff, under_bush, at);
    CHECK(hit.target == water);
    CHECK(hit.command == "UseStandpipe");
    // Only the bush: walking there is walking to the ground.
    CHECK_FALSE(scenery_click(host, sim, "", ff, only_bush, at).target);
    // A movement command assigned after the object action must still be recognized.
    sim.execute(sim::cmd::RemoveCommand{ff, "MoveTo"});
    sim.execute(sim::cmd::AssignCommand{ff, "MoveTo"});
    CHECK(default_command(host, sim, ff, water, at) == "UseStandpipe");
    CHECK(scenery_click(host, sim, "", ff, under_bush, at).target == water);
    // Even a picked MoveTo falls through to context when the hydrant blocks it.
    CHECK(scenery_click(host, sim, "MoveTo", ff, under_bush, at).command == "UseStandpipe");
    CHECK_FALSE(scenery_click(host, sim, "EnterCar", ff, under_bush, at).target);

    // Automatic movement takes bare ground. Even walkable objects use priority.
    sim.execute(sim::cmd::AssignCommand{ff, "WalkTo"});
    CHECK(default_command(host, sim, ff, sim::kNoObject, at) == "MoveTo");
    CHECK(default_command(host, sim, ff, leaves, at) == "WalkTo");
    CHECK(default_command(host, sim, ff, water, at) == "WalkTo");
    // A custom name does not get the automatic movement slot. Ordinary priority
    // puts WalkTo (200) ahead of the valid object command (0).
    CHECK(default_command(host, sim, kh, water, at) == "WalkTo");
    CHECK(default_command(host, sim, kh, leaves, at) == "WalkTo");
    CHECK(default_command(host, sim, kh, sim::kNoObject, at) == "WalkTo");
    sim.execute(sim::cmd::AssignCommand{water, "Stand"}); // in use: nothing but walking takes it
    sim.execute(sim::cmd::SetHidden{leaves, true});
    CHECK(scenery_click(host, sim, "", kh, under_bush, at).command == "WalkTo");
}

TEST_CASE("command dispatch: the bar keeps its buttons in place while a KH-style equipment tab opens") {
    sim::SimSetup setup;
    model::UnitPrototype firefighter;
    firefighter.commands = {"TabOne", "TabTwo", "Walk", "TabItemA", "TabItemB", "CtrlOnly", "SomeFlag"};
    setup.units.emplace("ffm.e4p", firefighter);
    sim::Simulation sim(setup);
    const sim::ObjectId ff = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "ffm.e4p", "ffm", {0, 0, 0}, 0, sim::PlayerId{1}});
    REQUIRE(sim.world().exists(ff));

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/tabs.script", read_script("tabs.script")));
    set_left_ctrl(false);
    const sim::ObjectId units[] = {ff};
    using Names = std::vector<std::string>;

    // No tab open: the tab buttons and the unit's commands, in the prototype's order. CtrlOnly's
    // CheckPossible fails without Ctrl: it keeps its place, greyed (KH's debug buttons have no
    // picture, so nothing shows there).
    const auto closed = settled_command_bar(host, sim, units, {});
    CHECK(names(closed) == Names{"TabOne", "TabTwo", "Walk", "CtrlOnly"});
    CHECK_FALSE(closed[3].possible);
    CHECK(settled_command_bar(host, sim, units, closed) == closed);

    // Pressing tab 1 (a self-executing button) opens it: its CheckTarget is asked twice.
    CHECK(run_command(host, sim, "TabOne", ff, ff, {0, 0, 0}).ran);
    // The bar right after the press shows the tab's own button greyed for one evaluation, its
    // CheckPossible having failed once (the original evaluates the bar every frame, so nobody
    // sees that there) ...
    const auto once = command_bar(host, sim, units);
    CHECK(names(once) == Names{"TabOne", "TabTwo", "Walk", "CtrlOnly", "TabItemA"});
    CHECK_FALSE(once[0].possible);
    const auto after = command_bar(host, sim, units);
    CHECK(names(after) == Names{"TabOne", "TabTwo", "Walk", "CtrlOnly", "TabItemA"});
    CHECK(after[0].possible);
    // ... and the bar a player is sent skips it: no button moves or greys, the tab's item is added.
    CHECK(run_command(host, sim, "TabOne", ff, ff, {0, 0, 0}).ran);
    const auto open = settled_command_bar(host, sim, units, closed);
    CHECK(names(open) == Names{"TabOne", "TabTwo", "Walk", "CtrlOnly", "TabItemA"});
    CHECK(open[0].possible);
    CHECK(settled_command_bar(host, sim, units, open) == open);

    // Switching tabs shows tab 2's item instead; the buttons before it stay where they were.
    CHECK(run_command(host, sim, "TabTwo", ff, ff, {0, 0, 0}).ran);
    CHECK(names(settled_command_bar(host, sim, units, open)) == Names{"TabOne", "TabTwo", "Walk", "CtrlOnly", "TabItemB"});

    // A command that shows only while Ctrl is held (the server asks with the client's keys).
    set_left_ctrl(true);
    CHECK(names(settled_command_bar(host, sim, units, open)) ==
          Names{"TabOne", "TabTwo", "Walk", "CtrlOnly", "TabItemB"}); // ungrouped before groups
    set_left_ctrl(false);
}

TEST_CASE("command dispatch: default priority ties and negative priorities") {
    sim::SimSetup setup;
    model::UnitPrototype unit;
    unit.commands = {"Free1", "Free2", "Group10", "Group20", "Group30"};
    setup.units.emplace("unit.e4p", unit);
    sim::Simulation sim(setup);
    const sim::ObjectId id = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "unit.e4p", "unit", {0, 0, 0}, 0, sim::PlayerId{1}});
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/order.script", read_script("order.script")));
    const auto pick = [&] { return default_command(host, sim, id, sim::kNoObject, {100, 0, 0}); };
    CHECK(pick() == "Free1"); // Free2 has self-click activation and the same priority.
    sim.execute(sim::cmd::RemoveCommand{id, "Free1"});
    CHECK(pick() == "Free2");
    sim.execute(sim::cmd::RemoveCommand{id, "Free2"});
    CHECK(pick() == "Group30"); // -99999
    sim.execute(sim::cmd::RemoveCommand{id, "Group30"});
    CHECK(pick().empty()); // -100000 and -100001
    sim.execute(sim::cmd::RemoveCommand{id, "Group10"});
    CHECK(pick() == "Group20"); // no competition
}

TEST_CASE("command dispatch: the bar is laid out by group number, ties in list order") {
    sim::SimSetup setup;
    model::UnitPrototype unit;
    // Listed out of group order: 30, -, 100, 10, 30101, -, 100, 20.
    unit.commands = {"Group30", "Free1", "Gear2", "Group10", "Tab301", "Free2", "Gear1", "Group20"};
    setup.units.emplace("unit.e4p", unit);
    sim::Simulation sim(setup);
    const sim::ObjectId id = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "unit.e4p", "unit", {0, 0, 0}, 0, sim::PlayerId{1}});
    REQUIRE(sim.world().exists(id));

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/order.script", read_script("order.script")));
    const sim::ObjectId units[] = {id};
    using Names = std::vector<std::string>;
    // Ungrouped (CGROUP_DEFAULT, 0) first, then by group number; within a group, list order.
    const Names sorted{"Free1", "Free2", "Group10", "Group20", "Group30", "Gear2", "Gear1", "Tab301"};
    CHECK(names(command_bar(host, sim, units)) == sorted);
    // A command assigned later takes its group's place, not the end.
    sim.execute(sim::cmd::RemoveCommand{id, "Group10"});
    sim.execute(sim::cmd::AssignCommand{id, "Group10"});
    CHECK(names(command_bar(host, sim, units)) == sorted);
    // Several units: the same order.
    const sim::ObjectId other = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "unit.e4p", "other", {100, 0, 0}, 0, sim::PlayerId{1}});
    const sim::ObjectId both[] = {other, id};
    CHECK(names(command_bar(host, sim, both)) == sorted);
}

TEST_CASE("navigator script functions reach the interface state") {
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    reset_navigator();
    // As the base game's tutorial uses them.
    auto id = host.load_source("mod:Scripts/Game/Mission/navigator.script", R"(
        void Setup() {
            ScriptInterface::BlinkActionButton("Move");
            ScriptInterface::BlinkEquipmentButton(2);
            ScriptInterface::OpenObjectives();
            ScriptInterface::SetRadarTexture("mod:Maps/change");
            ScriptInterface::ShowNotice("Continue?");
            ScriptInterface::HideInterface();
            int first = ScriptInterface::ShowTutorialInstruction("First");
            ScriptInterface::ShowTutorialInstruction("Second");
            ScriptInterface::CloseTutorialInstruction(first);
            ScriptInterface::HideNavigator();
            ScriptInterface::OpenNavigator();
            ScriptInterface::DisableNavigator(true);
            ScriptInterface::EnableNavigatorAmbulanceButton(false);
            ScriptInterface::BlinkNavigatorFireDepartmentButton(true);
            ScriptInterface::BlinkFireDepartmentVehicle("RW", true);
            ScriptInterface::BlinkFireDepartmentVehicle("LF", true);
            ScriptInterface::BlinkFireDepartmentVehicle("rw", false);
        }
        void ChangeRadar() {
            ScriptInterface::SetRadarTexture("MOD:/v.1/old/../map.PnG");
            ScriptInterface::UnlockActionButton(-1);
            ScriptInterface::UnlockActionButton(31);
            ScriptInterface::UnlockActionButton(32);
            ScriptInterface::UnlockActionButton(65);
        }
        void ClearRadar() { ScriptInterface::SetRadarTexture(""); }
        bool Selected() { return ScriptInterface::IsFireDepartmentVehicleSelected("RW"); }
        bool Open() { return ScriptInterface::IsNavigatorWindowOpen() && ScriptInterface::IsFireDepartmentWindowOpen(); }
    )");
    REQUIRE(id);
    REQUIRE(host.call_function(*id, "Setup"));
    NavigatorState s = navigator_state();
    CHECK(s.hidden);
    CHECK(s.action_name == "Move");
    CHECK(s.equipment_index == 2);
    CHECK(s.show_objectives);
    CHECK(s.radar_texture == "mod:Maps/change.dds");
    REQUIRE(host.call_function(*id, "ChangeRadar"));
    CHECK(navigator_state().radar_texture == "mod:v.1/map.PnG");
    CHECK(navigator_state().unlocked_buttons == 0x80000000u);
    CHECK(sim::action_button_bit(32) == 0);
    CHECK(sim::action_button_bit(64) == 0);
    REQUIRE(host.call_function(*id, "ClearRadar"));
    CHECK(navigator_state().radar_texture.empty());
    CHECK(s.notice == "Continue?");
    CHECK(s.interface_hidden);
    CHECK(s.instruction == "Second");
    CHECK(s.open_requests == 1);
    CHECK(s.disabled);
    CHECK_FALSE(s.ambulance_enabled);
    CHECK(s.fire_enabled);
    CHECK(s.fire_blink);
    CHECK(s.blinking_vehicles == std::vector<std::string>{"LF"}); // ids compare without case

    // What the interface reports back.
    auto truthy = [](const Result<Value>& v) {
        REQUIRE(v);
        if (const auto* b = std::get_if<bool>(&*v)) return *b;
        if (const auto* i = std::get_if<std::int64_t>(&*v)) return *i != 0;
        return false;
    };
    CHECK_FALSE(truthy(host.call_function(*id, "Selected")));
    CHECK_FALSE(truthy(host.call_function(*id, "Open")));
    change_navigator([](NavigatorState& n) {
        n.selected_vehicle = "rw";
        n.window_open = n.fire_window_open = true;
    });
    CHECK(truthy(host.call_function(*id, "Selected")));
    CHECK_FALSE(truthy(host.call_function(*id, "Open"))); // still hidden
    change_navigator([](NavigatorState& n) { n.hidden = false; });
    CHECK(truthy(host.call_function(*id, "Open")));
    reset_navigator();
    CHECK_FALSE(navigator_state().hidden);
}

TEST_CASE("command dispatch: the target highlight's targets are exactly what CheckTarget accepts") {
    // A medic whose Treat takes persons marked Hurt (scripts/targets.script). Around it: hurt and
    // unhurt persons, a hurt vehicle (not a valid target type), a hidden hurt person, and one too far.
    sim::SimSetup setup;
    model::UnitPrototype medic;
    medic.commands = {"Treat", "Walk"};
    setup.units.emplace("medic.e4p", medic);
    sim::Simulation sim(setup);
    const auto spawn = [&](sim::ObjectKind kind, const char* prototype, const char* name, float x) {
        const sim::ObjectId id = sim.world().next_id();
        sim.execute(sim::cmd::Spawn{kind, prototype, name, {x, 0, 0}, 0, sim::PlayerId{1}});
        REQUIRE(sim.world().exists(id));
        return id;
    };
    using K = sim::ObjectKind;
    const sim::ObjectId doc = spawn(K::Person, "medic.e4p", "doc", 0);
    const sim::ObjectId hurt_near = spawn(K::Person, "", "hurt_near", 300);
    const sim::ObjectId fine = spawn(K::Person, "", "fine", 400);
    const sim::ObjectId car = spawn(K::Vehicle, "", "car", 200);
    const sim::ObjectId hurt_mid = spawn(K::Person, "", "hurt_mid", 2000);
    const sim::ObjectId hidden = spawn(K::Person, "", "hidden", 600);
    const sim::ObjectId hurt_far = spawn(K::Person, "", "hurt_far", 9000);
    const sim::ObjectId doc2 = spawn(K::Person, "medic.e4p", "doc2", 700);
    for (const sim::ObjectId id : {hurt_near, car, hurt_mid, hidden, hurt_far, doc, doc2}) {
        sim.execute(sim::cmd::AssignCommand{id, "Hurt"});
    }
    sim.execute(sim::cmd::SetHidden{hidden, true});

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/targets.script", read_script("targets.script")));
    const Vec3 centre{0, 0, 0};
    const sim::ObjectId units[] = {doc};

    SUBCASE("exactly the accepted ones, nearest first; the caller and hidden objects left out") {
        // doc2 is hurt too and not selected: a target like any other person.
        const auto targets = valid_targets(host, sim, "Treat", units, centre, 5000, 256);
        CHECK(targets == std::vector<sim::ObjectId>{hurt_near, doc2, hurt_mid});
        // The same, one by one: what check_target says of each.
        for (const sim::ObjectId id : {hurt_near, doc2, hurt_mid}) {
            CHECK(check_target(host, sim, "Treat", doc, id, {}).valid);
        }
        for (const sim::ObjectId id : {fine, car}) {
            CHECK_FALSE(check_target(host, sim, "Treat", doc, id, {}).valid);
        }
        // Both medics selected: neither is a target, and the others are found once.
        const sim::ObjectId both[] = {doc, doc2};
        CHECK(valid_targets(host, sim, "Treat", both, centre, 5000, 256) ==
              std::vector<sim::ObjectId>{hurt_near, hurt_mid});
    }

    SUBCASE("the radius and the cap on candidates") {
        CHECK(valid_targets(host, sim, "Treat", units, centre, 1000, 256) ==
              std::vector<sim::ObjectId>{hurt_near, doc2});
        CHECK(valid_targets(host, sim, "Treat", units, centre, 10000, 256) ==
              std::vector<sim::ObjectId>{hurt_near, doc2, hurt_mid, hurt_far});
        // Only the nearest candidates are looked at (the caller does not count): car, hurt_near and
        // fine are the three nearest, so of the accepted ones only hurt_near remains.
        CHECK(valid_targets(host, sim, "Treat", units, centre, 10000, 3) == std::vector<sim::ObjectId>{hurt_near});
        CHECK(valid_targets(host, sim, "Treat", units, centre, 10000, 0).empty());
        CHECK(valid_targets(host, sim, "Treat", units, centre, 0, 256).empty());
    }

    SUBCASE("nothing for a command that turns highlighting off, or that the units lack") {
        CHECK(check_target(host, sim, "Walk", doc, fine, {}).valid);
        CHECK(valid_targets(host, sim, "Walk", units, centre, 5000, 256).empty());
        CHECK(valid_targets(host, sim, "Heal", units, centre, 5000, 256).empty());
        const sim::ObjectId nobody[] = {fine};
        CHECK(valid_targets(host, sim, "Treat", nobody, centre, 5000, 256).empty());
    }
}

TEST_CASE("command dispatch: a pressed button runs on its own unit when its CheckTarget takes it") {
    // docs/legacy/scripts.md "Pressing a button". scripts/press.script: a turnout button like BFERF's
    // VCmdAlarm, a vehicle's walking, KH's fetch-the-hose and BFERF's aggregat.
    sim::SimSetup setup;
    model::UnitPrototype desk_type, firefighter;
    desk_type.commands = {"Drive", "Alarm", "NeverSelf"};
    firefighter.commands = {"FetchHose", "Fetch"};
    setup.units.emplace("desk.e4p", desk_type);
    setup.units.emplace("ffm.e4p", firefighter);
    sim::Simulation sim(setup);
    const auto spawn = [&](sim::ObjectKind kind, const char* prototype, const char* name, float x) {
        const sim::ObjectId id = sim.world().next_id();
        sim.execute(sim::cmd::Spawn{kind, prototype, name, {x, 0, 0}, 0, sim::PlayerId{1}});
        REQUIRE(sim.world().exists(id));
        return id;
    };
    const sim::ObjectId desk = spawn(sim::ObjectKind::Vehicle, "desk.e4p", "desk", 300);
    const sim::ObjectId ff = spawn(sim::ObjectKind::Person, "ffm.e4p", "ff", 500);
    const sim::ObjectId engine = spawn(sim::ObjectKind::Vehicle, "", "engine", 800);

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/press.script", read_script("press.script")));
    set_left_shift(false);
    const auto has = [&](sim::ObjectId id, const char* name) {
        return sim.world().find_command(sim.world().slot(id), name) != nullptr;
    };
    const Vec3 ground{1000, 0, 0};

    SUBCASE("a command that takes its own unit runs at once, at the unit's place") {
        CommandRun r = press_command(host, sim, "Alarm", desk);
        CHECK(r.ran);
        CHECK_FALSE(r.waits);
        CHECK(has(desk, "AlarmedOnPress"));
        CHECK(has(desk, "AlarmedAtItself")); // Game::GetCommandPos is the unit's own place
        // Now it refuses everything: a second press leaves it picked, waiting.
        r = press_command(host, sim, "Alarm", desk);
        CHECK_FALSE(r.ran);
        CHECK(r.waits);
    }

    SUBCASE("commands that do not take their own unit wait for a target") {
        // Drive's target types leave vehicles out: its CheckTarget is not even asked.
        CommandRun r = press_command(host, sim, "Drive", desk);
        CHECK_FALSE(r.ran);
        CHECK(r.waits);
        CHECK_FALSE(has(desk, "Drove"));
        CHECK_FALSE(check_target(host, sim, "Drive", desk, desk, {300, 0, 0}).valid);
        CHECK(run_command(host, sim, "Drive", desk, sim::kNoObject, ground).ran);
        CHECK(has(desk, "Drove"));
        // Fetch's CheckTarget takes anything, but a person is none of its target types.
        r = press_command(host, sim, "Fetch", ff);
        CHECK_FALSE(r.ran);
        CHECK(r.waits);
        CHECK_FALSE(has(ff, "Fetched"));
        CHECK(run_command(host, sim, "Fetch", ff, engine, {800, 0, 0}).ran);
        CHECK(has(ff, "Fetched"));
        // A self-executing command that refuses: nothing runs, and it is not picked.
        r = press_command(host, sim, "NeverSelf", desk);
        CHECK_FALSE(r.ran);
        CHECK_FALSE(r.waits);
        CHECK_FALSE(has(desk, "RanNeverSelf"));
        // A command the unit does not have.
        r = press_command(host, sim, "Alarm", ff);
        CHECK_FALSE(r.ran);
        CHECK_FALSE(r.waits);
    }

    SUBCASE("KH-style: the firefighter finds the vehicle itself; with Shift the player picks one") {
        CommandRun r = press_command(host, sim, "FetchHose", ff);
        CHECK(r.ran);
        CHECK(has(ff, "HoseFoundItself"));
        set_left_shift(true);
        r = press_command(host, sim, "FetchHose", ff);
        CHECK_FALSE(r.ran);
        CHECK(r.waits);
        CHECK(run_command(host, sim, "FetchHose", ff, engine, {800, 0, 0}).ran);
        CHECK(has(ff, "HoseFromVehicle"));
        set_left_shift(false);
    }

    SUBCASE("bare ground is of type ACTOR_FLOOR: the turnout is the vehicle's right click there") {
        const TargetCheck t = check_target(host, sim, "Alarm", desk, sim::kNoObject, ground);
        CHECK(t.valid);
        CHECK(t.priority == 1000);
        CHECK(t.cursor == "alarm");
        CHECK(t.label == "AlarmLabel"); // SetCommandName: the status line's text
        CHECK(check_target(host, sim, "Drive", desk, sim::kNoObject, ground).label == "Drive");
        CHECK(default_command(host, sim, desk, sim::kNoObject, ground) == "Alarm");
        sim.execute(sim::cmd::AssignCommand{desk, "Alarmed"});
        CHECK(default_command(host, sim, desk, sim::kNoObject, ground) == "Drive");
    }
}

TEST_CASE("command dispatch: SetRestrictions filters targets before CheckTarget") {
    sim::SimSetup setup;
    model::UnitPrototype man, crate, cart;
    man.commands = {"Drag", "Arrest", "Plain", "Use"};
    cart.object_flags = 32; // OF_PULLABLE
    setup.units.emplace("man.e4p", man);
    setup.units.emplace("crate.e4p", crate);
    setup.units.emplace("cart.e4p", cart);
    sim::Simulation sim(setup);
    const auto spawn = [&](sim::ObjectKind kind, const char* prototype, const char* name) {
        const sim::ObjectId id = sim.world().next_id();
        sim.execute(sim::cmd::Spawn{kind, prototype, name, {0, 0, 0}, 0, sim::PlayerId{1}});
        return id;
    };
    const sim::ObjectId doc = spawn(sim::ObjectKind::Person, "man.e4p", "doc");
    const sim::ObjectId other = spawn(sim::ObjectKind::Person, "man.e4p", "other");
    const sim::ObjectId box = spawn(sim::ObjectKind::Object, "crate.e4p", "crate");
    const sim::ObjectId wagon = spawn(sim::ObjectKind::Object, "cart.e4p", "cart");

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    std::string text;
    for (const auto& [name, restriction] :
         {std::pair{"Drag", "RESTRICT_PULLABLE"}, {"Arrest", "RESTRICT_NOTARRESTED | RESTRICT_NOTINJURED"},
          {"Plain", "RESTRICT_NOTBURNING"}, {"Use", "RESTRICT_USABLE"}}) {
        text += std::string("object ") + name + " : CommandScript {\n  " + name + "() { SetRestrictions(" +
                restriction + "); }\n  bool CheckTarget(GameObject *c, Actor *t, int i) { return true; }\n" +
                "  void PushActions(GameObject *c, Actor *t, int i) {}\n};\n";
    }
    REQUIRE(host.load_source("mod:Scripts/Game/Command/restrict.script", text));
    const auto takes = [&](const char* command, sim::ObjectId target) {
        return check_target(host, sim, command, doc, target, {}).valid;
    };
    CHECK(takes("Drag", wagon));
    CHECK_FALSE(takes("Drag", box));
    CHECK(takes("Drag", sim::kNoObject)); // the bare ground is left to CheckTarget
    CHECK(takes("Plain", box));
    sim.execute(sim::cmd::SetObjectFlags{box, 4}); // OF_USABLE
    CHECK(takes("Use", box));
    CHECK_FALSE(takes("Use", wagon));
    CHECK(takes("Arrest", other));
    sim.execute(sim::cmd::InjurePerson{other});
    CHECK_FALSE(takes("Arrest", other));
}

TEST_CASE("script vehicle creation: a station toggle parks a fresh response vehicle with its lights off") {
    sim::SimSetup setup;
    setup.units["engine"].type = 8;
    setup.units["taxi"].type = 25;
    sim::Simulation sim(setup);
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    auto id = host.load_source("station.script", R"(
        int Park() {
            Vehicle car = Game::CreateVehicle("taxi", "cab");
            Vehicle unit = Game::CreateVehicle("engine", "unit");
            if (car.IsBlueLightEnabled()) return 1;
            if (!unit.IsBlueLightEnabled()) return 2;
            unit.EnableBlueLights(false);
            return 0;
        }
    )");
    REQUIRE(id);
    auto result = host.call_function(*id, "Park");
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 0);
    const auto unit = sim.world().find_by_name("unit");
    REQUIRE(sim.world().mover(unit));
    CHECK(sim.world().mover(unit)->response == sim::Response::None);
    CHECK(sim.world().lights(unit).groups() == 0);
}

TEST_CASE("script presentation follows simulation binding and the calling player") {
    reset_navigator();
    change_navigator([](auto& state) { state.hidden = true; });
    CHECK_FALSE(navigator_state().hidden);
    sim::Simulation first(sim::SimSetup{}), second(sim::SimSetup{});
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&first);
    auto id = host.load_source("presentation.script", R"(
        void SetUpPlayer() {
            ScriptInterface::HideNavigator();
            ScriptInterface::ShowTutorialMessage("Hello", "", 4.0f);
            Weather::SetHail(true);
        }
        int ReadPlayer() {
            float x = 0, y = 0;
            ScriptInterface::GetMousePos(x, y);
            int flags = 0;
            if (Weather::GetHail()) flags += 1;
            if (ScriptInterface::IsTutorialMessageOpen()) flags += 2;
            if (ScriptInterface::IsVehicleOrdered("RW")) flags += 4;
            if (ScriptInterface::IsVehicleOrderedWithTarget("RW")) flags += 8;
            if (x == 11 && y == 22) flags += 16;
            if (Input::LeftButtonPressed()) flags += 32;
            if (Input::RightButtonPressed()) flags += 64;
            if (Input::MiddleButtonPressed()) flags += 128;
            return flags;
        }
    )");
    REQUIRE(id);
    auto check = [&](int expected, bool hidden) {
        auto result = host.call_function(*id, "ReadPlayer");
        REQUIRE(result);
        CHECK(std::get<std::int64_t>(*result) == expected);
        CHECK(navigator_state().hidden == hidden);
    };
    REQUIRE(host.call_function(*id, "SetUpPlayer"));
    auto& local = first.script_presentation().player(sim::kHostPlayer);
    CHECK(local.view(0).instruction == "Hello");
    CHECK(local.view(5).instruction.empty());
    CHECK(first.script_presentation().player(sim::PlayerId{2}).view(0).instruction.empty());
    report_vehicle_order("RW", true);
    report_mouse(11, 22);
    check(31, true);
    local.mouse_buttons = {true, false, true};
    check(31 + 32 + 128, true);
    first.set_script_player(sim::PlayerId{2});
    check(1, false); // weather belongs to the world
    first.script_presentation().player(sim::PlayerId{2}).mouse_buttons.right = true;
    check(1 + 64, false);
    first.set_script_player(sim::kNoPlayer);
    check(31 + 32 + 128, true);
    local.mouse_buttons = {};
    host.set_simulation(&second);
    check(0, false);
    host.set_simulation(&first);
    check(31, true);
    host.set_simulation(nullptr);
}

TEST_CASE("navigator: campaign scene opens briefing before setting the new orders") {
    vfs::Vfs files;
    auto created = LegacyScriptHost::create(files);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    reset_navigator();
    const auto id = host.load_source("scene.script", R"(
        void Scene() {
            ScriptInterface::HideInterface();
            ScriptInterface::ShowBriefing();
            ScriptInterface::SetMission("Second scene");
        }
        void Close() {
            ScriptInterface::HideBriefing();
            ScriptInterface::SetMission("Closed");
        }
        void Replace() {
            ScriptInterface::ShowBriefing();
            ScriptInterface::ShowNotice("Continue?");
            ScriptInterface::SetMission("Third scene");
        }
    )");
    REQUIRE(id);
    REQUIRE(host.call_function(*id, "Scene"));
    CHECK(navigator_state().notice == "Second scene");
    CHECK_FALSE(navigator_state().interface_hidden);
    REQUIRE(host.call_function(*id, "Close"));
    CHECK(navigator_state().notice.empty());
    REQUIRE(host.call_function(*id, "Replace"));
    CHECK(navigator_state().notice == "Continue?");
    CHECK(navigator_state().mission_text == "Third scene");
}

TEST_CASE("command dispatch: RESTRICT_SELFEXECUTE, hidden targets, and UpdatePlacement on non-persons") {
    sim::SimSetup setup;
    model::UnitPrototype ff_proto;
    ff_proto.commands = {"SelfOnly", "TargetAny"};
    setup.units.emplace("ff.e4p", ff_proto);
    model::UnitPrototype car_proto;
    setup.units.emplace("car.e4p", car_proto);
    sim::Simulation sim(setup);
    const sim::ObjectId ff = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "ff.e4p", "ff", {0, 0, 0}, 0, sim::PlayerId{1}});
    const sim::ObjectId car = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "car.e4p", "car", {100, 0, 50}, 0, sim::PlayerId{1}});

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("mod:Scripts/Game/Command/checks.script", R"(
        object SelfOnly : CommandScript {
            SelfOnly() {
                SetRestrictions(RESTRICT_SELFEXECUTE);
            }
            bool CheckTarget(GameObject *Caller, Actor *Target, int childID) {
                return true;
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object TargetAny : CommandScript {
            TargetAny() {
                SetValidTargets(ACTOR_VEHICLE);
            }
            bool CheckTarget(GameObject *Caller, Actor *Target, int childID) {
                return true;
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        void PlaceCar() {
            GameObjectList l = Game::GetGameObjects("car");
            GameObject *c = l.GetObject(0);
            c->SetPlacement(PLACEMENT_CUSTOM_PLACEMENT);
            c->UpdatePlacement();
        }
    )");
    REQUIRE(sid);

    CHECK(check_target(host, sim, "SelfOnly", ff, ff, {0, 0, 0}).valid);
    CHECK_FALSE(check_target(host, sim, "SelfOnly", ff, car, {100, 0, 50}).valid);
    CHECK(check_target(host, sim, "TargetAny", ff, car, {100, 0, 50}).valid);
    sim.execute(sim::cmd::SetHidden{car, true});
    CHECK_FALSE(check_target(host, sim, "TargetAny", ff, car, {100, 0, 50}).valid);
    sim.execute(sim::cmd::SetHidden{car, false});

    REQUIRE(host.call_function(*sid, "PlaceCar"));
    CHECK(sim.world().position(sim.world().slot(car)).z == doctest::Approx(0.0f));
}

TEST_CASE("script: virtual object bounding radius and prototype floor placement on SetPosition") {
    model::Map map;
    map.terrain.width = 4;
    map.terrain.height = 4;
    map.terrain.spacing = 500.0f;
    map.terrain.origin = {-1000.0f, -1000.0f};
    map.terrain.heights.assign(16, -900.0f);

    model::MapEntity vo;
    vo.kind = model::MapEntityKind::VirtualObject;
    vo.name = "FELD5";
    vo.area.emplace().points = {
        {-200.0f, -300.0f, -1025.0f},
        {200.0f, -300.0f, -1025.0f},
        {200.0f, 300.0f, -1025.0f},
        {-200.0f, 300.0f, -1025.0f},
    };
    map.entities.push_back(vo);

    sim::SimSetup setup;
    model::UnitPrototype grass_proto;
    grass_proto.placement = 3; // PLACEMENT_ALIGNED_CORNERS
    setup.units.emplace("mod:prototypes/grass.e4p", grass_proto);
    sim::Simulation sim(map, setup);

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("mod:Scripts/Game/Command/field_fire.script", R"(
        float FieldRadiusXY() {
            ActorList al("FELD5");
            if (al.GetNumActors() == 0) return -1.0f;
            return al.GetActor(0)->GetBoundingRadiusXY();
        }
        void SpawnGrass() {
            ActorList al("FELD5");
            Actor feld = *al.GetActor(0);
            Vector pos = feld.GetPosition() + Vector(10.0f, 20.0f, 1.0f);
            GameObject g = Game::CreateObject("mod:Prototypes/grass.e4p", "grass_floor");
            g.SetPosition(pos);
            GameObject raw = Game::CreateObject("mod:Prototypes/grass.e4p", "grass_raw");
            raw.SetPlacementNone();
            raw.SetPosition(pos);
        }
    )");
    REQUIRE(sid);

    const auto rad = host.call_function(*sid, "FieldRadiusXY");
    REQUIRE(rad);
    const double* r = std::get_if<double>(&*rad);
    REQUIRE(r);
    CHECK(*r == doctest::Approx(std::hypot(200.0, 300.0)));

    REQUIRE(host.call_function(*sid, "SpawnGrass"));
    sim::ObjectId floor_id, raw_id;
    for (std::uint32_t s = 0; s < sim.world().size(); ++s) {
        if (sim.world().name(s) == "grass_floor") floor_id = sim.world().id(s);
        if (sim.world().name(s) == "grass_raw") raw_id = sim.world().id(s);
    }
    REQUIRE(floor_id);
    REQUIRE(raw_id);
    CHECK(sim.world().position(sim.world().slot(floor_id)).z == doctest::Approx(-900.0f));
    CHECK(sim.world().position(sim.world().slot(raw_id)).z == doctest::Approx(-1024.0f));
}

TEST_CASE("script: IsCurrentAnimation sees procedural extinguish clip and roadblock queries work") {
    sim::SimSetup setup;
    model::UnitPrototype ff_proto;
    setup.units.emplace("ff.e4p", ff_proto);
    setup.fire.prototypes["ff.e4p"].children.emplace_back();
    sim::Simulation sim(setup);
    const sim::ObjectId ff = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "ff.e4p", "ff", {0, 0, 0}, 0, sim::PlayerId{1}});
    const sim::ObjectId fire = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "ff.e4p", "fire", {50, 0, 0}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::SetFireValue{fire, {}, sim::FireValue::Temperature, 1000.0f});
    sim.tick();
    sim.execute(sim::cmd::SetEquipment{ff, model::kEquipFireExtinguisher});

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("anim_rb.script", R"(
        void StartExtinguish() {
            GameObjectList l = Game::GetGameObjects("ff");
            GameObjectList f = Game::GetGameObjects("fire");
            l.GetObject(0)->PushActionExtinguish(ACTION_NEWLIST, f.GetObject(0), 20.0f);
        }
        bool CheckExtinguishAnim() {
            GameObjectList l = Game::GetGameObjects("ff");
            return l.GetObject(0)->IsCurrentAnimation("useextinguis");
        }
        bool HasRoadblock() {
            return Game::ExistsInstalledRoadblock();
        }
    )");
    REQUIRE(sid);
    REQUIRE(host.call_function(*sid, "StartExtinguish"));
    sim.tick();
    const auto anim_res = host.call_function(*sid, "CheckExtinguishAnim");
    REQUIRE(anim_res);
    CHECK(std::get<bool>(*anim_res));
    const auto rb_res = host.call_function(*sid, "HasRoadblock");
    REQUIRE(rb_res);
    CHECK_FALSE(std::get<bool>(*rb_res));
}

TEST_CASE("command dispatch: SetPossibleEquipment(EQUIP_NONE), SetPossibleExists, and Exists queries") {
    sim::SimSetup setup;
    model::UnitPrototype ff_proto;
    ff_proto.commands = {"EmptyHands", "PutOut", "CoolObj", "FixCar", "AskCiv", "BreakIn", "BoardDlk",
                         "NoTargets"};
    setup.units.emplace("ff.e4p", ff_proto);

    model::UnitPrototype prop_proto;
    setup.units.emplace("prop.e4p", prop_proto);
    setup.fire.prototypes["prop.e4p"].children.emplace_back();

    model::UnitPrototype dlk_proto;
    dlk_proto.type = 6; // VT_FIREFIGHTERS_DLK
    setup.units.emplace("dlk.e4p", dlk_proto);
    setup.fire.prototypes["dlk.e4p"].children.emplace_back();

    model::UnitPrototype house_proto;
    {
        model::UnitDoor d;
        d.position = {0, -40, 0};
        d.use = model::DoorUse::Person;
        d.entrance = true;
        d.id = 1;
        house_proto.doors.push_back(d);
    }
    setup.units.emplace("house.e4p", house_proto);

    model::UnitPrototype high_house_proto;
    {
        model::UnitDoor d;
        d.position = {0, -40, 300};
        d.use = model::DoorUse::Person;
        d.entrance = true;
        d.id = 1;
        high_house_proto.doors.push_back(d);
    }
    setup.units.emplace("high_house.e4p", high_house_proto);

    model::Map map;
    map.groups = {{"local", {"hello"}}};
    sim::Simulation sim(map, setup);
    const sim::ObjectId ff = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "ff.e4p", "ff", {0, 0, 0}, 0, sim::PlayerId{1}});
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "prop.e4p", "prop", {100, 0, 0}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "ff.e4p", "civ", {200, 0, 0}, 0, sim::kNoPlayer});

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);

    const auto sid = host.load_source("mod:Scripts/Game/Command/exists_checks.script", R"(
        object EmptyHands : CommandScript {
            EmptyHands() {
                SetPossibleEquipment(EQUIP_NONE);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object PutOut : CommandScript {
            PutOut() {
                SetPossibleExists(CPE_EXTINGUISHABLE_OBJECTS);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object CoolObj : CommandScript {
            CoolObj() {
                SetPossibleExists(CPE_COOLABLE_OBJECTS);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object FixCar : CommandScript {
            FixCar() {
                SetPossibleExists(CPE_REPAIRABLE_CAR);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object AskCiv : CommandScript {
            AskCiv() {
                SetPossibleExists(CPE_ASKABLE_PERSON);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object BreakIn : CommandScript {
            BreakIn() {
                SetPossibleExists(CPE_LOCKED_HOUSE);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object NoTargets : CommandScript {
            NoTargets() { SetPossibleExists(0); }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        object BoardDlk : CommandScript {
            BoardDlk() {
                SetPossibleExists(CPE_FREE_DLK);
            }
            void PushActions(GameObject *Caller, Actor *Target, int childID) {}
        };
        int CheckBefore() {
            if (Game::ExistsExtinguishableObject()) return -1;
            if (Game::ExistsCoolableobject()) return -2;
            if (Game::ExistsRepairableCar()) return -3;
            if (Game::ExistsAskablePerson()) return -4;
            if (Game::ExistsLockedHouse()) return -5;
            if (Game::ExistsFreeDLK()) return -6;
            if (Game::ExistsFreeDLKInstallPosition()) return -7;
            return 1;
        }
        int CheckAfter() {
            if (!Game::ExistsExtinguishableObject()) return -1;
            if (!Game::ExistsCoolableobject()) return -2;
            if (!Game::ExistsRepairableCar()) return -3;
            if (!Game::ExistsAskablePerson()) return -4;
            if (!Game::ExistsLockedHouse()) return -5;
            if (!Game::ExistsFreeDLK()) return -6;
            if (!Game::ExistsFreeDLKInstallPosition()) return -7;
            return 1;
        }
        int OverrideTargets() {
            Mission::SetCounter("Free DLKs", 0);
            Mission::SetCounter("Locked Houses", 0);
            Mission::SetCounter("Extinguishable Objects", 0);
            Mission::SetCounter("Free hose connections", 1);
            Mission::SetCounter("Car with enclosed person", 1);
            Mission::SetCounter("Free FMB", 1);
            if (!Game::ExistsFreeHoseConnection()) return -1;
            if (!Game::ExistsCarWithEnclosedPerson()) return -2;
            if (!Game::ExistsFreeFMB()) return -3;
            return 1;
        }
        void SetupFlags() {
            GameObjectList p = Game::GetGameObjects("prop");
            p.GetObject(0)->SetFlags(OF_COOLABLE);
            GameObjectList c = Game::GetGameObjects("civ");
            Person(c.GetObject(0)).SetMessageGroup("local");
        }
    )");
    REQUIRE(sid);

    auto is_possible = [&](std::string_view name) -> bool {
        for (const auto& b : command_bar(host, sim, std::span<const sim::ObjectId>{&ff, 1})) {
            if (b.name == name) return b.possible;
        }
        return false;
    };
    auto in_bar = [&](std::string_view name) -> bool {
        for (const auto& b : command_bar(host, sim, std::span<const sim::ObjectId>{&ff, 1})) {
            if (b.name == name) return true;
        }
        return false;
    };

    CHECK(std::get<std::int64_t>(*host.call_function(*sid, "CheckBefore")) == 1);
    CHECK(in_bar("NoTargets"));
    CHECK_FALSE(is_possible("NoTargets"));
    CHECK(in_bar("EmptyHands"));
    sim.execute(sim::cmd::SetEquipment{ff, model::kEquipFireAxe});
    CHECK_FALSE(in_bar("EmptyHands"));

    CHECK_FALSE(is_possible("PutOut"));
    CHECK_FALSE(is_possible("CoolObj"));
    CHECK_FALSE(is_possible("FixCar"));
    CHECK_FALSE(is_possible("AskCiv"));
    CHECK_FALSE(is_possible("BreakIn"));
    CHECK_FALSE(is_possible("BoardDlk"));

    REQUIRE(host.call_function(*sid, "SetupFlags"));
    // CoolObj is now possible because prop has OF_COOLABLE and is not burning.
    CHECK(is_possible("CoolObj"));

    // Ignite another prop so Extinguishable becomes true while CoolObj stays true.
    const sim::ObjectId fire_prop = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "prop.e4p", "fire_prop", {150, 0, 0}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::SetFireValue{fire_prop, {}, sim::FireValue::Temperature, 1000.0f});
    sim.tick();

    const sim::ObjectId dlk = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "dlk.e4p", "dlk", {300, 0, 0}, 0, sim::PlayerId{1}});
    sim.execute(sim::cmd::SetFireValue{dlk, {}, sim::FireValue::Energy, 50.0f});
    const sim::ObjectId house = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::OpenHouse, "house.e4p", "house", {400, 0, 0}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::SetHouseState{house, 1, false, true});
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::OpenHouse, "high_house.e4p", "high_house", {500, 0, 0}, 0,
                                sim::kNoPlayer});

    CHECK(std::get<std::int64_t>(*host.call_function(*sid, "CheckAfter")) == 1);
    CHECK(is_possible("PutOut"));
    CHECK(is_possible("CoolObj"));
    CHECK(is_possible("FixCar"));
    CHECK(sim.mission_counter("Repairable cars") == 1);
    sim.execute(sim::cmd::SetMissionCounter{"Repairable cars", 0});
    CHECK_FALSE(is_possible("FixCar"));
    CHECK(std::get<std::int64_t>(*host.call_function(*sid, "CheckAfter")) == -3);
    CHECK(is_possible("AskCiv"));
    CHECK(is_possible("BreakIn"));
    CHECK(is_possible("BoardDlk"));
    CHECK(std::get<std::int64_t>(*host.call_function(*sid, "OverrideTargets")) == 1);
    CHECK_FALSE(is_possible("BoardDlk"));
    CHECK_FALSE(is_possible("BreakIn"));
    CHECK_FALSE(is_possible("PutOut"));
    sim.tick();
    CHECK(is_possible("BoardDlk"));
    CHECK(is_possible("BreakIn"));
    CHECK(is_possible("PutOut"));
}

TEST_CASE("script: same-name vehicle and crew keep their lookup order after unrelated removal") {
    sim::Simulation sim(sim::SimSetup{});
    const auto temporary = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "", "", {}, 0, sim::kNoPlayer});
    const auto vehicle = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "", "unit", {}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "unit", {}, 0, sim::kNoPlayer});

    vfs::Vfs fs;
    auto created = LegacyScriptHost::create(fs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("lookup.script", R"(
        int FirstUnit() {
            GameObjectList units = Game::GetGameObjects("unit");
            return units.GetObject(0)->GetID();
        }
    )");
    REQUIRE(sid);
    const auto check_first = [&] {
        const auto result = host.call_function(*sid, "FirstUnit");
        REQUIRE(result);
        CHECK(std::get<std::int64_t>(*result) == vehicle.value);
    };
    check_first();
    sim.execute(sim::cmd::Remove{temporary}); // Moves the crew member into the first slot.
    check_first();
}

TEST_CASE("script: PushActionMove for extinguish stays put in reach and never enters an open house for outside fire") {
    sim::SimSetup setup;
    model::UnitPrototype house_proto;
    house_proto.doors = {{{0, -100, 0}, model::DoorUse::None, true, {}, {}, 7700, 0, {0, -1, 0}}};
    setup.units["house.e4p"] = house_proto;

    model::FirePrototype house_fire;
    model::FireChildSpec fc;
    fc.name = "roof";
    fc.material = "wood";
    fc.inside = false;
    house_fire.children.push_back(fc);
    setup.fire.prototypes["house.e4p"] = house_fire;

    sim::Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::OpenHouse, "house.e4p", "house", {0, 0, 0}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::SetFireValue{house, {}, sim::FireValue::Temperature, 1000.0f});

    const auto ff_near = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "ff_near", {350, 0, 0}, 0, sim::PlayerId{1}});
    sim.execute(sim::cmd::SetEquipment{ff_near, model::kEquipFireExtinguisher});

    const auto ff_far = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "", "ff_far", {800, 0, 0}, 0, sim::PlayerId{1}});
    sim.execute(sim::cmd::SetEquipment{ff_far, model::kEquipFireExtinguisher});

    vfs::Vfs fs;
    auto created = LegacyScriptHost::create(fs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("ext_move.script", R"(
        void OrderMoveNear() {
            GameObjectList units = Game::GetGameObjects("ff_near");
            GameObjectList houses = Game::GetGameObjects("house");
            units.GetObject(0)->PushActionMove(ACTION_NEWLIST, houses.GetObject(0), TARGET_EXTINGUISH_PERSON);
        }
        void OrderMoveFar() {
            GameObjectList units = Game::GetGameObjects("ff_far");
            GameObjectList houses = Game::GetGameObjects("house");
            units.GetObject(0)->PushActionMove(ACTION_NEWLIST, houses.GetObject(0), TARGET_EXTINGUISH_PERSON);
        }
    )");
    REQUIRE(sid);

    REQUIRE(host.call_function(*sid, "OrderMoveNear"));
    const sim::Mover* near_m = sim.world().mover(ff_near);
    REQUIRE(near_m);
    REQUIRE(near_m->actions.size() == 1);
    CHECK(near_m->actions.front().type == sim::Action::Type::Move);
    CHECK(sim::distance_xy(near_m->actions.front().target, {350, 0, 0}) < 1.0f);

    REQUIRE(host.call_function(*sid, "OrderMoveFar"));
    const sim::Mover* far_m = sim.world().mover(ff_far);
    REQUIRE(far_m);
    for (const auto& a : far_m->actions) {
        CHECK(a.type != sim::Action::Type::EnterHouse);
    }
}

TEST_CASE("command dispatch: hidden spawned panel vehicle can be selected and update display icons") {
    sim::SimSetup setup;
    model::UnitPrototype desk, panel;
    desk.type = 7;
    desk.commands = {"ShowBeds", "InitPanel"};
    panel.type = 7;
    panel.commands = {"Bed1", "Bed2"};
    setup.units.emplace("desk.e4p", desk);
    setup.units.emplace("panel.e4p", panel);

    sim::Simulation sim(setup);
    const sim::ObjectId desk_id = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "desk.e4p", "desk", {0, 0, 0}, 0, sim::kHostPlayer});
    sim.execute(sim::cmd::SetCommandable{desk_id, true});
    sim.execute(sim::CommandMessage{sim::kHostPlayer, sim::cmd::SetSelected{desk_id, true}});
    REQUIRE(sim.is_selected(desk_id, sim::kHostPlayer));

    vfs::Vfs fs;
    auto created = LegacyScriptHost::create(fs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto sid_panel = host.load_source("mod:Scripts/Game/Command/panel.script", R"(
        Vehicle PanelObj;
        int pc = 0;

        object InitPanel : CommandScript {
            InitPanel() { SetRestrictions(RESTRICT_SELFEXECUTE); }
            bool CheckTarget(GameObject *Caller, Actor *Target, int ChildID) { return true; }
            void PushActions(GameObject *Caller, Actor *Target, int ChildID) {
                PanelObj = Game::CreateVehicle("panel.e4p", "panel");
                PanelObj.Hide();
            }
        };

        object ShowBeds : CommandScript {
            ShowBeds() { SetRestrictions(RESTRICT_SELFEXECUTE); }
            bool CheckPossible(GameObject *Caller) {
                bool r = pc < 2;
                pc = 0;
                return r;
            }
            bool CheckTarget(GameObject *Caller, Actor *Target, int ChildID) {
                bool r = false;
                if (Caller->GetID() == Target->GetID()) {
                    if (pc == 1) {
                        GameObjectList gl = Game::GetSelectedGameObjects();
                        for (int k = 0; k < gl.GetNumObjects(); k++)
                            GameObject(gl.GetObject(k)).Deselect();
                        PanelObj.Select();
                        r = true;
                    }
                    pc++;
                }
                return r;
            }
            void PushActions(GameObject *Caller, Actor *Target, int ChildID) {}
        };
    )");
    REQUIRE(sid_panel);

    const auto sid_display = host.load_source("mod:Scripts/Game/Command/display.script", R"(
        char buf[64];
        bool updated = false;

        class Helper : CommandScript {
            void Init() { SetIcon("bed_0"); }
            void SetBedIcon(int count) {
                snprintf(buf, 64, "bed_%i", count);
                SetIcon(buf);
            }
            bool CheckPossible(GameObject *Caller) {
                if (!updated) {
                    updated = true;
                    Bed1.SetBedIcon(4);
                    Bed2.SetBedIcon(7);
                }
                return false;
            }
        };

        object Bed1 : CommandScript {
            Bed1() { Helper::Init(); }
            void SetBedIcon(int count) { Helper::SetBedIcon(count); }
            bool CheckPossible(GameObject *Caller) { return Helper::CheckPossible(Caller); }
        };

        object Bed2 : CommandScript {
            Bed2() { Helper::Init(); }
            void SetBedIcon(int count) { Helper::SetBedIcon(count); }
            bool CheckPossible(GameObject *Caller) { return Helper::CheckPossible(Caller); }
        };
    )");
    REQUIRE(sid_display);

    sim.set_script_player(sim::kHostPlayer);
    REQUIRE(press_command(host, sim, "InitPanel", desk_id).ran);
    const sim::ObjectId panel_id = sim.world().find_by_name("panel");
    REQUIRE(panel_id);
    CHECK((sim.world().flags(sim.world().slot(panel_id)) & sim::kHidden) != 0);

    // Evaluate bar on desk (resets pc = 0), then press ShowBeds.
    const sim::ObjectId desk_units[] = {desk_id};
    auto desk_bar = command_bar(host, sim, desk_units);
    REQUIRE_FALSE(desk_bar.empty());
    const CommandRun run = press_command(host, sim, "ShowBeds", desk_id);
    CHECK(run.ran);
    CHECK_FALSE(sim.is_selected(desk_id, sim::kHostPlayer));
    CHECK(sim.is_selected(panel_id, sim::kHostPlayer));

    // Querying the panel's command bar updates the display icons via Helper::SetBedIcon.
    const sim::ObjectId panel_units[] = {panel_id};
    const auto bar = settled_command_bar(host, sim, panel_units, {});
    REQUIRE(bar.size() == 2);
    CHECK(bar[0].name == "Bed1");
    CHECK(bar[0].icon == "bed_4");
    CHECK_FALSE(bar[0].possible);
    CHECK(bar[1].name == "Bed2");
    CHECK(bar[1].icon == "bed_7");
    CHECK_FALSE(bar[1].possible);
}

TEST_CASE("command dispatch: Extinguish and Cool appear in an installed DLK basket with empty hands") {
    sim::SimSetup setup;
    model::UnitPrototype dlk, ff;
    dlk.type = model::vehicle_type::kTurntableLadder;
    dlk.animations = {"dlk_support_out", "dlk_support_in"};
    dlk.mover_class = model::MoverClass::Car;
    dlk.passengers = 2;
    ff.commands = {"Extinguish", "Cool"};
    setup.units.emplace("dlk.e4p", dlk);
    setup.units.emplace("ff.e4p", ff);

    sim::Simulation sim(setup);
    const sim::ObjectId dlk_id = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "dlk.e4p", "dlk", {0, 0, 0}, 0, sim::kHostPlayer});
    const sim::ObjectId ff_id = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "ff.e4p", "ff", {100, 0, 0}, 0, sim::kHostPlayer});
    const sim::ObjectId crate_id = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Object, "", "crate", {300, 0, 0}, 0, sim::kNoPlayer});
    sim.execute(sim::cmd::Ignite{crate_id, 0u});

    vfs::Vfs fs;
    auto created = LegacyScriptHost::create(fs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);

    const auto sid = host.load_source("mod:Scripts/Game/Command/dlk_extinguish.script", R"(
        object Extinguish : CommandScript {
            Extinguish() {
                SetPossibleCallers(ACTOR_PERSON | ACTOR_VEHICLE);
                SetPossibleEquipment(EQUIP_FIRE_EXTINGUISHER | EQUIP_FIREHOSE);
            }
            bool CheckTarget(GameObject *Caller, Actor *Target, int ChildID) {
                Person p(Caller);
                return p.CanUseDLKCannon();
            }
            void PushActions(GameObject *Caller, Actor *Target, int ChildID) {}
        };
        object Cool : CommandScript {
            Cool() {
                SetPossibleCallers(ACTOR_PERSON | ACTOR_VEHICLE);
                SetPossibleEquipment(EQUIP_FIRE_EXTINGUISHER | EQUIP_FIREHOSE);
            }
            bool CheckTarget(GameObject *Caller, Actor *Target, int ChildID) {
                Person p(Caller);
                return p.CanUseDLKCannon();
            }
            void PushActions(GameObject *Caller, Actor *Target, int ChildID) {}
        };
    )");
    REQUIRE(sid);

    const sim::ObjectId units[] = {ff_id};
    // On foot with empty hands: Extinguish and Cool are hidden.
    CHECK(command_bar(host, sim, units).empty());

    // Install DLK and enter the basket.
    sim.execute(sim::cmd::PushLadder{dlk_id, sim::LadderOp::Install, sim::kNoObject, {}, -1, false,
                                     sim::ActionInsert::NewList});
    sim.execute(sim::cmd::PushLadder{ff_id, sim::LadderOp::EnterBasket, dlk_id, {}, -1, false,
                                     sim::ActionInsert::NewList});
    for (int i = 0; i < 400 && !sim.in_basket(ff_id); ++i) {
        sim.tick();
    }
    REQUIRE(sim.in_basket(ff_id));
    REQUIRE(sim.world().ladder(dlk_id).installed);
    REQUIRE_FALSE(sim.world().ladder(dlk_id).basket_moving);

    // In the installed DLK basket with empty hands: Extinguish and Cool are shown and usable.
    const auto bar = command_bar(host, sim, units);
    REQUIRE(bar.size() == 2);
    CHECK(bar[0].name == "Extinguish");
    CHECK(bar[0].possible);
    CHECK(bar[1].name == "Cool");
    CHECK(bar[1].possible);

    const auto choice = choose_command(host, sim, units, crate_id, {300, 0, 0}, false, "Extinguish");
    CHECK(choice.check.valid);
    CHECK(choice.command == "Extinguish");
}

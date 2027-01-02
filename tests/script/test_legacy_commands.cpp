// Command scripts: the host's registry (names without case), the settings that
// CommandScript::Set… records, and the commands of an object in the simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

// The legacy API's values, as the scripts see them.
#include "legacy_api.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <string>

using namespace oe;
using namespace oe::script;
namespace api = oe::legacy_api;

namespace {

std::string read_script(const char* name)
{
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

constexpr std::uint32_t bits(std::int64_t v) { return static_cast<std::uint32_t>(v); }

} // namespace

TEST_CASE("command scripts: settings, names without case, commands of objects")
{
    sim::Simulation sim(sim::SimSetup{});
    const sim::ObjectId unit = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "lf.e4p", "LF 1", {0, 0, 0}, 0, sim::kNoPlayer});

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);

    auto id = host.load_source("mod:Scripts/Game/Command/commands.script", read_script("commands.script"));
    REQUIRE(id);
    CHECK(host.commands().size() == 3);

    SUBCASE("settings from the constructor")
    {
        const CommandInfo* alarm = host.find_command("VcmdAlarm");
        REQUIRE(alarm != nullptr);
        CHECK(alarm->name == "VcmdAlarm");
        CHECK(alarm->script == *id);
        const CommandSettings& s = alarm->settings;
        CHECK(s.icon == "alarm");
        CHECK(s.cursor == "alarm");
        CHECK(s.bitmap_name == "alarm_bitmap");
        CHECK(s.action_cursor == "alarm_action");
        CHECK(s.command_name == "Alarm");
        CHECK(s.infotext_visible == true);
        CHECK(s.valid_targets == bits(api::ACTOR_VEHICLE | api::ACTOR_OBJECT));
        CHECK(s.restrictions == bits(api::RESTRICT_NOTDESTROYED | static_cast<std::int64_t>(api::RESTRICT_SELFEXECUTE)));
        CHECK(s.restrictions2 == bits(api::RESTRICT2_ISHYDRANT | api::RESTRICT2_CANBEPICKEDUP));
        CHECK(s.possible_callers == bits(api::ACTOR_PERSON | api::ACTOR_VEHICLE));
        CHECK(s.possible_equipment == bits(api::EQUIP_FIRE_EXTINGUISHER | api::EQUIP_FIREHOSE));
        CHECK(s.possible_exists == bits(api::CPE_INJURED_PERSON | api::CPE_WOUNDED_SQUAD));
        CHECK(s.needs_car_with_flag_set == bits(api::OF_HAS_SHEARS));
        CHECK(s.needs_connected_hose == api::CFN_FAIL);
        CHECK(s.group_id == api::CGROUP_LIGHT);
        CHECK(s.group_leader == true);
        CHECK(s.priority == 200);
        CHECK(s.double_clickable == true);
        CHECK(s.self_click_activation == true);
        CHECK(s.activation_by_left_click == false);
        CHECK(s.keep_as_current_command == true);
        CHECK(s.deselect_caller == false);
        CHECK(s.highlighting_enabled == false);

        // A command that sets nothing has nothing set.
        const CommandInfo* locked = host.find_command("DummyIsLocked");
        REQUIRE(locked != nullptr);
        CHECK(locked->settings == CommandSettings{});
    }

    SUBCASE("names ignore case; unknown names find nothing")
    {
        CHECK(host.find_command("vcmdalarm") == host.find_command("VcmdAlarm"));
        CHECK(host.find_command("VCMDALARM") != nullptr);
        CHECK(host.find_command("dummyislocked")->name == "DummyIsLocked");
        CHECK(host.find_command("NoSuchCommand") == nullptr);
        CHECK(host.find_command("") == nullptr);
    }

    SUBCASE("settings changed inside a callback are read right after it")
    {
        const Value args[] = {ObjectRef{"GameObject", nullptr}, ObjectRef{"Actor", nullptr}, std::int64_t{0}};
        auto r = host.call_method(*id, "VcmdAlarm", "CheckTarget", args);
        REQUIRE(r);
        CHECK(std::get<bool>(*r)); // the restriction getters see the bit values
        const CommandSettings& s = host.find_command("VcmdAlarm")->settings;
        CHECK(s.priority == 2000);
        CHECK(s.cursor == "alarm_hover");
    }

    SUBCASE("commands of an object and the current command")
    {
        // A script finds the object by name, as scripts do.
        auto list_script = host.load_source("mod:Scripts/Game/Command/runner.script",
                                            "object Runner : CommandScript { Runner() {}\n"
                                            "  GameObject* Find(const char* name) { GameObjectList l = Game::GetGameObjects(name);"
                                            " return l.GetNumObjects() == 1 ? l.GetObject(0) : NULL; } };\n");
        REQUIRE(list_script);
        const Value name[] = {std::string("LF 1")};
        auto obj = host.call_method(*list_script, "Runner", "Find", name);
        REQUIRE(obj);
        REQUIRE(std::holds_alternative<ObjectRef>(*obj));
        REQUIRE(std::get<ObjectRef>(*obj).address != nullptr);

        const Value caller[] = {*obj};
        auto r = host.call_method(*id, "UseCommands", "Run", caller);
        REQUIRE(r);
        CHECK(std::get<std::int64_t>(*r) == 511);
        // What the scripts did is in the simulation: the declared spelling for a command,
        // the written one for a flag.
        const sim::World& w = sim.world();
        const std::uint32_t slot = w.slot(unit);
        REQUIRE(w.commands(slot).size() == 1);
        CHECK(w.commands(slot)[0].name == "VcmdAlarm");
        CHECK_FALSE(w.commands(slot)[0].enabled);

        auto current = host.call_method(*id, "UseCommands", "Current");
        REQUIRE(current);
        CHECK(std::get<std::int64_t>(*current) == 7);
        CHECK(host.current_command() == "VcmdAlarm");
        host.set_current_command("");
        CHECK(host.current_command().empty());
    }

    SUBCASE("scripts can distinguish a missing named marker from an existing one")
    {
        const auto query = host.load_source("lookup.script", R"(
            int Lookup(const char* name) {
                VehicleList vehicles(name);
                GameObjectList objects = Game::GetGameObjects(name);
                if (vehicles.GetNumVehicles() == 0 && objects.GetNumObjects() == 0) return 0;
                int found = 0;
                if (vehicles.GetNumVehicles() > 0) found += 1;
                if (objects.GetNumObjects() > 0) found += 2;
                return found;
            }
        )");
        REQUIRE(query);
        const Value missing[] = {std::string("not placed")};
        const Value present[] = {std::string("LF 1")};
        const auto none = host.call_function(*query, "Lookup", missing);
        const auto both = host.call_function(*query, "Lookup", present);
        REQUIRE(none);
        REQUIRE(both);
        CHECK(std::get<std::int64_t>(*none) == 0);
        CHECK(std::get<std::int64_t>(*both) == 3);
    }

    SUBCASE("unloading a script forgets its commands")
    {
        host.unload(*id);
        CHECK(host.find_command("VcmdAlarm") == nullptr);
        CHECK(host.commands().empty());
    }
    host.set_simulation(nullptr);
}

TEST_CASE("command scripts: PushActionGetEquipment queues self and vehicle pickups without carry flags")
{
    sim::Simulation sim(sim::SimSetup{});
    vfs::Vfs files;
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto person = api::Game::CreatePerson("person", "worker");
    person.SetPosition(api::Vector(100, 150, 0));
    auto vehicle = api::Game::CreateVehicle("van", "source");
    vehicle.SetPosition(api::Vector(100, 0, 0));

    person.PushActionGetEquipment(api::ACTION_NEWLIST, &person, api::EQUIP_SHEARS);
    CHECK_FALSE(person.IsEquipped());
    sim.tick();
    CHECK(person.GetEquipment() == api::EQUIP_SHEARS);
    person.PushActionGetEquipment(api::ACTION_APPEND, &vehicle, api::EQUIP_FIRE_EXTINGUISHER);
    CHECK(person.GetEquipment() == api::EQUIP_SHEARS);
    sim.tick();
    CHECK(person.GetEquipment() == api::EQUIP_FIRE_EXTINGUISHER);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script placement: first ground position, explicit height and later moves")
{
    model::Map map;
    map.terrain.width = map.terrain.height = 4;
    map.terrain.spacing = 500;
    map.terrain.origin = {-1000, -1000};
    map.terrain.heights.assign(16, -780);
    map.cell_grid.assign(256 * 256, 254);
    std::fill_n(map.cell_grid.begin(), 128 * 256, 253); // water below y = -250
    sim::Simulation sim(map, {});
    vfs::Vfs files;
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);

    const auto& world = sim.world();
    const auto id = world.next_id();
    auto person = api::Game::CreatePerson("person", "worker");
    REQUIRE(world.exists(id));
    const auto slot = world.slot(id);
    person.UpdatePlacement();
    CHECK((world.flags(slot) & sim::kUnplaced) != 0);

    const api::Vector above(100, 150, -280);
    SUBCASE("a new person defaults to ground placement") {
        person.SetPosition(above);
        CHECK(world.position(slot).z == -780);
    }
    SUBCASE("keep the height over water") {
        REQUIRE(sim.water_at({100, -500, -780}));
        person.SetPosition(api::Vector(100, -500, -280));
        CHECK(world.position(slot).z == -280);
    }
    SUBCASE("custom placement takes the floor only on the first high placement") {
        person.SetPlacement(api::PLACEMENT_CUSTOM_PLACEMENT);
        person.SetPosition(above);
        CHECK(world.position(slot) == Vec3{100, 150, -780});
        person.SetPosition(above);
        CHECK(world.position(slot).z == -280);
    }
    SUBCASE("disabled placement keeps the script height") {
        person.SetPlacementNone();
        person.SetPosition(above);
        person.UpdatePlacement();
        CHECK(world.position(slot).z == -280);
    }
    CHECK((world.flags(slot) & sim::kUnplaced) == 0);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script object lists preserve occupants, carried props and saved scene references")
{
    model::Map map;
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.name = "slope";
    path.points = {{0, 100, 0}, {100, 100, 0}, {200, 100, 0}};
    map.entities.push_back(path);
    model::MapEntity spawn;
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.name = spawn.reference = path.name;
    spawn.points = {{25, 100, 0}};
    map.entities.push_back(spawn);
    sim::SimSetup setup;
    auto& dog = setup.units["dog"].person.emplace();
    dog.role = static_cast<int>(sim::PersonRole::Squad);
    dog.rescue_dog = true;
    sim::Simulation sim(map, setup);
    vfs::Vfs files;
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);

    auto car = api::Game::CreateVehicle("car", "wreck");
    auto person = api::Game::CreatePerson("person", "wreck");
    auto prop = api::Game::CreateObject("object", "evidence");
    car.SetPosition(api::Vector(1000, 1000, 0));
    person.SetPosition(api::Vector(100, 100, 0));
    prop.SetPosition(api::Vector(100, 110, 0));

    SUBCASE("a queued pickup uses the equipment door when its compartment is missing") {
        REQUIRE((*host)->load_source("mod:Scripts/Approach.script", R"(
            object Approach : CommandScript {
                void PushActions(GameObject *Caller, Actor *Target, int child) {
                    Vehicle truck(Target);
                    Caller->PushActionMove(ACTION_INSERT, truck.GetChildPosition("locker"));
                }
            };
        )"));
        CHECK(car.GetChildPosition("locker").GetLen() == 0);
        person.PushActionGetEquipment(api::ACTION_NEWLIST, &car, api::EQUIP_SHEARS);
        person.PushActionExecuteCommand(api::ACTION_INSERT, "Approach", &car, 0, false);
        for (int i = 0; i < 400 && !person.IsEquipped(); ++i) sim.tick();
        CHECK(person.GetEquipment() == api::EQUIP_SHEARS);
        CHECK(car.GetChildPosition("locker").GetLen() == 0);
    }
    SUBCASE("a rescue dog finds an undiscovered casualty before revisiting a known one") {
        auto searcher = api::Game::CreatePerson("dog", "searcher");
        searcher.SetPosition(api::Vector(100, 160, 0));
        auto known = api::Game::CreatePerson("person", "known");
        known.SetPosition(api::Vector(110, 160, 0));
        known.Injure(api::INJUREREASON_ENERGY);
        person.Injure(api::INJUREREASON_ENERGY);
        person.SetFoundByDog(false);
        REQUIRE(person.IsFlagSet(api::OF_HIDDEN));
        searcher.PushActionDogSearch(api::ACTION_NEWLIST);
        for (int i = 0; i < 10; ++i) sim.tick();
        CHECK_FALSE(person.IsFlagSet(api::OF_HIDDEN));
    }
    SUBCASE("injury counters include a hidden occupant only when the building is in play") {
        const auto house = sim.world().next_id();
        sim.execute(sim::cmd::Spawn{sim::ObjectKind::OpenHouse, "house", "", {}, 0, sim::kNoPlayer});
        REQUIRE(person.SetEnteredHouseID(static_cast<int>(house.value)));
        person.Injure(api::INJUREREASON_ENERGY);
        person.Hide();
        sim.execute(sim::cmd::SetHidden{house, true});
        CHECK_FALSE(api::Game::ExistsInjuredPerson());
        CHECK(api::Game::GetNumInjuredPersonNotOnTransport() == 0);
        sim.execute(sim::cmd::SetHidden{house, false});
        CHECK(api::Game::ExistsInjuredPerson());
        CHECK(api::Game::GetNumInjuredPersonNotOnTransport() == 1);
    }
    SUBCASE("a name can identify the car and its passenger") {
        CHECK_FALSE(car.SetEnclosedPerson("evidence"));
        REQUIRE(car.SetEnclosedPerson("wreck"));
        CHECK(person.GetContainerObjectID() == car.GetID());
        CHECK_FALSE(person.IsCarried());
        REQUIRE(car.RemoveEnclosedPerson());
        CHECK(person.GetContainerObjectID() == 0);
    }
    SUBCASE("pickup hides the item but preserves the relationship in both directions") {
        person.PushActionPickUp(api::ACTION_NEWLIST, &prop);
        for (int i = 0; i < 10; ++i) sim.tick();
        REQUIRE(person.GetCarriedObjects().GetNumObjects() == 1);
        CHECK(prop.IsCarried());
        CHECK(prop.GetContainerObjectID() == person.GetID());
        person.PushActionDrop(api::ACTION_NEWLIST);
        for (int i = 0; i < 10; ++i) sim.tick();
        CHECK_FALSE(prop.IsCarried());
        CHECK(prop.GetContainerObjectID() == 0);
    }
    SUBCASE("a named path and its emitter can both identify the spawn point") {
        api::PathList paths("slope");
        REQUIRE(paths.GetNumPaths() == 1);
        api::SpawnPoint emitter(paths.GetPath(0));
        REQUIRE(emitter.IsValid());
        CHECK(emitter.GetPosition().x == 25);
    }
    SUBCASE("a scripted drowning enables the rescue command until the animation changes") {
        CHECK_FALSE(api::Game::ExistsDrowningPerson());
        person.SetAnimation("drown1");
        CHECK(person.IsDrowning());
        CHECK(api::Game::ExistsDrowningPerson());
        person.SetAnimation("idle");
        CHECK_FALSE(api::Game::ExistsDrowningPerson());
    }
    SUBCASE("path queries replace the output and deduplicate adjacent legs") {
        prop.Hide();
        api::GameObjectList list("wreck");
        REQUIRE(api::Game::CollectObstaclesOnPath("Slope", list));
        REQUIRE(list.GetNumObjects() == 1);
        CHECK(list.GetObject(0)->GetID() == person.GetID());
        CHECK_FALSE(api::Game::CollectObstaclesOnPath("missing", list));
        CHECK(list.GetNumObjects() == 0);
    }
    SUBCASE("script globals retain snapshots during unrelated list churn") {
        const auto script = (*host)->load_source("mod:Scripts/lists.script", R"(
            VehicleList saved;
            void Remember() {
                VehicleList cars("wreck");
                saved = cars;
            }
            int Count() { return saved.GetNumVehicles(); }
        )");
        REQUIRE(script);
        REQUIRE((*host)->call_function(*script, "Remember"));
        auto second = api::Game::CreateVehicle("other", "wreck");
        REQUIRE(second.IsValid());
        for (int i = 0; i < 9000; ++i) {
            api::GameObjectList transient("wreck");
        }
        const auto count = (*host)->call_function(*script, "Count");
        REQUIRE(count);
        CHECK(std::get<std::int64_t>(*count) == 1);
        (*host)->unload(*script);
    }
    (*host)->set_simulation(nullptr);
}

TEST_CASE("FindFreePosition keeps people outside vehicle bodies while allowing spots beside them")
{
    model::Map map;
    map.terrain.width = map.terrain.height = 4;
    map.terrain.spacing = 500;
    map.terrain.origin = {-1000, -1000};
    map.terrain.heights.assign(16, 0);
    map.cell_grid.assign(256 * 256, 254);
    sim::SimSetup setup;
    setup.vehicle_sizes["engine.e4p"] = {300, 100};
    sim::Simulation sim(map, setup);
    vfs::Vfs files;
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);

    auto engine = api::Game::CreateVehicle("engine.e4p", "engine");
    engine.SetPosition(api::Vector(0, 0, 0));
    auto person = api::Game::CreatePerson("person", "crew");

    api::Vector inside(0, 0, 0);
    REQUIRE(api::Game::FindFreePosition(&person, inside, 150));
    CHECK((std::abs(inside.x) >= 150 || std::abs(inside.y) >= 50));

    // Beside the long side: inside the vehicle's round radius_xy (~158) but outside its 300x100 body.
    api::Vector beside(0, 80, 0);
    REQUIRE(api::Game::FindFreePosition(&person, beside, 150));
    CHECK(beside.x == doctest::Approx(0));
    CHECK(beside.y == doctest::Approx(80));

    (*host)->set_simulation(nullptr);
}

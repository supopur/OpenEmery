// The base game's own unit commands (MoveTo, EnterCar, EmptyCar, GoHome, FlyTo) move
// units in the simulation, with unit data read from the game's prototypes and
// Specs/vehicles.xml. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/script/legacy_preprocess.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

std::filesystem::path game_data() {
    std::filesystem::path p = std::getenv("OE_GAME_DIR");
    return std::filesystem::is_directory(p / "Data") ? p / "Data" : p;
}

constexpr const char* kRtw = "mod:Prototypes/Vehicles/Ambulance/rtw.e4p";
constexpr const char* kRhc = "mod:Prototypes/Vehicles/Ambulance/rhc.e4p";
constexpr const char* kTlf = "mod:Prototypes/Vehicles/Fire Department/tlf.e4p";
constexpr const char* kItw = "mod:Prototypes/Vehicles/Ambulance/itw.e4p";

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(id);
        if (!m || m->actions.empty()) {
            return true;
        }
    }
    return false;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

} // namespace

TEST_CASE("base game: unit data of prototypes and vehicles.xml" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto m = vfs::DirectoryMount::open(game_data());
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    auto xml = v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    CHECK(seats->size() == 29);
    CHECK(seats->at("mod:prototypes/vehicles/fire department/tlf.e4p") == std::pair{3, 0});
    CHECK(seats->at("mod:prototypes/vehicles/ambulance/itw.e4p") == std::pair{4, 9});

    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    const auto units = codec::legacy::unit_prototypes(read, model::Map{}, *seats);
    CHECK(units.size() == 29); // every vehicle of the catalogue reads
    const auto& tlf = units.at("mod:prototypes/vehicles/fire department/tlf.e4p");
    CHECK(tlf.type == 8); // VT_FIREFIGHTERS_TLF
    CHECK(tlf.passengers == 3);
    CHECK(tlf.transports == 0);
    CHECK_FALSE(tlf.flying());
    std::size_t equipment = 0, person = 0;
    for (const auto& d : tlf.doors) {
        equipment += d.use == model::DoorUse::Equipment;
        person += d.use == model::DoorUse::Person;
    }
    CHECK(person == 1);
    CHECK(equipment >= 2);
    const auto& rhc = units.at("mod:prototypes/vehicles/ambulance/rhc.e4p");
    CHECK(rhc.type == 22); // VT_AMBULANCE_RHC
    CHECK(rhc.flying());
    CHECK(rhc.siren.empty());
    CHECK(rhc.command_voice == "man/2");
    CHECK(units.at("mod:prototypes/vehicles/ambulance/rtw.e4p").command_voice == "woman/1");
    CHECK(tlf.command_voice == "man/0");
    const auto& itw = units.at("mod:prototypes/vehicles/ambulance/itw.e4p");
    CHECK(itw.type == 20); // VT_AMBULANCE_ITW
    CHECK(itw.passengers == 4); // from the prototype itself
    CHECK(itw.transports == 9);
    // A building's entrance door (open house floors).
    auto floor = v.read("Prototypes/OpenHouses/ruin10/ruin10_floor.e4p");
    REQUIRE(floor);
    auto doc = codec::legacy::read_e4p(*floor);
    REQUIRE(doc);
    const auto building = codec::legacy::unit_prototype(*doc);
    REQUIRE(building.entrance_door());
    CHECK(building.entrance_door()->id == 7700);
    CHECK(building.entrance_door()->front.x == doctest::Approx(-1));
    CHECK(building.has_ground_entrance());
}

TEST_CASE("base game: MoveTo, EnterCar, EmptyCar, GoHome and FlyTo move units" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto m = vfs::DirectoryMount::open(game_data());
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    auto xml = v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, model::Map{}, *seats);
    setup.base = Vec3{5000, 0, 0};
    // Fire data and materials: a vehicle's energy comes from them, and EnterCar refuses a
    // vehicle at 10 % energy or less.
    auto materials_xml = v.read("Specs/materials.xml");
    REQUIRE(materials_xml);
    auto materials = codec::legacy::read_fire_materials(*materials_xml);
    REQUIRE(materials);
    setup.fire.materials = &materials->materials;
    for (const char* p : {kRtw, kRhc}) {
        auto bytes = read(p);
        REQUIRE(bytes);
        auto doc = codec::legacy::read_e4p(*bytes);
        REQUIRE(doc);
        std::string key = p;
        for (char& c : key) {
            c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }
        setup.fire.prototypes.emplace(key, codec::legacy::fire_prototype(*doc));
    }
    Simulation sim(setup);
    const ObjectId rtw = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kRtw, "rtw", {0, 0, 0}, 0, PlayerId{1}});
    const ObjectId rhc = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kRhc, "rhc", {0, 3000, 0}, 0, PlayerId{1}});
    const ObjectId medic = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "medic", {800, -800, 0}, 0, PlayerId{1}});
    REQUIRE(sim.world().mover(rtw)->max_passengers == 2); // vehicles.xml: RTW space 2
    (void)kTlf;
    (void)kItw;

    auto host_res = LegacyScriptHost::create(v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto load = [&](const char* path) {
        auto id = host.load(path);
        REQUIRE_MESSAGE(id, path);
        return *id;
    };
    const ScriptId move = load("Scripts/Game/Command/move.script");
    const ScriptId enter = load("Scripts/Game/Command/entercar.script");
    const ScriptId empty = load("Scripts/Game/Command/emptycar.script");
    const ScriptId home = load("Scripts/Game/Command/gohome.script");
    const ScriptId fly = load("Scripts/Game/Command/FlyTo.script");

    auto args = [](ObjectId caller, ObjectId target) {
        return std::vector<Value>{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    };

    // MoveTo: CheckTarget asks CheckMoveConditions, PushActions walks to the click.
    set_command_position({1500, -1500, 0});
    {
        const auto a = args(medic, kNoObject);
        auto ok = host.call_method(move, "MoveTo", "CheckTarget", a);
        REQUIRE(ok);
        CHECK(std::get<bool>(*ok));
        REQUIRE(host.call_method(move, "MoveTo", "PushActions", a));
    }
    REQUIRE(run_until_idle(sim, medic, 30));
    CHECK(distance_xy(pos(sim, medic), {1500, -1500, 0}) < 1);

    // EnterCar: walk to the RTW's passenger door, turn, get in.
    {
        const auto a = args(medic, rtw);
        // With fire data the RTW is whole (EnterCar refuses a vehicle at 10 % energy or
        // less). This medic has no prototype and so no commands: CheckTarget would refuse
        // (it asks HasCommand("Heal")), so PushActions is called directly. The command
        // bar test below runs the whole check with a real doctor.
        CHECK(sim.fire().energy(rtw) > 0.1f * sim.fire().max_energy(rtw));
        REQUIRE(host.call_method(enter, "EnterCar", "PushActions", a));
        const auto& q = sim.world().mover(medic)->actions;
        REQUIRE(q.size() == 3);
        const auto door = sim.door_point(rtw, model::DoorUse::Person, pos(sim, medic));
        REQUIRE(door);
        CHECK(distance_xy(q[0].target, *door) < 1);
    }
    REQUIRE(run_until_idle(sim, medic, 30));
    CHECK(sim.world().mover(rtw)->passengers == std::vector<ObjectId>{medic});

    // EmptyCar on the vehicle itself: everybody out.
    {
        const auto a = args(rtw, rtw);
        auto possible = host.call_method(empty, "EmptyCar", "CheckPossible", std::span(a).first(1));
        REQUIRE(possible);
        CHECK(std::get<bool>(*possible));
        REQUIRE(host.call_method(empty, "EmptyCar", "PushActions", a));
    }
    sim.tick();
    CHECK(sim.world().mover(rtw)->passengers.empty());
    CHECK_FALSE(sim.world().mover(medic)->vehicle);

    // GoHome: the vehicle drives to base and leaves the game.
    {
        const auto a = args(rtw, rtw);
        auto ok = host.call_method(home, "GoHome", "CheckTarget", a);
        REQUIRE(ok);
        CHECK(std::get<bool>(*ok));
        REQUIRE(host.call_method(home, "GoHome", "PushActions", a));
    }
    for (int i = 0; i < 2000 && sim.world().exists(rtw); ++i) {
        sim.tick();
    }
    CHECK_FALSE(sim.world().exists(rtw));

    // FlyTo: the helicopter flies to the clicked point and stays in the air.
    set_command_position({2000, 3000, 0});
    {
        const auto a = args(rhc, kNoObject);
        REQUIRE(host.call_method(fly, "FlyTo", "PushActions", a));
    }
    REQUIRE(run_until_idle(sim, rhc, 60));
    CHECK(pos(sim, rhc).x == doctest::Approx(2000));
    CHECK(sim.world().mover(rhc)->airborne);
    host.set_simulation(nullptr);
}

TEST_CASE("base game: the command bar and default right clicks run the game's own scripts" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto m = vfs::DirectoryMount::open(game_data());
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    auto xml = v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    constexpr const char* kMedic = "mod:Prototypes/Persons/Ambulance/doctor_m.e4p"; // has Heal
    constexpr const char* kFirefighter = "mod:Prototypes/Persons/Fire Department/firefighternorm.e4p";
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, model::Map{}, *seats, {kMedic, kFirefighter});
    auto materials_xml = v.read("Specs/materials.xml");
    REQUIRE(materials_xml);
    auto materials = codec::legacy::read_fire_materials(*materials_xml);
    REQUIRE(materials);
    setup.fire.materials = &materials->materials;
    for (const char* p : {kRtw, kRhc}) {
        auto doc = codec::legacy::read_e4p(*read(p));
        REQUIRE(doc);
        std::string key = p;
        for (char& c : key) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        setup.fire.prototypes.emplace(key, codec::legacy::fire_prototype(*doc));
    }
    Simulation sim(setup);
    const ObjectId rtw = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kRtw, "rtw", {0, 0, 0}, 0, PlayerId{1}});
    const ObjectId rhc = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kRhc, "rhc", {0, 3000, 0}, 0, PlayerId{1}});
    const ObjectId medic = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kMedic, "medic", {800, -800, 0}, 0, PlayerId{1}});
    const ObjectId ff = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kFirefighter, "ff", {900, -800, 0}, 0, PlayerId{1}});

    auto host_res = LegacyScriptHost::create(v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    std::size_t files = 0;
    for (const auto& path : v.list()) {
        std::string folded = path;
        for (char& c : folded) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        if (folded.starts_with("scripts/game/command/") && folded.ends_with(".script")) {
            ++files;
            CHECK_MESSAGE(host.load(path), path);
        }
    }
    CHECK(files == 96);
    CHECK(host.commands().size() == 100);

    const auto names = [](const std::vector<CommandButton>& bar) {
        std::vector<std::string> out;
        for (const auto& b : bar) out.push_back(b.name);
        return out;
    };
    {
        const ObjectId units[] = {medic};
        const auto doctor = names(command_bar(host, sim, units));
        REQUIRE(!doctor.empty());
        CHECK(doctor.front() == "MoveTo");
        CHECK(std::find(doctor.begin(), doctor.end(), "EnterCar") != doctor.end());
        const ObjectId heli[] = {rhc};
        const auto bar = command_bar(host, sim, heli);
        // EmptyCar's CheckPossible fails with nobody inside: greyed, in its place.
        CHECK(names(bar) == std::vector<std::string>{"FlyTo", "FlyToLanding", "EmptyCar", "GoHome"});
        CHECK(bar[0].icon == "moveto");
        CHECK_FALSE(bar[2].possible);
        CHECK(bar[3].possible);
        CHECK(bar[3].self_execute);
        const ObjectId firefighter[] = {ff};
        std::size_t equipment = 0;
        for (const auto& b : command_bar(host, sim, firefighter)) equipment += b.equipment;
        CHECK(equipment == 6); // GetExtinguisher, GetFirehose, GetShears, GetJumppad, GetChainsaw, GetAxe
        // What one bar costs on the simulation thread (reported, not checked: the viewer
        // rebuilds it every 0.3 s at most).
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 50; ++i) {
            (void)command_bar(host, sim, firefighter);
        }
        MESSAGE("firefighter command bar: "
                << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 50
                << " ms");
        // Several units: the commands they all have, in the first one's order.
        const ObjectId both[] = {medic, ff};
        const auto shared = names(command_bar(host, sim, both));
        REQUIRE(!shared.empty());
        CHECK(shared.front() == "MoveTo");
        for (const auto& n : shared) {
            CHECK(std::find(doctor.begin(), doctor.end(), n) != doctor.end());
        }
    }

    // Right clicks with no picked command.
    CHECK(default_command(host, sim, medic, kNoObject, {1500, -1500, 0}) == "MoveTo");
    CHECK(default_command(host, sim, rhc, kNoObject, {1500, 3000, 0}) == "FlyTo"); // its first command
    CHECK(default_command(host, sim, medic, rtw, {0, 0, 0}) == "EnterCar");            // on a vehicle

    // The default on the ambulance: EnterCar's CheckTarget then PushActions, and it gets in.
    const CommandRun run = run_command(host, sim, "EnterCar", medic, rtw, pos(sim, rtw));
    CHECK(run.ran);
    CHECK(run.deselect); // EnterCar keeps the default: the unit is deselected
    REQUIRE(run_until_idle(sim, medic, 30));
    CHECK(sim.world().mover(rtw)->passengers == std::vector<ObjectId>{medic});
    // With someone inside, a double click on the ambulance lets them out (EmptyCar).
    CHECK(default_command(host, sim, rtw, rtw, pos(sim, rtw)) == "EmptyCar");

    // A picked command (MoveTo keeps the unit selected) on the ground.
    const CommandRun move = run_command(host, sim, "MoveTo", ff, kNoObject, {2000, -2000, 0});
    CHECK(move.ran);
    CHECK_FALSE(move.deselect);
    REQUIRE(run_until_idle(sim, ff, 30));
    CHECK(distance_xy(pos(sim, ff), {2000, -2000, 0}) < 1);

    // Extinguish on a burning vehicle: the script accepts it (it wants an active fire child;
    // an object that burns as a whole counts its own fire as one).
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::Ignite{rhc, {}, 1e6f});
    sim.tick();
    REQUIRE(sim.fire().is_burning(rhc));
    const CommandRun ext = run_command(host, sim, "Extinguish", ff, rhc, pos(sim, rhc));
    CHECK(ext.ran);
}

TEST_CASE("base game: Heal, Lift and UnloadPerson treat and carry a casualty" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto m = vfs::DirectoryMount::open(game_data());
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    constexpr const char* kDoctor = "mod:Prototypes/Persons/Ambulance/doctor_m.e4p";
    constexpr const char* kTeam = "mod:Prototypes/Persons/Ambulance/paramedic.e4p";
    constexpr const char* kCivil = "mod:Prototypes/Persons/Civil/civilman01.e4p";
    SimSetup setup;
    for (const char* p : {kDoctor, kTeam, kCivil}) {
        auto bytes = read(p);
        REQUIRE_MESSAGE(bytes, p);
        auto doc = codec::legacy::read_e4p(*bytes);
        REQUIRE(doc);
        std::string key = p;
        for (char& c : key) {
            c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        }
        setup.units.emplace(key, codec::legacy::unit_prototype(*doc));
    }
    Simulation sim(setup);
    const ObjectId victim = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kCivil, "victim", {0, 0, 0}, 0, kNoPlayer});
    const ObjectId doctor = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kDoctor, "doctor", {500, 0, 0}, 0, PlayerId{1}});
    const ObjectId team = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kTeam, "team", {-500, 0, 0}, 0, PlayerId{1}});
    REQUIRE(sim.persons().find(team)->paramedic_team);
    REQUIRE(sim.persons().find(doctor)->role == PersonRole::Squad);
    REQUIRE(sim.persons().find(victim)->role == PersonRole::Civilian);

    auto host_res = LegacyScriptHost::create(v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto load = [&](const char* path) {
        auto id = host.load(path);
        REQUIRE_MESSAGE(id, path);
        return *id;
    };
    const ScriptId heal = load("Scripts/Game/Command/heal.script");
    const ScriptId lift = load("Scripts/Game/Command/lift.script");
    const ScriptId unload = load("Scripts/Game/Command/unloadperson.script");
    auto args = [](ObjectId caller, ObjectId target) {
        return std::vector<Value>{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    };
    auto check_target = [&](ScriptId sid, const char* object, ObjectId caller, ObjectId target) {
        auto ok = host.call_method(sid, object, "CheckTarget", args(caller, target));
        REQUIRE(ok);
        return std::get<bool>(*ok);
    };

    // Nobody hurt: nothing to treat or lift.
    CHECK_FALSE(check_target(heal, "Heal", doctor, victim));
    CHECK_FALSE(check_target(lift, "Lift", team, victim));

    sim.execute(cmd::InjurePerson{victim, InjuryReason::Shot});
    sim.execute(cmd::SetPersonValue{victim, PersonValue::Life, 700});
    sim.execute(cmd::SetPersonValue{victim, PersonValue::MedicalLifeGain, 100});

    // Heal: the doctor walks to the treatment point, turns and treats.
    REQUIRE(check_target(heal, "Heal", doctor, victim));
    REQUIRE(host.call_method(heal, "Heal", "PushActions", args(doctor, victim)));
    REQUIRE(sim.world().mover(doctor)->actions.size() == 3);
    CHECK(sim.world().mover(doctor)->actions[2].type == Action::Type::Heal);
    for (int i = 0; i < 20 * 6; ++i) {
        sim.tick();
    }
    CHECK(sim.being_treated(victim));
    // Someone treats it already: a second doctor may not.
    CHECK_FALSE(check_target(heal, "Heal", team, victim));
    for (int i = 0; i < 20 * 30 && !sim.persons().find(victim)->stable; ++i) {
        sim.tick();
    }
    CHECK(sim.persons().find(victim)->stable);
    CHECK(sim.persons().find(victim)->classified);

    // Lift: the paramedic team picks it up; UnloadPerson's group shows while it carries.
    REQUIRE(check_target(lift, "Lift", team, victim));
    REQUIRE(host.call_method(lift, "Lift", "PushActions", args(team, victim)));
    REQUIRE(run_until_idle(sim, team, 30));
    CHECK(sim.persons().find(team)->carrying == victim);
    CHECK_FALSE(check_target(lift, "Lift", team, victim)); // carried already
    CHECK_FALSE(check_target(heal, "Heal", doctor, victim));

    // UnloadPerson on the carried person: put down.
    REQUIRE(check_target(unload, "UnloadPerson", team, victim));
    REQUIRE(host.call_method(unload, "UnloadPerson", "PushActions", args(team, victim)));
    REQUIRE(run_until_idle(sim, team, 5));
    CHECK_FALSE(sim.persons().find(team)->carrying);
    CHECK_FALSE(sim.persons().find(victim)->carried_by);
    CHECK(sim.persons().find(victim)->injured);
}


TEST_CASE("base game: person data of prototypes" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto m = vfs::DirectoryMount::open(game_data());
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*m));
    auto person = [&](const char* path) {
        auto bytes = v.read(path);
        REQUIRE_MESSAGE(bytes, path);
        auto doc = codec::legacy::read_e4p(*bytes);
        REQUIRE(doc);
        const auto u = codec::legacy::unit_prototype(*doc);
        REQUIRE_MESSAGE(u.person, path);
        return *u.person;
    };
    const auto team = person("Prototypes/Persons/Ambulance/paramedic.e4p");
    CHECK(team.paramedic_team);
    CHECK(team.role == 2);
    CHECK(team.squad_type == 3);
    CHECK_FALSE(person("Prototypes/Persons/Ambulance/paramedic_single.e4p").paramedic_team);
    const auto dog = person("Prototypes/Persons/Ambulance/rescuedog.e4p");
    CHECK(dog.rescue_dog);
    CHECK_FALSE(dog.paramedic_team);
    const auto doctor = person("Prototypes/Persons/Ambulance/doctor_f.e4p");
    CHECK_FALSE(doctor.rescue_dog);
    CHECK(doctor.gender == 1);
    CHECK(person("Prototypes/Persons/Animals/cow01_brown.e4p").role == 5);
    CHECK(person("Prototypes/Persons/Civil/civilman01.e4p").role == 1);
    auto vehicle = v.read("Prototypes/Vehicles/Ambulance/rtw.e4p");
    REQUIRE(vehicle);
    CHECK_FALSE(codec::legacy::unit_prototype(*codec::legacy::read_e4p(*vehicle)).person);
}

TEST_CASE("BFERF: Extinguish on a burning vehicle with the mod's scripts" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const std::filesystem::path mod = std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() /
                                      "mods" / "BFERF v1.0.2";
    if (!std::filesystem::exists(mod)) {
        MESSAGE("skipped, BFERF not found");
        return;
    }
    auto base = vfs::DirectoryMount::open(game_data());
    auto m = vfs::DirectoryMount::open(mod);
    REQUIRE(base);
    REQUIRE(m);
    vfs::Vfs v;
    v.add_mount("base", std::move(*base));
    v.add_mount("mod1", std::move(*m));
    const codec::legacy::FileReader read = [&](const std::string& p) -> std::optional<Bytes> {
        auto r = v.read(p);
        return r ? std::optional<Bytes>(std::move(*r)) : std::nullopt;
    };
    auto xml = v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    constexpr const char* kFirefighter = "mod:Prototypes/Persons/Fire Department/firefighternorm.e4p";
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, model::Map{}, *seats, {kFirefighter, kTlf, kRtw});
    auto materials_xml = v.read("Specs/materials.xml");
    REQUIRE(materials_xml);
    auto materials = codec::legacy::read_fire_materials(*materials_xml);
    REQUIRE(materials);
    setup.fire.materials = &materials->materials;
    for (const char* p : {kRtw}) {
        auto doc = codec::legacy::read_e4p(*read(p));
        REQUIRE(doc);
        std::string key = p;
        for (char& c : key) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        setup.fire.prototypes.emplace(key, codec::legacy::fire_prototype(*doc));
    }
    Simulation sim(setup);
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kRtw, "car", {0, 0, 0}, 0, kNoPlayer});
    const ObjectId ff = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kFirefighter, "ff", {900, -800, 0}, 0, PlayerId{1}});

    auto host_res = LegacyScriptHost::create(v);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    for (const auto& path : v.list()) {
        std::string folded = path;
        for (char& c : folded) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        if (folded.starts_with("scripts/game/command/") && folded.ends_with(".script")) {
            (void)host.load(path);
        }
    }
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::Ignite{car, {}, 1e6f});
    sim.tick();
    REQUIRE(sim.fire().is_burning(car));
    const CommandRun ext = run_command(host, sim, "Extinguish", ff, car, pos(sim, car));
    CAPTURE(std::string(ext.refused));
    CHECK(ext.ran);
}

TEST_CASE("base game: a firefighter forces a locked entrance, enters and walks back out" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(game_data());
    REQUIRE(mount);
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    auto level = v.read("Maps/m09.e4m");
    REQUIRE(level);
    auto map = codec::legacy::read_e4m(*level);
    REQUIRE(map);
    // Keep the mission's terrain, building transform and placement flags.
    std::erase_if(map->objects, [](const auto& o) {
        return o.kind != model::MapObjectKind::OpenHouse || !(o.object_flags & 2);
    });
    REQUIRE(map->objects.size() == 1);
    const auto& placed = map->objects.front();
    const ObjectId house{placed.id};
    auto bytes = v.read(placed.prototype);
    REQUIRE(bytes);
    auto doc = codec::legacy::read_e4p(*bytes);
    REQUIRE(doc);
    auto terrain = v.read("Specs/terrain.xml");
    REQUIRE(terrain);
    auto types = codec::legacy::read_terrain_types(*terrain);
    REQUIRE(types);
    SimSetup setup;
    setup.terrain_types = &*types;
    const auto key = vfs::fold_case(placed.prototype);
    setup.units[key] = codec::legacy::unit_prototype(*doc);
    setup.collision[key] = codec::legacy::collision_shapes(*doc);
    REQUIRE(setup.units[key].entrance_door());
    const int child = setup.units[key].entrance_door()->id;
    auto& crew = setup.units["crew"];
    crew.person.emplace();
    crew.person->role = static_cast<int>(PersonRole::Squad);
    crew.commands = {"MoveTo", "EnterHouse", "UseAxe"};
    Simulation sim(*map, setup);
    const auto ff = sim.world().next_id();
    const auto approach = sim.house_door_point(house, child, 350);
    REQUIRE(approach);
    Vec3 outside = *approach;
    outside.z = sim.ground_height(outside.x, outside.y);
    sim.execute(cmd::Spawn{ObjectKind::Person, "crew", "ff", outside, 0, PlayerId{1}});
    auto host = LegacyScriptHost::create(v);
    REQUIRE(host);
    auto& scripts = **host;
    scripts.set_simulation(&sim);
    REQUIRE(scripts.load("Scripts/Game/Command/move.script"));
    REQUIRE(scripts.load("Scripts/Game/Command/EnterHouse.script"));
    REQUIRE(scripts.load("Scripts/Game/Command/UseAxe.script"));
    REQUIRE(sim.world().house_state(house).doors.at(child).second);
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireAxe});
    CHECK(default_command(scripts, sim, ff, house, placed.position) == "UseAxe");
    const auto axe = run_command(scripts, sim, "UseAxe", ff, house, placed.position);
    REQUIRE_MESSAGE(axe.ran, axe.refused);
    REQUIRE(run_until_idle(sim, ff, 30));
    REQUIRE_FALSE(sim.world().house_state(house).doors.at(child).second);
    CHECK(default_command(scripts, sim, ff, house, placed.position) == "EnterHouse");
    const auto enter = run_command(scripts, sim, "EnterHouse", ff, house, placed.position);
    REQUIRE_MESSAGE(enter.ran, enter.refused);
    REQUIRE(run_until_idle(sim, ff, 30));
    REQUIRE(sim.world().mover(ff)->house == house);
    CHECK(default_command(scripts, sim, ff, house, placed.position) == "MoveTo");
    REQUIRE(run_command(scripts, sim, "MoveTo", ff, kNoObject, outside).ran);
    REQUIRE(run_until_idle(sim, ff, 30));
    CHECK_FALSE(sim.world().mover(ff)->house);
    CHECK(distance_xy(pos(sim, ff), outside) < 1);
}

TEST_CASE("base game: ABC protection and DekonP EnterCar and GoHome" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(game_data());
    REQUIRE(mount);
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    const codec::legacy::FileReader read = [&](const std::string& path) -> std::optional<Bytes> {
        auto bytes = v.read(path);
        return bytes ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    };
    constexpr const char* kTruck = "mod:prototypes/vehicles/fire department/dekonp.e4p";
    constexpr const char* kABC = "mod:prototypes/persons/fire department/firefighterabc.e4p";
    constexpr const char* kNormal = "mod:prototypes/persons/fire department/firefighternorm.e4p";
    auto xml = v.read("Specs/vehicles.xml");
    REQUIRE(xml);
    auto seats = codec::legacy::read_vehicle_seats(*xml);
    REQUIRE(seats);
    SimSetup setup;
    setup.units = codec::legacy::unit_prototypes(read, model::Map{}, *seats, {kABC, kNormal});
    auto materials_xml = v.read("Specs/materials.xml");
    REQUIRE(materials_xml);
    auto materials = codec::legacy::read_fire_materials(*materials_xml);
    REQUIRE(materials);
    setup.fire.materials = &materials->materials;
    auto bytes = read(kTruck);
    REQUIRE(bytes);
    auto doc = codec::legacy::read_e4p(*bytes);
    REQUIRE(doc);
    setup.fire.prototypes.emplace(kTruck, codec::legacy::fire_prototype(*doc));
    Simulation sim(setup);
    const auto truck = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, kTruck, "truck", {}, 0, PlayerId{1}});
    const auto abc = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kABC, "protected", {800, 0, 0}, 0, PlayerId{1}});
    const auto normal = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, kNormal, "normal", {800, 200, 0}, 0, PlayerId{1}});
    for (auto kind : {cmd::ContaminationKind::Atomic, cmd::ContaminationKind::Chemical,
                      cmd::ContaminationKind::Biological}) {
        sim.execute(cmd::Expose{abc, kind});
    }
    REQUIRE(sim.persons().find(abc));
    CHECK(sim.persons().find(abc)->contamination == 0);
    sim.execute(cmd::Expose{normal, cmd::ContaminationKind::Chemical});
    REQUIRE(sim.persons().find(normal));
    REQUIRE(sim.persons().find(normal)->contamination == kContamChemical);
    auto host = LegacyScriptHost::create(v);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    REQUIRE((*host)->load("Scripts/Game/Command/entercar.script"));
    const auto home = (*host)->load("Scripts/Game/Command/gohome.script");
    REQUIRE(home);
    REQUIRE(run_command(**host, sim, "EnterCar", normal, truck, pos(sim, truck)).ran);
    REQUIRE(run_until_idle(sim, normal, 30));
    REQUIRE(sim.is_decontaminating(truck));
    CHECK(sim.world().mover(truck)->transports == std::vector<ObjectId>{normal});
    const std::vector<Value> args{game_object_ref(truck)};
    auto allowed = (*host)->call_method(*home, "GoHome", "CheckPossible", args);
    REQUIRE(allowed);
    CHECK_FALSE(std::get<bool>(*allowed));
    for (int i = 0; i < 220; ++i) sim.tick();
    CHECK_FALSE(sim.is_decontaminating(truck));
    allowed = (*host)->call_method(*home, "GoHome", "CheckPossible", args);
    REQUIRE(allowed);
    CHECK(std::get<bool>(*allowed));
    CHECK_FALSE(sim.world().mover(normal)->vehicle);
    CHECK(sim.persons().find(normal)->contamination == 0);
}

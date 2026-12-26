// Script-less freeplay director (oe::sim::Simulation, Specs/fp_params_*.xml).
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup make_freeplay_setup(std::uint32_t seed, float initial_wait = 0.0f, float freq_factor = 1.0f) {
    static const model::FireMaterials kMats{{
        [] {
            model::FireMaterial m;
            m.name = "WoodCrate";
            m.ignition_heat = 2000.0f;
            m.heat_output = 1000.0f;
            m.burn_time = 60.0f;
            m.growth_time = 10.0f;
            m.cooling = 20.0f;
            return m;
        }(),
    }};
    model::FirePrototype crate;
    crate.children.push_back(
        {"FireObject", 1, {0, 0, 0}, 60.0f, 600.0f, "WoodCrate", false, false, std::nullopt});

    model::FreeplayParams fp;
    fp.seed = seed;
    fp.min_duration_between_events = 1.0f;
    fp.max_idle_duration = 0.5f;
    fp.initial_event_wait_duration = initial_wait;
    fp.global_event_frequency_factor = freq_factor;
    fp.rating.upper_limit_hard = 50.0f;

    model::FreeplayEventDef fire_ev;
    fire_ev.name = "EFPRandomFire";
    fire_ev.enabled = true;
    fire_ev.average_frequency = 2.0f;
    fire_ev.worth = 120;
    fire_ev.supervisor_start = "ID_SUPERV_EVENT33";
    fp.events.push_back(fire_ev);

    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params = fp;
    setup.fire.materials = &kMats;
    setup.fire.prototypes["crate.e4p"] = crate;
    return setup;
}

} // namespace

TEST_CASE("sim freeplay: director spawns events deterministically, respects pause/limits, and does not dispatch units") {
    Simulation sim(make_freeplay_setup(1234, 0.5f, 0.0f));
    const ObjectId crate = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate_1", {0, 0, 0}, 0, kNoPlayer});
    const ObjectId player_unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine.e4p", "engine_1", {500, 0, 0}, 0, kHostPlayer});
    sim.tick();

    // Frequency factor 0 suppresses events even after initial wait.
    for (int i = 0; i < 30; ++i) {
        sim.tick();
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(!sim.fire().is_burning(crate));

    // Enabling frequency spawns EFPRandomFire and ignites the crate without moving player units.
    sim.execute(cmd::SetEventFrequency{1.0f});
    for (int i = 0; i < 20 && sim.freeplay_events().empty(); ++i) {
        sim.tick();
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events()[0].type == "EFPRandomFire");
    CHECK(sim.freeplay_events()[0].target == crate);
    CHECK(sim.fire().is_burning(crate));
    // The messages panel's task list has it, open, from the time of day it began.
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks()[0].id == sim.freeplay_events()[0].id);
    CHECK(sim.freeplay_tasks()[0].type == "EFPRandomFire");
    CHECK(sim.freeplay_tasks()[0].state == TaskState::Open);
    CHECK(sim.freeplay_tasks()[0].started <= sim.time_of_day());
    CHECK(sim.freeplay_tasks()[0].started >= sim.time_of_day() - 1.0);
    // Where it happens, for the camera: the event's place and its object, the crate.
    CHECK(sim.freeplay_tasks()[0].target == crate);
    CHECK(sim.freeplay_tasks()[0].position.x == doctest::Approx(sim.freeplay_events()[0].position.x));
    CHECK(sim.freeplay_tasks()[0].position.y == doctest::Approx(sim.freeplay_events()[0].position.y));

    const Mover* unit_mover = sim.world().mover(player_unit);
    REQUIRE(unit_mover != nullptr);
    CHECK(unit_mover->actions.empty());
    CHECK(sim.world().position(unit_mover->slot).x == doctest::Approx(500.0f));

    // Extinguishing the crate auto-completes the event and awards its worth.
    sim.execute(cmd::StopBurning{crate, {}});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
    // The task stays, complete, with its points; snapshots carry the list and the free play flag.
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks()[0].state == TaskState::Complete);
    CHECK(sim.freeplay_tasks()[0].points == 120);
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.freeplay);
    REQUIRE(snap.freeplay_tasks);
    CHECK(*snap.freeplay_tasks == sim.freeplay_tasks());
}

TEST_CASE("sim freeplay: the time of day scales how often events come") {
    SimSetup setup = make_freeplay_setup(7);
    model::FreeplayTimezone night;
    night.start_seconds = 21.0f * 3600.0f;
    night.factors["arsonist"] = 0.0f;
    night.factors["vehicletraffic"] = 0.5f;
    model::FreeplayTimezone day;
    day.start_seconds = 6.0f * 3600.0f;
    setup.freeplay_params->timezones = {day, night};
    setup.freeplay_params->events.front().name = "EFPArsonist";

    setup.freeplay_params->start_time_seconds = 2.0f * 3600.0f; // before the first block: the night one
    Simulation at_night(setup);
    for (int i = 0; i < 200; ++i) {
        at_night.tick();
    }
    CHECK(at_night.freeplay_events().empty());

    setup.freeplay_params->start_time_seconds = 12.0f * 3600.0f;
    Simulation at_noon(setup);
    for (int i = 0; i < 200 && at_noon.freeplay_events().empty(); ++i) {
        at_noon.tick();
    }
    CHECK(!at_noon.freeplay_events().empty());
}

TEST_CASE("sim freeplay: the weather walks the climate's chain") {
    SimSetup setup = make_freeplay_setup(3, 0.0f, 0.0f);
    model::FreeplayWeather fair;
    fair.name = "fair";
    fair.min_seconds = fair.max_seconds = 2.0f;
    fair.next = {{"missing", 5.0f}, {"rain", 1.0f}};
    model::FreeplayWeather rain;
    rain.name = "rain";
    rain.min_seconds = rain.max_seconds = 2.0f;
    rain.rain = 0.5f;
    rain.change_seconds = 15.0f;
    rain.next = {{"fair", 1.0f}};
    setup.freeplay_params->climate = {rain, fair};
    setup.freeplay_params->initial_weather = "fair";

    Simulation sim(setup);
    sim.tick();
    CHECK(sim.weather().name == "fair");
    sim.execute(cmd::SetAtmosphere{0, {1, 1, 1}, true});
    sim.execute(cmd::FlashNow{});
    const auto until = sim.weather().flash_until;
    REQUIRE(until > sim.time());
    sim.execute(cmd::SetWeather{"rain"});
    CHECK(sim.weather().hail);
    CHECK(sim.weather().flash_until == until);
    sim.execute(cmd::SetWeather{"fair"});
    for (int i = 0; i < 2 * setup.tick_rate + 2; ++i) {
        sim.tick();
    }
    CHECK(sim.weather().name == "rain");
    CHECK(sim.weather().rain == doctest::Approx(0.5f));
    CHECK(sim.weather().change_seconds == doctest::Approx(15.0f));
    for (int i = 0; i < 2 * setup.tick_rate + 2; ++i) {
        sim.tick();
    }
    CHECK(sim.weather().name == "fair");
}

TEST_CASE("sim freeplay: a challenge ends when the city is far past the limit") {
    SimSetup setup = make_freeplay_setup(11, 0.0f, 0.0f);
    setup.freeplay_params->rating.upper_limit_hard = 5.0f;
    setup.freeplay_params->rating.challenge_abort_rating_difference = 10.0f;
    setup.freeplay_params->rating.weights.burning_objects = 20.0f;
    for (const bool challenge : {false, true}) {
        setup.challenge = challenge;
        Simulation sim(setup);
        const ObjectId crate = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate_1", {0, 0, 0}, 0, kNoPlayer});
        sim.tick();
        CHECK(!sim.freeplay_over());
        sim.execute(cmd::Ignite{crate, {}, 0.0f});
        sim.tick();
        CHECK(sim.freeplay_over() == challenge);
    }
}

TEST_CASE("sim freeplay: cleanup removes bodies nobody's units are near") {
    SimSetup setup = make_freeplay_setup(5, 0.0f, 0.0f);
    setup.freeplay_params->cleanup.wait_min = 2.0f;
    setup.freeplay_params->cleanup.wait_max = 2.0f;
    setup.freeplay_params->cleanup.killed_person_radius = 20.0f; // metres
    Simulation sim(setup);
    const auto body = [&](float x) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {x, 0, 0}, 0, kNoPlayer});
        sim.execute(cmd::InjurePerson{id, InjuryReason::Unknown});
        sim.execute(cmd::KillPerson{id});
        return id;
    };
    const ObjectId near = body(500.0f);
    const ObjectId far = body(9000.0f);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine.e4p", "engine_1", {0, 0, 0}, 0, kHostPlayer});
    for (int i = 0; i < 4 * setup.tick_rate; ++i) {
        sim.tick();
    }
    CHECK(sim.world().exists(near));
    CHECK(!sim.world().exists(far));
}

TEST_CASE("sim freeplay: a huge safety radius keeps the dead forever") {
    SimSetup setup = make_freeplay_setup(5, 0.0f, 0.0f);
    setup.freeplay_params->cleanup.wait_min = 1.0f;
    setup.freeplay_params->cleanup.wait_max = 1.0f;
    setup.freeplay_params->cleanup.killed_person_radius = 2000000000.0f;
    Simulation sim(setup);
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::KillPerson{id});
    for (int i = 0; i < 3 * setup.tick_rate; ++i) {
        sim.tick();
    }
    CHECK(sim.world().exists(id));
}

namespace {

// A free play with one heart attack, an ambulance, a paramedic team and a base to go home to.
SimSetup casualty_setup() {
    SimSetup setup = make_freeplay_setup(11);
    model::FreeplayEventDef heart;
    heart.name = "EFPEventHeartAttack";
    heart.enabled = true;
    heart.average_frequency = 2.0f;
    heart.worth = 4;
    setup.freeplay_params->events = {heart};
    setup.freeplay_params->injured_saved_reward = 100;
    setup.freeplay_params->event_scores["HeartAttack"] = 1000;
    setup.base = Vec3{2000, 0, 0};
    model::UnitPrototype rtw;
    rtw.type = 24;
    rtw.mover_class = model::MoverClass::Truck;
    rtw.passengers = 2;
    rtw.transports = 1;
    rtw.doors = {{{80, -50, 60}, model::DoorUse::Person, false}, {{-150, 0, 60}, model::DoorUse::Special, false}};
    setup.units["rtw.e4p"] = rtw;
    setup.vehicle_sizes["rtw.e4p"] = {300, 120};
    model::UnitPrototype team;
    team.person = model::PersonPrototype{};
    team.person->role = 2;
    team.person->squad_type = 3;
    team.person->paramedic_team = true;
    setup.units["paramedic.e4p"] = team;
    return setup;
}

// Ticks until the director has spawned the heart attack, then stops further events.
ObjectId wait_for_casualty(Simulation& sim) {
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) {
        sim.tick();
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0.0f});
    const ObjectId patient = sim.freeplay_events()[0].target;
    REQUIRE(sim.persons().find(patient));
    CHECK(sim.persons().find(patient)->injured);
    return patient;
}

} // namespace

TEST_CASE("sim freeplay: a casualty event ends when its patient is delivered") {
    auto setup = casualty_setup();
    setup.units["paramedicinjured.e4p"] = setup.units.at("paramedic.e4p");
    Simulation sim(setup);
    const ObjectId civilian = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 300, 0}, 0, kNoPlayer});
    const ObjectId rtw = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, -300, 0}, 0, kHostPlayer});
    const ObjectId team = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "paramedic.e4p", "team", {0, 0, 0}, 0, kHostPlayer});
    const std::int32_t money = sim.money();

    const ObjectId patient = wait_for_casualty(sim);
    CHECK(patient == civilian);

    // Treated and lying stable is not the end: the patient must leave the map.
    sim.execute(cmd::SetPersonValue{patient, PersonValue::Life, 1000.0f});
    sim.execute(cmd::Lift{team, patient, ActionInsert::NewList});
    sim.execute(cmd::EnterVehicle{team, rtw, ActionInsert::Append});
    for (int i = 0; i < 600; ++i) {
        sim.tick();
    }
    const Mover* v = sim.world().mover(rtw);
    REQUIRE(v);
    REQUIRE(std::find(v->transports.begin(), v->transports.end(), patient) != v->transports.end());
    CHECK(sim.freeplay_events().size() == 1);

    SUBCASE("the ambulance leaves the map") {
        sim.execute(cmd::ReturnToBase{rtw});
        for (int i = 0; i < 1200 && sim.world().exists(rtw); ++i) {
            sim.tick();
        }
        REQUIRE_FALSE(sim.world().exists(rtw));
    }
    SUBCASE("the team delivers the patient at an on-map hospital and gets back in") {
        sim.execute(cmd::LeaveVehicle{team});
        sim.execute(cmd::MoveTo{team, {0, 300, 0}, ActionInsert::Append});
        cmd::PushOrder deliver;
        deliver.object = team;
        deliver.kind = OrderKind::PutInBase;
        deliver.insert = ActionInsert::Append;
        sim.execute(deliver);
        sim.execute(cmd::Wait{team, 3});
        sim.execute(cmd::EnterVehicle{team, rtw, ActionInsert::Append});
        sim.tick();
        REQUIRE(sim.persons().find(team)->carrying == patient);
        REQUIRE(sim.world().mover(rtw)->transports.empty());
        REQUIRE(sim.world().prototype(sim.world().slot(team)) == "paramedicinjured.e4p");
        for (int i = 0; i < 600 && sim.world().exists(patient); ++i) sim.tick();
        REQUIRE_FALSE(sim.world().exists(patient));
        CHECK_FALSE(sim.world().mover(team)->vehicle);
        CHECK_FALSE(sim.persons().find(team)->carrying);
        CHECK_FALSE(sim.world().mover(team)->linked);
        CHECK(sim.world().prototype(sim.world().slot(team)) == "paramedic.e4p");
        for (int i = 0; i < 600 && !sim.world().mover(team)->vehicle; ++i) sim.tick();
        CHECK(sim.world().mover(team)->vehicle == rtw);
        CHECK(sim.world().mover(rtw)->transports.empty());
    }
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 4);
    CHECK(sim.money() == money + 100 + 1000); // InjuredSavedReward and ScoreHeartAttack
}

TEST_CASE("sim freeplay: a casualty event fails when its patient dies") {
    auto setup = casualty_setup();
    setup.freeplay_params->cleanup.wait_min = 2;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 300, 0}, 0, kNoPlayer});
    const std::int32_t money = sim.money();
    const ObjectId patient = wait_for_casualty(sim);
    sim.execute(cmd::KillPerson{patient, InjuryReason::Unknown});
    for (int i = 0; i < 30; ++i) sim.tick();
    CHECK(sim.world().exists(patient));
    CHECK(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_score() == 0);
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK_FALSE(sim.world().exists(patient));
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -4);
    CHECK(sim.money() == money - 1000);
}

TEST_CASE("sim freeplay: medical dispatch picks an existing patient and sets the initial life fraction") {
    struct Case {
        const char* type;
        float life;
        bool adult_only;
    };
    for (const auto& test : {Case{"EFPEventFall", 1200, false}, Case{"EFPEventShock", 1200, false},
                             Case{"EFPEventHeartAttack", 400, true}, Case{"EFPEventStroke", 400, true},
                             Case{"EFPEventFoodPoisoning", 800, false},
                             Case{"EFPEventCirculatoryCollapse", 800, true}}) {
        INFO(test.type);
        auto setup = make_freeplay_setup(21, 0, 100000);
        setup.freeplay_params->events.front().name = test.type;
        setup.units["child"].person.emplace().gender = 2;
        setup.units["adult"].person.emplace().gender = 1;
        Simulation sim(setup);
        const auto& w = sim.world();
        const auto before = w.next_id();
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(w.next_id() == before);
        const auto spawn = [&](const char* prototype) {
            const auto id = w.next_id();
            sim.execute(cmd::Spawn{ObjectKind::Person, prototype, "", {}, 0, kNoPlayer});
            sim.execute(cmd::SetPersonValue{id, PersonValue::MaxLife, 1600});
            sim.execute(cmd::SetPersonValue{id, PersonValue::InjuredLifeDrain, 0});
            return id;
        };
        const auto child = spawn("child");
        sim.tick();
        ObjectId patient = child;
        if (test.adult_only) {
            REQUIRE(sim.freeplay_events().empty());
            patient = spawn("adult");
            sim.tick();
            CHECK_FALSE(sim.persons().find(child)->injured);
        }
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == patient);
        CHECK(sim.persons().find(patient)->injured);
        CHECK(sim.persons().find(patient)->life == test.life);
    }
}

TEST_CASE("sim freeplay: a random fire picks one outdoor point and respects the no houses variant") {
    auto setup = make_freeplay_setup(11, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    auto& fires = setup.fire.prototypes.at("crate.e4p").children;
    auto kind = ObjectKind::House;
    bool starts = false;
    SUBCASE("indoor only") { fires.front().inside = true; }
    SUBCASE("not a vehicle fire") { kind = ObjectKind::Vehicle; }
    SUBCASE("houses excluded") { def.name = "EFPRandomFireNoHouses"; }
    SUBCASE("two outdoor points") {
        kind = ObjectKind::Object;
        def.name = "EFPRandomFireNoHouses";
        auto second = fires.front();
        second.id = 2;
        second.position.x = 800;
        fires.push_back(second);
        starts = true;
    }
    Simulation sim(setup);
    const auto target = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "crate.e4p", "", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.fire().is_burning(target) == starts);
    CHECK(sim.freeplay_events().size() == (starts ? 1 : 0));
    if (starts) CHECK_FALSE(sim.fire().is_completely_burning(target));
}

TEST_CASE("sim freeplay: cigarette needs an adult with fuel in drop range") {
    auto setup = make_freeplay_setup(17, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCigarette";
    def.supervisor_start = "custom";
    def.params["MaxDropDistance"] = "75";
    auto kind = ObjectKind::House;
    float distance = 70;
    int gender = 0;
    bool starts = false;
    SUBCASE("first point in the next cell") { distance = 128; }
    SUBCASE("same cell beyond the nominal radius") {
        distance = 127;
        starts = true;
    }
    SUBCASE("children do not start a fire") { gender = 2; }
    SUBCASE("houses excluded") { def.name = "EFPEventCigaretteNoHouses"; }
    SUBCASE("near a building") { starts = true; }
    SUBCASE("near a prop") {
        def.name = "EFPEventCigaretteNoHouses";
        kind = ObjectKind::Object;
        starts = true;
    }
    setup.units["walker"].person.emplace().gender = gender;
    Simulation sim(setup);
    const auto target = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "crate.e4p", "", {distance, 0, 0}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.fire().is_burning(target) == starts);
    REQUIRE(sim.freeplay_events().size() == (starts ? 1 : 0));
    if (starts) {
        CHECK(sim.freeplay_events().front().target == target);
        CHECK(sim.freeplay_events().front().key == "custom");
    }
}

TEST_CASE("sim freeplay: short circuits keep fire and resident rescue on the same call") {
    auto setup = make_freeplay_setup(42, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventShortCircuit";
    def.supervisor_start = "ID_SUPERV_EVENT03";
    bool burn = true, injury = true, treat_first = false;
    SUBCASE("neither") { burn = injury = false; }
    SUBCASE("fire only") { injury = false; }
    SUBCASE("patient only") { burn = false; }
    SUBCASE("extinguish first") {}
    SUBCASE("transport first") { treat_first = true; }
    def.params = {{"BurnHouse", burn ? "100" : "0"}, {"InjureInhousePersons", injury ? "100" : "0"}};
    setup.units["crate.e4p"].doors = {{{0, 0, 0}, model::DoorUse::None, true, {}, {}, 1}};
    Simulation sim(setup);
    const auto& w = sim.world();
    const auto house = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "crate.e4p", "home", {}, 0, kNoPlayer});
    const auto resident = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "resident", {500, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::SetPersonBehaviour{resident, cmd::BehaviourSetting::EnteredHouse,
                                        0, false, {}, house});
    REQUIRE(w.mover(resident)->house == house);
    for (int i = 0; i < 80 && sim.freeplay_events().empty(); ++i) sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.fire().is_burning(house) == burn);
    CHECK(sim.persons().find(resident)->injured == injury);
    if (!burn && !injury) {
        CHECK(sim.freeplay_events().empty());
        return;
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == house);
    const auto clip = !burn ? "ID_SUPERV_EVENT04" : injury ? "ID_SUPERV_EVENT05" : "ID_SUPERV_EVENT03";
    CHECK(sim.freeplay_events().front().key == clip);
    if (treat_first) {
        sim.execute(cmd::Remove{resident});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
    }
    if (burn) sim.execute(cmd::StopBurning{house, {}});
    sim.tick();
    if (injury && !treat_first) {
        CHECK(sim.freeplay_events().size() == 1);
        sim.execute(cmd::Remove{resident});
        sim.tick();
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
}

// Free play maps hold ready-made car accident scenes (ccar_<n> wrecks, ccard_<n> debris and
// props, ccarp_<n> people, BFERF's ccars_<n>); the engine hides them when free play starts.
TEST_CASE("sim freeplay: the car accident scenes of the map are hidden at the start") {
    model::Map map = test::flat_map();
    std::uint32_t next = 1;
    const auto place = [&](model::MapObjectKind kind, const char* name) {
        model::MapObject o;
        o.kind = kind;
        o.id = next++;
        o.name = name;
        o.position = {static_cast<float>(next) * 300.0f, 0, 0};
        map.objects.push_back(o);
        return ObjectId{o.id};
    };
    const ObjectId wreck = place(model::MapObjectKind::Vehicle, "ccar_42");
    const ObjectId glass = place(model::MapObjectKind::Object, "ccard_42");
    const ObjectId driver = place(model::MapObjectKind::Person, "ccarp_42");
    const ObjectId other = place(model::MapObjectKind::Vehicle, "CCARS_3");
    const ObjectId car = place(model::MapObjectKind::Vehicle, "traffic_car04");
    const ObjectId walker = place(model::MapObjectKind::Person, "Unnamed");
    const auto hidden = [](const Simulation& s, ObjectId id) {
        return (s.world().flags(s.world().slot(id)) & kHidden) != 0;
    };

    SimSetup setup;
    setup.freeplay = true;
    const Simulation freeplay(map, setup);
    CHECK(hidden(freeplay, wreck));
    CHECK(hidden(freeplay, glass));
    CHECK(hidden(freeplay, driver));
    CHECK(hidden(freeplay, other));
    CHECK_FALSE(hidden(freeplay, car));
    CHECK_FALSE(hidden(freeplay, walker));

    // A campaign map's mission decides itself (BFERF's tutorial hides "ccar" in its script).
    const Simulation campaign(map, SimSetup{});
    CHECK_FALSE(hidden(campaign, wreck));
    CHECK_FALSE(hidden(campaign, driver));
}

TEST_CASE("sim freeplay: a scripted wreck keeps its patient out of play until shown") {
    auto setup = make_freeplay_setup(11);
    setup.challenge = true;
    setup.freeplay_params->rating.challenge_abort_rating_difference = 10;
    setup.freeplay_params->rating.weights.injured_persons = 100;
    model::Map map = test::flat_map();
    const auto place = [&](model::MapObjectKind kind, const char* name, const char* link = "") {
        auto& o = map.objects.emplace_back();
        o.id = static_cast<std::uint32_t>(map.objects.size());
        o.kind = kind;
        o.name = name;
        o.linked_object = link;
        if (!o.linked_object.empty()) o.object_flags = 17;
        return ObjectId{o.id};
    };
    const auto wreck = place(model::MapObjectKind::Vehicle, "crash", "Driver");
    const auto patient = place(model::MapObjectKind::Person, "driver");
    const auto reserved = place(model::MapObjectKind::Person, "ccarp_01");
    const auto stale = place(model::MapObjectKind::Vehicle, "old", "ccarp_01");
    const auto director = place(model::MapObjectKind::Vehicle, "ccar_01", "ccarp_01");
    Simulation sim(map, setup);
    const auto& world = sim.world();
    REQUIRE(world.mover(wreck)->enclosed_person == patient);
    CHECK((sim.object_flags(wreck) & 17u) == 17u);
    CHECK_FALSE(world.mover(stale)->enclosed_person);
    CHECK_FALSE(world.mover(director)->enclosed_person);
    CHECK_FALSE(world.mover(reserved)->vehicle);

    sim.execute(cmd::InjurePerson{patient});
    sim.execute(cmd::SetHidden{wreck, true});
    const float life = sim.persons().find(patient)->life;
    for (int i = 0; i < setup.tick_rate; ++i) sim.tick();
    CHECK(sim.persons().find(patient)->life == life);
    CHECK_FALSE(sim.freeplay_over());

    sim.execute(cmd::SetHidden{wreck, false});
    for (int i = 0; i < setup.tick_rate; ++i) sim.tick();
    CHECK(sim.freeplay_over());
    CHECK(sim.persons().find(patient)->life < life);
    CHECK((world.flags(world.slot(patient)) & kHidden) != 0);
    sim.execute(cmd::RemoveEnclosedPerson{wreck});
    CHECK((world.flags(world.slot(patient)) & (kHidden | kInVehicle)) == 0);
}

TEST_CASE("sim freeplay: accident needs extraction, patient transport and every wreck recovered") {
    auto setup = casualty_setup();
    setup.base.reset();
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCarAccident";
    def.params["LifeDrain"] = "5";
    model::Map map = test::flat_map();
    const auto place = [&](model::MapObjectKind kind, const char* name) {
        auto& o = map.objects.emplace_back();
        o.id = static_cast<std::uint32_t>(map.objects.size());
        o.kind = kind;
        o.name = name;
        return ObjectId{o.id};
    };
    const auto wreck = place(model::MapObjectKind::Vehicle, "CCAR_01");
    map.objects.back().linked_object = "ccarp_01_A";
    map.objects.back().commands = {"CheckWreck"};
    map.objects.back().prototype = "wreck";
    const auto driver = place(model::MapObjectKind::Person, "ccarp_01_a");
    setup.person_traits = [](const model::MapObject&) {
        model::PersonTraits traits;
        traits.injured = true;
        traits.life = 980;
        return traits;
    };
    const auto second = place(model::MapObjectKind::Vehicle, "ccars_01");
    map.objects.back().object_flags = 16;
    const auto debris = place(model::MapObjectKind::Object, "ccard_01");
    const auto scenery = place(model::MapObjectKind::Vehicle, "ccard_01");
    const auto unrelated = place(model::MapObjectKind::Person, "ccarp_010");
    Simulation sim(map, setup);
    const auto hidden = [&](ObjectId id) { return (sim.world().flags(sim.world().slot(id)) & kHidden) != 0; };
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) sim.tick();
    };
    run(25);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == wreck);
    CHECK_FALSE(hidden(wreck));
    CHECK_FALSE(hidden(second));
    CHECK_FALSE(hidden(debris));
    CHECK_FALSE(hidden(scenery));
    CHECK(hidden(unrelated));
    CHECK(hidden(driver));
    CHECK(sim.world().mover(wreck)->enclosed_person == driver);
    CHECK((sim.object_flags(wreck) & 17u) == 17u);
    REQUIRE(sim.persons().find(driver));
    CHECK(sim.persons().find(driver)->injured);
    CHECK(sim.persons().find(driver)->life < 1000);

    const auto spawn = [&](ObjectKind kind, const char* proto, float x) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{kind, proto, "", {x, 0, 0}, 0, kHostPlayer});
        return id;
    };
    const auto ff = spawn(ObjectKind::Person, "", 2000);
    const auto tow = spawn(ObjectKind::Vehicle, "", 150);
    cmd::PushOrder load;
    load.kind = OrderKind::LoadUp;
    load.object = tow;
    load.target = wreck;
    sim.execute(load);
    sim.execute(cmd::SetEquipment{ff, model::kEquipShears});
    sim.execute(cmd::UseEquipment{ff, wreck, 0, {}, 0.1f});
    run(10);
    CHECK(hidden(driver)); // too far away
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    sim.execute(cmd::SetPosition{ff, {0, 100, 0}});
    sim.execute(cmd::UseEquipment{ff, wreck, 0, {}, 1.0f});
    run(10);
    CHECK(hidden(driver));
    run(15);
    REQUIRE_FALSE(hidden(driver));
    CHECK((sim.object_flags(wreck) & 17u) == 16u);
    CHECK_FALSE(sim.world().mover(driver)->vehicle);
    sim.execute(load);
    run(3);
    REQUIRE(sim.world().mover(wreck)->loaded_on == tow);
    sim.execute(cmd::ReturnToBase{tow});
    run(5);
    REQUIRE_FALSE(sim.world().exists(wreck));
    CHECK(sim.freeplay_events().size() == 1);

    const auto medic = spawn(ObjectKind::Person, "", 80);
    sim.execute(cmd::Heal{medic, driver});
    // Drain 5 continues throughout treatment, leaving a net gain of 5 after 3.5 s.
    for (int i = 0; i < 400 && !sim.persons().find(driver)->stable; ++i) sim.tick();
    CHECK(sim.persons().find(driver)->stable);
    const auto ambulance = spawn(ObjectKind::Vehicle, "rtw.e4p", -150);
    sim.execute(cmd::AddTransport{ambulance, driver});
    sim.execute(cmd::ReturnToBase{ambulance});
    run(5);
    CHECK_FALSE(sim.world().exists(driver));
    CHECK(sim.freeplay_events().size() == 1);
    CHECK(sim.world().exists(debris));
    sim.execute(cmd::SetEventFrequency{0});
    sim.execute(cmd::Remove{second});
    run(40);
    CHECK(hidden(debris)); // keep the map obstacle, disabled until the next call
    CHECK_FALSE(sim.world().exists(scenery));
    CHECK(sim.freeplay_events().empty());
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Complete);
    CHECK(sim.freeplay_score() == 4);

    const auto next = sim.world().find_by_name("ccar_01");
    const auto patient = sim.world().find_by_name("ccarp_01_a");
    REQUIRE(next);
    REQUIRE(patient);
    CHECK(next != wreck);
    CHECK(patient != driver);
    CHECK(hidden(next));
    CHECK(hidden(patient));
    CHECK(sim.persons().find(patient)->life == doctest::Approx(980));
    CHECK_FALSE(sim.persons().find(patient)->stable);
    CHECK(sim.world().find_command(sim.world().slot(next), "CheckWreck"));
    CHECK(sim.world().position(sim.world().slot(next)) == Vec3{});
    sim.execute(cmd::SetEventFrequency{1});
    run(30);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == next);
    CHECK(sim.freeplay_tasks().front().target == wreck);
    CHECK_FALSE(hidden(next));
    CHECK_FALSE(hidden(debris));
    CHECK_FALSE(hidden(sim.world().find_by_name("ccars_01")));
    CHECK(sim.world().mover(next)->enclosed_person == patient);
    CHECK(sim.persons().find(patient)->life < 980);
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    CHECK(std::any_of(snapshot.spawned.begin(), snapshot.spawned.end(), [&](const auto& item) {
        return item.id == next && item.prototype == "wreck" && item.vehicle;
    }));
    CHECK(sim.freeplay_score() == 4);
}

TEST_CASE("sim freeplay: accident respects safety radius and a lost patient fails after recovery") {
    auto setup = casualty_setup();
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCarAccident";
    def.params["SafetyRadius"] = "12";
    model::Map map = test::flat_map();
    auto& car = map.objects.emplace_back();
    car.id = 1;
    car.kind = model::MapObjectKind::Vehicle;
    car.name = "ccar_7";
    car.linked_object = "ccarp_77"; // bad link to a different scene
    car.object_flags = 17;
    auto& victim = map.objects.emplace_back();
    victim.id = 2;
    victim.kind = model::MapObjectKind::Person;
    victim.name = "ccard_7";
    auto& other = map.objects.emplace_back();
    other.id = 3;
    other.kind = model::MapObjectKind::Person;
    other.name = "ccarp_77";
    Simulation sim(map, setup);
    const auto unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", {}, 0, kHostPlayer});
    for (int i = 0; i < 30; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    sim.execute(cmd::SetPosition{unit, {2500, 0, 0}});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK((sim.object_flags(ObjectId{1}) & 1u) == 0);
    CHECK(sim.persons().find(ObjectId{2})->injured);
    CHECK_FALSE(sim.persons().find(ObjectId{3})->injured);
    sim.execute(cmd::KillPerson{ObjectId{2}});
    sim.tick();
    CHECK(sim.freeplay_events().size() == 1);
    sim.execute(cmd::Remove{ObjectId{1}});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);

    sim.execute(cmd::SetPosition{unit, {}});
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    sim.execute(cmd::SetPosition{unit, {2500, 0, 0}});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target != ObjectId{1});
    const auto next = sim.world().find_by_name("ccard_7");
    REQUIRE(next != ObjectId{2});
    REQUIRE(sim.persons().find(next));
    CHECK_FALSE(sim.persons().find(next)->dead);
    CHECK(sim.persons().find(next)->injured);
}

namespace {

SimSetup breakdown_setup() {
    auto setup = make_freeplay_setup(731);
    auto& fp = *setup.freeplay_params;
    auto& def = fp.events.front();
    def.name = "EFPEventCivilcarDefect";
    def.params["AverageTimeTillExplode"] = "4";
    def.supervisor_start = "ID_SUPERV_EVENT09";
    fp.event_scores["CivilcarDefect"] = 250;
    fp.cleanup.wait_min = fp.cleanup.wait_max = 0;
    fp.cleanup.delete_wreck_radius = 0;
    return setup;
}

} // namespace

TEST_CASE("sim freeplay: a breakdown stops traffic and needs extinguishing and a tow even after explosion") {
    auto setup = breakdown_setup();
    setup.traffic = true;
    setup.freeplay_params->initial_event_wait_duration = 1;
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "traffic";
    path.points = {{0, 0, 0}, {4000, 0, 0}};
    auto& spawn = map.entities.emplace_back();
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.reference = "traffic";
    spawn.points = {{0, 0, 0}};
    spawn.spawn.kind = 1;
    spawn.spawn.interval = 1;
    spawn.spawn.limit = 1;
    spawn.spawns = {{"crate.e4p", 1}};
    Simulation sim(map, setup);
    const auto parked = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "parking", {8000, 0, 0}, 0, kNoPlayer});
    const auto money = sim.money();
    for (int i = 0; i < 100 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    const auto car = sim.freeplay_events().front().target;
    const auto start = sim.time();
    REQUIRE(car != parked);
    REQUIRE(sim.world().mover(car));
    CHECK(sim.world().mover(car)->traffic);
    CHECK(sim.world().mover(car)->speed == 0);
    CHECK(sim.world().mover(car)->actions.empty());
    const auto at = sim.world().position(sim.world().slot(car));
    REQUIRE(sim.fire().is_burning(car));
    CHECK(sim.fire().is_smoking(car));
    CHECK((sim.object_flags(car) & 16u) == 0);
    int blasts = 0;
    for (int i = 0; i < 160; ++i) {
        sim.tick();
        if (sim.fire().exploded(car) && blasts == 0) {
            CHECK(sim.time() - start >= 2);
            CHECK(sim.time() - start <= 6 + sim.dt());
        }
        for (const auto& event : sim.events()) {
            const auto* blast = std::get_if<sim::event::Exploded>(&event);
            if (blast && blast->object == car) ++blasts;
        }
    }
    REQUIRE(sim.world().exists(car));
    CHECK(sim.world().position(sim.world().slot(car)) == at);
    CHECK(sim.fire().exploded(car));
    CHECK(blasts == 1);
    CHECK(sim.fire().energy(car) == 0);
    CHECK(sim.freeplay_score() == 0);

    const auto tow = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "tow", at + Vec3{200, 0, 0}, 0, kHostPlayer});
    cmd::PushOrder load;
    load.kind = OrderKind::LoadUp;
    load.object = tow;
    load.target = car;
    sim.execute(load);
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK_FALSE(sim.world().mover(car)->loaded_on);
    sim.execute(cmd::StopBurning{car, {}});
    for (int i = 0; i < 50; ++i) sim.tick();
    REQUIRE(sim.world().exists(car)); // normal burnt wreck cleanup must leave it here
    CHECK((sim.object_flags(car) & 16u) != 0);
    sim.execute(load);
    for (int i = 0; i < 4; ++i) sim.tick();
    REQUIRE(sim.world().mover(car)->loaded_on == tow);
    CHECK(sim.freeplay_events().size() == 1);
    sim.execute(cmd::Ignite{car, {}, 0});
    REQUIRE(sim.fire().is_burning(car));
    sim.execute(cmd::ReturnToBase{tow});
    sim.tick();
    CHECK(sim.world().exists(tow));
    CHECK(sim.world().exists(car));
    CHECK((sim.object_flags(car) & 16u) == 0);
    sim.execute(cmd::StopBurning{car, {}});
    sim.execute(cmd::ReturnToBase{tow});
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK_FALSE(sim.world().exists(car));
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Complete);
    CHECK(sim.freeplay_score() == 120);
    CHECK(sim.money() == money + 250);
}

TEST_CASE("sim freeplay: cooling a breakdown disarms its timer and deletion does not pay for towing") {
    Simulation sim(breakdown_setup());
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "", {300, 0, 0}, 0, kNoPlayer});
    const auto ff = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "crew", {}, 0, kHostPlayer});
    const auto money = sim.money();
    for (int i = 0; i < 30 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.fire().is_burning(car));
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::CoolAction{ff, car, Agent::WaterSpray, ExtinguishMode::Hand, 100, ActionInsert::NewList});
    for (int i = 0; i < 160; ++i) sim.tick();
    CHECK_FALSE(sim.fire().is_burning(car));
    CHECK_FALSE(sim.fire().exploded(car));
    CHECK((sim.object_flags(car) & 16u) != 0);
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::Remove{car});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
    CHECK(sim.freeplay_score() == 0);
    CHECK(sim.money() == money);
}

TEST_CASE("sim freeplay: a breakdown skips hidden, reserved and player vehicles") {
    Simulation sim(breakdown_setup());
    const auto hidden = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "", {}, 0, kNoPlayer});
    sim.execute(cmd::SetHidden{hidden, true});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "FCM_4_3_1", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "", {}, 0, kHostPlayer});
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.fire().num_burning_objects() == 0);
}

TEST_CASE("sim freeplay: OnExplode veto consumes the breakdown timer and still allows recovery") {
    Simulation sim(breakdown_setup());
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "", {}, 0, kNoPlayer});
    sim.set_mission_handler([&](const MissionCall& call) {
        CHECK(call.kind == MissionCall::Kind::Explode);
        CHECK(call.object == car);
        CHECK_FALSE(sim.fire().exploded(car));
        return 1;
    });
    for (int i = 0; i < 160; ++i) {
        sim.tick();
        for (const auto& event : sim.events()) CHECK_FALSE(std::holds_alternative<event::Exploded>(event));
    }
    CHECK(sim.mission_calls_made(MissionCall::Kind::Explode) == 1);
    CHECK_FALSE(sim.fire().exploded(car));
    CHECK(sim.fire().is_burning(car));
    CHECK(sim.freeplay_events().size() == 1);
    sim.execute(cmd::StopBurning{car, {}});
    sim.tick();
    CHECK((sim.object_flags(car) & 16u) != 0);
}

TEST_CASE("sim freeplay: a relocated prop burns at the incident and a smoking marker gives no heat") {
    Simulation sim(make_freeplay_setup(1, 0, 0));
    const auto crate = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "prop", {}, 0, kNoPlayer});
    const auto marker = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "marker", {}, 0, kNoPlayer});
    sim.execute(cmd::SetPosition{crate, {12000, 0, 0}});
    sim.execute(cmd::Ignite{crate, {}, 0});
    const auto child = sim.fire().fire(sim.fire().fire_child(crate, std::size_t{0}));
    REQUIRE(child);
    CHECK(child->position.x == 12000);
    Snapshot snap;
    for (const float value : {1.f, 0.f, 1.f}) {
        sim.execute(cmd::SetFireValue{marker, {}, FireValue::Smoking, value});
        sim.tick();
        sim.write_snapshot(snap);
        REQUIRE(snap.find(marker));
        CHECK(bool(snap.find(marker)->flags & kSmoking) == (value > 0));
        CHECK_FALSE(sim.fire().is_burning(marker));
    }
}

namespace {
void run_rescue(Simulation& sim, float seconds) {
    for (int i = 0; i < static_cast<int>(std::lround(seconds / sim.dt())); ++i) sim.tick();
}

model::Map riverside() {
    auto map = test::flat_map();
    test::set_area(map, 0, 120, 255, 135, 253);
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "Drowning02";
    path.points = {{0, 600, 0}, {0, 200, 0}};
    return map;
}

model::Map upper_window() {
    auto map = test::flat_map();
    auto& house = map.objects.emplace_back();
    house.id = 1;
    house.name = "home";
    house.prototype = "house";
    house.kind = model::MapObjectKind::OpenHouse;
    house.bounds = {{-200, -200, 0}, {200, 200, 15}};
    auto& marker = map.objects.emplace_back();
    marker.id = 2;
    marker.name = "Person_Suicide_Window";
    marker.prototype = "marker";
    marker.kind = model::MapObjectKind::Person;
    marker.position = {190, 0, 300};
    return map;
}

SimSetup window_setup() {
    auto setup = make_freeplay_setup(9, 0, 100000);
    auto& fp = *setup.freeplay_params;
    auto& def = fp.events.front();
    def.name = "EFPEventSuicideWindow";
    def.params = {{"WaitingTime", "10"}, {"WaitingTimeIncrease", "5"}, {"ChanceChangeMind", "100"}};
    fp.cleanup.wait_min = 2;
    fp.event_scores["SuicideWindow"] = 80;
    setup.units["house"].doors = {{{200, 0, 0}, model::DoorUse::None, true, {}, {}, 1}};
    setup.units["house"].jumppad_target = Vec3{500, 0, 0};
    setup.units["visitor"].person.emplace();
    setup.compat.lists["window_civilians"] = {"unavailable", "visitor"};
    setup.compat.deployed_jumppad = "cushion";
    return setup;
}
} // namespace

TEST_CASE("sim freeplay: water rescue needs an eligible walker, finite approach and water beyond it") {
    auto setup = make_freeplay_setup(4, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventSuicideDrowning";
    auto map = riverside();
    auto& path = map.entities.front();
    Vec3 at{50, 600, 0};
    bool starts = false;
    bool pedestrian = true;
    SUBCASE("no artificial victim") { pedestrian = false; }
    SUBCASE("an unrelated path") { path.name = "river"; }
    SUBCASE("no water") { map.cell_grid.clear(); }
    SUBCASE("a single node") { path.points.resize(1); }
    SUBCASE("a zero length final leg") { path.points.push_back(path.points.back()); }
    SUBCASE("a loop never reaches a final node") { path.path_mode = 2; }
    SUBCASE("outside the default 50 units") { at.x = 51; }
    SUBCASE("exactly on the boundary") { starts = true; }
    SUBCASE("a mod increases MaxDistance in metres") {
        def.params["MaxDistance"] = "2";
        at.x = 100;
        starts = true;
    }
    Simulation sim(map, setup);
    const auto person = sim.world().next_id();
    if (pedestrian) sim.execute(cmd::Spawn{ObjectKind::Person, "", "", at, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    if (!pedestrian) {
        CHECK_FALSE(sim.world().exists(person));
        return;
    }
    const auto* mover = sim.world().mover(person);
    REQUIRE(mover);
    CHECK(mover->actions.empty() == !starts);
    if (!starts) return;
    CHECK(mover->actions.front().type == Action::Type::FollowPath);
    sim.execute(cmd::SetEventFrequency{0});
    sim.execute(cmd::Wait{person, 10, ActionInsert::NewList});
    run_rescue(sim, 6);
    CHECK(sim.freeplay_tasks().empty());
    REQUIRE_FALSE(mover->actions.empty());
    CHECK(mover->actions.front().type == Action::Type::Wait);
}

TEST_CASE("sim freeplay: water rescue starts at the bank and stays open through pickup") {
    auto setup = casualty_setup();
    auto& fp = *setup.freeplay_params;
    fp.events.front().name = "EFPEventSuicideDrowning";
    fp.events.front().average_frequency = 100000;
    fp.initial_event_wait_duration = 0;
    fp.cleanup.wait_min = 2;
    fp.event_scores["SuicideDrowning"] = 70;
    Simulation sim(riverside(), setup);
    const auto& w = sim.world();
    const auto person = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {0, 600, 0}, 0, kNoPlayer});
    sim.tick();
    REQUIRE_FALSE(w.mover(person)->actions.empty());
    sim.execute(cmd::SetEventFrequency{0});
    run_rescue(sim, 1);
    CHECK(sim.freeplay_tasks().empty());
    const auto in_jump = [&] {
        return std::ranges::any_of(w.mover(person)->actions, [](const auto& a) {
            return a.type == Action::Type::Order && static_cast<OrderKind>(a.mode) == OrderKind::Jump;
        });
    };
    for (int i = 0; i < 160 && !in_jump(); ++i)
        sim.tick();
    REQUIRE(in_jump());
    CHECK(sim.freeplay_events().empty()); // the call waits for the splashdown
    CHECK_FALSE(sim.persons().find(person)->drowning());
    SUBCASE("cancelling the jump cannot leave a permanent rescue on dry land") {
        sim.execute(cmd::ClearActions{person});
        run_rescue(sim, 2);
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.freeplay_score() == 0);
        CHECK_FALSE(sim.persons().find(person)->drowning());
        return;
    }
    for (int i = 0; i < 160 && sim.freeplay_events().empty(); ++i)
        sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == person);
    // Announced from where the person landed, 200 units beyond the bank at y = 200.
    CHECK(sim.freeplay_events().front().position.y == doctest::Approx(0));
    run_rescue(sim, 1);
    REQUIRE(sim.persons().find(person)->drowning());
    CHECK(sim.persons().find(person)->injured);
    CHECK(sim.persons().find(person)->reason == InjuryReason::Drown);
    const auto life = sim.persons().find(person)->life;
    run_rescue(sim, 1);
    CHECK(sim.persons().find(person)->life < life);
    CHECK(sim.inside_water(person));
    CHECK(w.position(w.slot(person)).y == doctest::Approx(0));
    SUBCASE("a death fails once after the cleanup delay") {
        sim.execute(cmd::KillPerson{person, InjuryReason::Drown});
        run_rescue(sim, 1);
        CHECK(sim.freeplay_events().size() == 1);
        run_rescue(sim, 2);
        CHECK_FALSE(w.exists(person));
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -4);
        CHECK(sim.money() == -70);
    }
    SUBCASE("the team takes the survivor to hospital") {
        const auto team = w.next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "paramedic.e4p", "", {0, 100, 0}, 0, kHostPlayer});
        sim.execute(cmd::Lift{team, person});
        run_rescue(sim, 4);
        REQUIRE(sim.persons().find(person)->carried_by == team);
        CHECK(sim.persons().find(person)->life < life);
        CHECK_FALSE(sim.persons().find(person)->drowning());
        CHECK(sim.persons().find(person)->injured);
        CHECK(sim.freeplay_events().size() == 1);
        sim.execute(cmd::SetPersonValue{person, PersonValue::Life, 1000});
        cmd::PushOrder deliver;
        deliver.object = team;
        deliver.kind = OrderKind::PutInBase;
        sim.execute(deliver);
        run_rescue(sim, 3);
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == 4);
        CHECK(sim.money() == 170);
    }
}

TEST_CASE("sim freeplay: window rescue negotiates at the marked house and extends a refusal") {
    auto setup = window_setup();
    auto map = upper_window();
    auto& def = setup.freeplay_params->events.front();
    enum class Outcome { Missing, Accept, Refuse, Interrupt, WrongHouse };
    auto outcome = Outcome::Accept;
    SUBCASE("an ordinary resident cannot be used") {
        map.objects.back().name = "resident";
        map.objects.back().position = {};
        outcome = Outcome::Missing;
    }
    SUBCASE("success idles for ten seconds before removal") {}
    SUBCASE("refusal buys five extra seconds") {
        def.params["ChanceChangeMind"] = "0";
        outcome = Outcome::Refuse;
    }
    SUBCASE("aborting the negotiation gives no extra time") { outcome = Outcome::Interrupt; }
    SUBCASE("speaking to a different house has no effect") { outcome = Outcome::WrongHouse; }
    Simulation sim(map, setup);
    const auto& w = sim.world();
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    if (outcome == Outcome::Missing) {
        CHECK(sim.freeplay_events().empty());
        return;
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto person = sim.freeplay_events().front().target;
    const auto home = w.find_by_name("home");
    REQUIRE(home);
    REQUIRE(w.mover(person)->house == home);
    CHECK(w.prototype(w.slot(person)) == "visitor");
    CHECK(w.anim_state(person).animation == "panic");
    CHECK((sim.object_flags(home) & 1024) != 0);
    const auto officer = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {300, 300, 0}, 0, kHostPlayer});
    cmd::PushOrder talk;
    talk.object = officer;
    talk.kind = OrderKind::Negotiate;
    talk.target = home;
    if (outcome == Outcome::WrongHouse) {
        talk.target = w.next_id();
        sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "house", "", {470, 300, 0}, 0, kNoPlayer});
    }
    sim.execute(talk);
    run_rescue(sim, 4);
    if (outcome == Outcome::Interrupt) sim.execute(cmd::ClearActions{officer});
    run_rescue(sim, 5);
    REQUIRE(w.exists(person));
    CHECK(sim.freeplay_tasks().size() == 1);
    if (outcome == Outcome::Accept) {
        CHECK(w.anim_state(person).animation == "idle");
        run_rescue(sim, 5);
        CHECK(sim.freeplay_events().size() == 1);
        run_rescue(sim, 2);
        CHECK(sim.freeplay_score() == 120);
        CHECK(sim.money() == 80);
    } else {
        if (outcome == Outcome::Refuse) {
            run_rescue(sim, 5);
            REQUIRE(w.exists(person));
            CHECK_FALSE(sim.persons().find(person)->dead);
        }
        run_rescue(sim, 1.5f);
        REQUIRE(w.exists(person));
        CHECK(sim.persons().find(person)->dead);
        CHECK_FALSE(w.mover(person)->house);
        CHECK(w.position(w.slot(person)).x == doctest::Approx(340));
        run_rescue(sim, 2);
        CHECK(sim.freeplay_score() == -120);
        CHECK(sim.money() == -80);
    }
    CHECK_FALSE(w.exists(person));
    CHECK((sim.object_flags(home) & 1024) == 0);
    CHECK(sim.freeplay_events().empty());
}

TEST_CASE("sim freeplay: window rescue waits for a civilian to be released outside") {
    auto setup = window_setup();
    setup.freeplay_params->events.front().params["WaitingTime"] = "2";
    Simulation sim(upper_window(), setup);
    const auto& w = sim.world();
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto person = sim.freeplay_events().front().target;
    SUBCASE("a wait defers expiry until the civilian is idle") {
        sim.execute(cmd::Wait{person, 3, ActionInsert::NewList});
        run_rescue(sim, 2.5f);
        REQUIRE(sim.persons().find(person));
        CHECK_FALSE(sim.persons().find(person)->dead);
        run_rescue(sim, 0.6f);
        REQUIRE(sim.persons().find(person));
        CHECK(sim.persons().find(person)->dead);
        run_rescue(sim, setup.freeplay_params->cleanup.wait_min + 1);
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -120);
        return;
    }
    SUBCASE("the rescuer links the civilian before time expires") {}
    const auto rescuer = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "rescuer", "", {220, 0, 300}, 0, kHostPlayer});
    sim.execute(cmd::Arrest{rescuer, person, true});
    run_rescue(sim, 3);
    REQUIRE(sim.persons().find(person)->led_by == rescuer);
    CHECK_FALSE(w.mover(person)->house);
    CHECK(sim.freeplay_events().size() == 1);
    sim.execute(cmd::Release{rescuer});
    run_rescue(sim, 2);
    CHECK_FALSE(sim.persons().find(person)->led_by);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
    CHECK(sim.persons().find(person)->behaviour == 0);
}

TEST_CASE("sim freeplay: window rescue waits for pad inflation and landing past the deadline") {
    auto setup = window_setup();
    setup.freeplay_params->events.front().params["WaitingTime"] = "2";
    setup.jump_pad.put_down = 0.5;
    setup.jump_pad.inflate = 3;
    Simulation sim(upper_window(), setup);
    const auto& w = sim.world();
    const auto home = w.find_by_name("home");
    sim.execute(cmd::SetObjectFlags{home, sim.object_flags(home) | 1024});
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto person = sim.freeplay_events().front().target;
    const auto firefighter = w.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "rescuer", "", {500, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::SetEquipment{firefighter, model::kEquipJumppad});
    sim.execute(cmd::UseEquipment{firefighter, home, 0, {}, 1});
    run_rescue(sim, 1);
    REQUIRE(sim.house_jumppad(home));
    sim.execute(cmd::SetPosition{firefighter, {1000, 0, 0}});
    run_rescue(sim, 2);
    CHECK_FALSE(sim.persons().find(person)->dead);
    CHECK(w.mover(person)->house == home);
    for (int i = 0; i < 50 && w.mover(person)->house; ++i) sim.tick();
    CHECK_FALSE(w.mover(person)->house);
    CHECK(sim.freeplay_events().size() == 1);
    run_rescue(sim, 2);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
    CHECK((sim.object_flags(home) & 1024) != 0);
    CHECK(w.position(w.slot(person)).x == doctest::Approx(500));
    CHECK(sim.persons().find(person)->behaviour == 0);
}

TEST_CASE("sim freeplay: railway rescue starts on path arrival and responds to negotiation") {
    auto setup = make_freeplay_setup(48);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventSuicideTrack";
    def.average_frequency = 100000;
    def.params["ChanceChangeMind"] = "100";
    auto map = test::flat_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "Path_Suicide_Track_02";
    path.points = {{0, 0, 0}, {300, 0, 0}};
    auto& rail = map.entities.emplace_back();
    rail.kind = model::MapEntityKind::Path;
    rail.name = "rail";
    rail.points = {{-1000, 0, 0}, {1500, 0, 0}};

    enum class Outcome { ChangeMind, Refuse, Interrupt, Train, Finish };
    auto outcome = Outcome::ChangeMind;
    SUBCASE("a successful negotiation sends the person back along the approach") {}
    SUBCASE("refusal leaves the task open") {
        def.params["ChanceChangeMind"] = "0";
        outcome = Outcome::Refuse;
    }
    SUBCASE("an interrupted walk never announces the scene") { outcome = Outcome::Interrupt; }
    SUBCASE("a moving train reaches the person") { outcome = Outcome::Train; }
    SUBCASE("a script closes the call") { outcome = Outcome::Finish; }
    Simulation sim(map, setup);
    const auto person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "pedestrian", {0, 51, 0}, 0, kNoPlayer});
    const auto officer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "profiler", {0, 0, 0}, 0, kHostPlayer});
    sim.tick();
    CHECK(sim.world().mover(person)->actions.empty());
    CHECK(sim.world().mover(officer)->actions.empty());
    sim.execute(cmd::SetPosition{person, {0, 50, 0}});
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE_FALSE(sim.world().mover(person)->actions.empty());
    CHECK(sim.world().mover(person)->actions.front().type == Action::Type::FollowPath);
    CHECK(sim.freeplay_tasks().empty());
    if (outcome == Outcome::Interrupt) {
        sim.execute(cmd::Wait{person, 10, ActionInsert::NewList});
        for (int i = 0; i < 100; ++i) sim.tick();
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.persons().find(person)->role == PersonRole::Civilian);
        REQUIRE_FALSE(sim.world().mover(person)->actions.empty());
        CHECK(sim.world().mover(person)->actions.front().type == Action::Type::Wait);
        return;
    }
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto call = sim.freeplay_events().front();
    CHECK(call.target == person);
    CHECK(call.position.x == doctest::Approx(300).epsilon(.05));
    CHECK(sim.persons().find(person)->role == PersonRole::Gangster);
    CHECK_FALSE(sim.persons().find(person)->injured);
    CHECK(sim.animation_name(sim.world().mover(person)->animation) == "layingwounded03");
    if (outcome == Outcome::Train) {
        const auto engine = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "engine", {-1000, 0, 0}, 0, kNoPlayer});
        sim.execute(cmd::SetMoverClass{engine, static_cast<std::uint8_t>(MoverClass::TrackVehicle)});
        sim.execute(cmd::SetObjectPath{engine, "rail", {500, cmd::PathDirection::Forward}});
        for (int i = 0; i < 90 && !sim.freeplay_events().empty(); ++i) sim.tick();
        CHECK(sim.persons().find(person)->dead);
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
        return;
    }
    if (outcome == Outcome::Finish) {
        sim.execute(cmd::FinishFreeplayEvent{call.id, true, 10});
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.persons().find(person)->role == PersonRole::Civilian);
        CHECK(sim.world().mover(person)->animation == 0);
        CHECK(sim.freeplay_score() == 10);
        return;
    }
    sim.execute(cmd::SetPosition{officer, {300, 100, 0}});
    cmd::PushOrder talk;
    talk.kind = OrderKind::Negotiate;
    talk.object = officer;
    talk.target = person;
    sim.execute(talk);
    for (int i = 0; i < 200 && !sim.world().mover(officer)->actions.empty(); ++i) sim.tick();
    REQUIRE(sim.world().mover(officer)->actions.empty());
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK_FALSE(sim.freeplay_events().empty());
    for (int i = 0; i < 20; ++i) sim.tick();
    if (outcome == Outcome::Refuse) {
        CHECK_FALSE(sim.freeplay_events().empty());
        CHECK(sim.persons().find(person)->role == PersonRole::Gangster);
        CHECK(sim.freeplay_score() == 0);
        return;
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == def.worth);
    CHECK(sim.persons().find(person)->role == PersonRole::Civilian);
    CHECK(sim.world().mover(person)->animation == 0);
    for (int i = 0; i < 100; ++i) sim.tick();
    CHECK(sim.world().position(sim.world().slot(person)).x < 20);
}

TEST_CASE("sim freeplay: a pickpocket must reach a second civilian before the call") {
    auto setup = make_freeplay_setup(42);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPPickpocketing";
    def.params = {{"Armed", "0"}, {"MaxDistance", "10"}};
    def.average_frequency = 100000;
    Simulation sim(setup);
    const auto first = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "first", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.world().size() == 1);
    const auto second = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "second", {501, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "owned", {}, 0, kHostPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.world().mover(first)->actions.empty());
    CHECK(sim.world().mover(second)->actions.empty());
    sim.execute(cmd::SetPosition{second, {500, 0, 0}});
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    const auto id = sim.world().mover(first)->actions.empty() ? second : first;
    const auto victim = id == first ? second : first;
    REQUIRE_FALSE(sim.world().mover(id)->actions.empty());
    CHECK(sim.persons().find(id)->role == PersonRole::Civilian);
    sim.execute(cmd::SetEventFrequency{0});
    SUBCASE("another order interrupts the theft without being replaced") {
        sim.execute(cmd::Wait{id, 10, ActionInsert::NewList});
        sim.tick();
        CHECK(sim.freeplay_tasks().empty());
        REQUIRE_FALSE(sim.world().mover(id)->actions.empty());
        CHECK(sim.world().mover(id)->actions.front().type == Action::Type::Wait);
        return;
    }
    SUBCASE("a lost victim cancels without score or announcement") {
        sim.execute(cmd::Remove{victim});
        for (int i = 0; i < 80; ++i) sim.tick();
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.freeplay_score() == 0);
        CHECK(sim.persons().find(id)->role == PersonRole::Civilian);
        CHECK(sim.world().mover(id)->actions.empty());
        return;
    }
    SUBCASE("theft and flight") {}
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == id);
    CHECK(sim.world().mover(id)->equipment == model::kEquipNone);
    CHECK(sim.persons().find(id)->behaviour == static_cast<int>(GangsterBehaviour::CivilUnarmed));
    CHECK(distance_xy(sim.freeplay_events().front().position, sim.world().position(sim.world().slot(victim))) < 80);
    const auto* witness = sim.world().mover(victim);
    REQUIRE_FALSE(witness->actions.empty());
    CHECK(witness->actions.front().type == Action::Type::SwitchAnim);
    CHECK(sim.animation_name(witness->actions.front().path) == "demonstrate");
    CHECK(witness->actions.front().value == doctest::Approx(20));
    const auto start = sim.world().position(sim.world().slot(id));
    for (int i = 0; i < 40; ++i) sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(id));
    CHECK((snap.find(id)->flags & kFleeingSuspect) != 0);
    CHECK(distance_xy(snap.find(id)->position, start) > 10);
    sim.execute(cmd::KillPerson{id});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -def.worth);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: armed pickpocket takes the nearest escape segment") {
    auto setup = make_freeplay_setup(47);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPPickpocketing";
    def.params["Armed"] = "100";
    auto map = test::flat_map();
    for (const auto& name : {"carescapepath", "escapepath1", "EscapePath2"}) {
        auto& e = map.entities.emplace_back();
        e.kind = model::MapEntityKind::Path;
        e.name = name;
        e.points = {{0, 150, 0}, {100, 150, 0}};
    }
    map.entities[0].points = {{0, 0, 0}, {1000, 0, 0}};
    map.entities[2].points = {{-1500, 40, 0}, {1500, 40, 0}};
    Simulation sim(map, setup);
    for (float x : {0.f, 30.f})
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "guest", {x, 0, 0}, 0, kNoPlayer});
    for (int i = 0; i < 50 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    const auto suspect = sim.freeplay_events().front().target;
    CHECK(sim.persons().find(suspect)->behaviour == static_cast<int>(GangsterBehaviour::AttackSquad));
    CHECK(sim.persons().find(suspect)->escape_path == "EscapePath2");
    const auto* m = sim.world().mover(suspect);
    CHECK(m->equipment == model::kEquipPistol);
    REQUIRE_FALSE(m->actions.empty());
    CHECK(m->actions.front().type == Action::Type::FollowPath);
    CHECK(m->actions.front().path == 2);
    sim.execute(cmd::SetEventFrequency{0});
    const auto officer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", {}, 0, kHostPlayer});
    sim.execute(cmd::Arrest{officer, suspect, false, ActionInsert::NewList});
    for (int i = 0; i < 120 && !sim.freeplay_events().empty(); ++i) sim.tick();
    CHECK(sim.persons().find(suspect)->arrested);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == def.worth);
}

TEST_CASE("sim freeplay: a pickpocket who leaves the map is a failed call") {
    auto setup = make_freeplay_setup(47);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPPickpocketing";
    auto map = test::flat_map();
    auto& e = map.entities.emplace_back();
    e.kind = model::MapEntityKind::Path;
    e.name = "escapepath";
    e.points = {{-1500, 40, 0}, {1500, 40, 0}};
    Simulation sim(map, setup);
    for (float x : {0.f, 30.f})
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "guest", {x, 0, 0}, 0, kNoPlayer});
    for (int i = 0; i < 50 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    sim.execute(cmd::Remove{sim.freeplay_events().front().target});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: shoplifting needs a shop, two occupants and a pedestrian escape path") {
    auto setup = make_freeplay_setup(44);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventShopLifting";
    def.params = {{"IsArmed", "100"}, {"VictimWaitTime", "2"}, {"VictimMoveDistance", "4"},
                  {"VictimWaveTime", "3"}};
    model::UnitDoor door;
    door.id = 1;
    door.entrance = true;
    setup.units["store"].doors.push_back(door);
    auto map = test::flat_map();
    auto& e = map.entities.emplace_back();
    e.kind = model::MapEntityKind::Path;
    e.name = "escapepath03";
    e.points = {{400, 0, 0}, {1700, 0, 0}};
    bool valid = true, both_inside = true;
    std::string name = "shop";
    SUBCASE("a shop-like name is not a shop") {
        name = "workshop";
        valid = false;
    }
    SUBCASE("a vehicle escape path is not a pedestrian path") {
        e.name = "carescapepath";
        valid = false;
    }
    SUBCASE("a shopper outdoors cannot be the second occupant") { valid = both_inside = false; }
    SUBCASE("the witness comes out, waves and returns") {}
    Simulation sim(map, setup);
    const auto shop = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::OpenHouse, "store", name, {}, 0, kNoPlayer});
    std::vector<ObjectId> people;
    for (float x : {-60.f, -90.f}) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "guest", {x, 0, 0}, 0, kNoPlayer});
        if (both_inside || people.empty()) {
            sim.execute(cmd::SetPersonBehaviour{id, cmd::BehaviourSetting::EnteredHouse,
                                                0, false, {}, shop});
        }
        people.push_back(id);
    }
    sim.tick();
    if (!valid) {
        CHECK(sim.freeplay_events().empty());
        for (const auto id : people) CHECK(sim.persons().find(id)->role == PersonRole::Civilian);
        return;
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    const auto suspect = sim.freeplay_events().front().target;
    const auto victim = people[0] == suspect ? people[1] : people[0];
    const auto original = sim.world().position(sim.world().slot(victim));
    CHECK(sim.freeplay_events().front().position == original);
    CHECK(sim.persons().find(suspect)->behaviour == static_cast<int>(GangsterBehaviour::CivilArmed));
    for (int i = 0; i < 120 && sim.world().mover(suspect)->house; ++i) sim.tick();
    CHECK_FALSE(sim.world().mover(suspect)->house);
    CHECK(sim.persons().find(suspect)->fleeing);
    CHECK(sim.world().mover(victim)->house == shop);
    const auto* m = sim.world().mover(victim);
    for (int i = 0; i < 300 && !m->actions.empty() && m->actions.front().type != Action::Type::SwitchAnim; ++i)
        sim.tick();
    REQUIRE_FALSE(m->actions.empty());
    CHECK(sim.animation_name(m->actions.front().path) == "wavehelp");
    CHECK(m->actions.front().value == doctest::Approx(3));
    CHECK(sim.world().position(m->slot).x == doctest::Approx(200).epsilon(0.1));
    for (int i = 0; i < 400 && !m->actions.empty(); ++i) sim.tick();
    CHECK(m->house == shop);
    CHECK(distance_xy(sim.world().position(m->slot), original) < 20);
}

TEST_CASE("sim freeplay: explosions require a single matching fire child and use the marker position") {
    auto setup = make_freeplay_setup(19, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPGasExplosion";
    def.supervisor_start = "ID_SUPERV_EVENT32";
    model::FireMaterials materials = *setup.fire.materials;
    setup.fire.materials = &materials;
    for (const auto* name : {"GasExplosion", "BombExplosion"}) {
        auto mat = materials.materials.front();
        mat.name = name;
        materials.materials.push_back(mat);
        auto proto = setup.fire.prototypes.at("crate.e4p");
        proto.children.front().material = name;
        const std::string key = name[0] == 'G' ? "gas" : "bomb";
        setup.fire.prototypes[key] = proto;
        proto.children.push_back(proto.children.front());
        proto.children.back().id = 2;
        setup.fire.prototypes[key + "pair"] = proto;
    }
    bool gas = true;
    SUBCASE("gas") {}
    SUBCASE("bomb") {
        gas = false;
        def.name = "EFPBombExplosion";
        def.supervisor_start = "ID_SUPERV_EVENT41";
    }
    const std::string marker = gas ? "gas" : "bomb";
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, gas ? "bomb" : "gas", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, marker + "pair", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::House, marker, "", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    const auto id = sim.world().next_id();
    const Vec3 at{400, 50, 0};
    sim.execute(cmd::Spawn{ObjectKind::Object, marker, "", at, 0, kNoPlayer});
    const auto fire = sim.fire().fire_child(id, std::size_t{0});
    REQUIRE(sim.fire().fire(fire).has_value());
    sim.execute(cmd::SetFireValue{id, fire, FireValue::Active, 0});
    const auto sound = sim.next_sound_id();
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == id);
    CHECK(sim.fire().is_burning(id));
    const auto* sample = sim.find_sound(sound);
    REQUIRE(sample);
    CHECK(sample->positional);
    CHECK(sample->position == at);
    const auto first = gas ? "explosion05.wav" : "explosion03.wav";
    const auto second = gas ? "explosion06.wav" : "explosion04.wav";
    CHECK((sample->path.ends_with(first) || sample->path.ends_with(second)));
    sim.execute(cmd::StopBurning{id, {}});
    sim.tick();
    CHECK(sim.freeplay_score() == 120);
}

TEST_CASE("sim freeplay: hail needs heavy rain and stages damage independently of patient rescue") {
    auto setup = make_freeplay_setup(23, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPHail";
    def.supervisor_start = "ID_SUPERV_EVENT_D02";
    def.params = {{"MinVictims", "1"}, {"MaxVictims", "2"},
                  {"MinDamagedVehicles", "2"}, {"MaxDamagedVehicles", "3"}};
    model::FreeplayWeather rain;
    rain.name = "rain";
    rain.rain = 0.5f;
    rain.min_seconds = rain.max_seconds = 60;
    setup.freeplay_params->climate = {rain};
    SUBCASE("light rain") {
        setup.freeplay_params->climate.front().rain = 0.49f;
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
        const auto sound = sim.next_sound_id();
        for (int i = 0; i < 250; ++i) sim.tick();
        CHECK_FALSE(sim.persons().find(id)->injured);
        CHECK(sim.next_sound_id() == sound);
        CHECK(sim.freeplay_events().empty());
    }
    SUBCASE("ten second storm") {
        Simulation sim(setup);
        const auto person = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
        std::vector<ObjectId> cars;
        for (int i = 0; i < 3; ++i) {
            cars.push_back(sim.world().next_id());
            sim.execute(cmd::Spawn{ObjectKind::Vehicle, "crate.e4p", "", {}, 0, kNoPlayer});
        }
        const auto sound = sim.next_sound_id();
        sim.tick();
        sim.execute(cmd::SetEventFrequency{0});
        REQUIRE(sim.find_sound(sound));
        CHECK_FALSE(sim.find_sound(sound)->positional);
        CHECK(sim.find_sound(sound)->path.ends_with("hailstorm.wav"));
        Snapshot snap;
        sim.write_snapshot(snap);
        CHECK(snap.weather.hail);
        CHECK(snap.weather.rain == doctest::Approx(0.25f));
        CHECK(sim.freeplay_events().empty());
        auto smoking = [&] {
            return std::ranges::count_if(cars, [&](auto id) { return sim.fire().is_smoking(id); });
        };
        while (sim.time() < 4.9) sim.tick();
        CHECK(smoking() == 0);
        while (sim.time() < 5.2) sim.tick();
        CHECK(smoking() == 1);
        REQUIRE(sim.freeplay_events().size() == 1);
        const auto car = sim.freeplay_events().front().target;
        CHECK(sim.fire().is_smoking(car));
        CHECK(sim.fire().energy(car) == 0);
        CHECK_FALSE(sim.persons().find(person)->injured);
        while (sim.time() < 10.2) sim.tick();
        sim.write_snapshot(snap);
        CHECK_FALSE(snap.weather.hail);
        CHECK(snap.weather.rain == doctest::Approx(0.5f));
        CHECK(sim.persons().find(person)->injured);
        CHECK(smoking() == 2);
        sim.execute(cmd::Remove{person});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        for (const auto id : cars) {
            if (sim.fire().is_smoking(id)) sim.execute(cmd::Remove{id});
        }
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == 120);
    }
    SUBCASE("a storm without vehicles announces a patient and waits before failure") {
        def.params["MinDamagedVehicles"] = "0";
        def.params["MaxDamagedVehicles"] = "0";
        setup.freeplay_params->cleanup.wait_min = setup.freeplay_params->cleanup.wait_max = 2;
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer});
        sim.tick();
        sim.execute(cmd::SetEventFrequency{0});
        while (sim.time() < 10.2) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == id);
        sim.execute(cmd::KillPerson{id});
        const auto death = sim.time();
        while (sim.time() < death + 1.7) sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        while (sim.time() < death + 2.1) sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
    }
    SUBCASE("no victims or cars are manufactured") {
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.tick();
        sim.execute(cmd::SetEventFrequency{0});
        while (sim.time() < 10.2) sim.tick();
        CHECK(sim.world().next_id() == id);
        CHECK(sim.freeplay_tasks().empty());
    }
}

TEST_CASE("sim freeplay: lightning checks distances on the ground and flashes even on a miss") {
    auto setup = make_freeplay_setup(17, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventFlashStrike";
    def.params = {{"DamageRadius", "10"}, {"SearchDamageRounds", "3"}};
    SUBCASE("a civilian at the limit is injured by energy") {
        Simulation sim(setup);
        const auto patient = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {6, 8, 200}, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == patient);
        CHECK(sim.persons().find(patient)->reason == InjuryReason::Energy);
    }
    SUBCASE("no eligible target") {
        float x = 11;
        SUBCASE("zero search rounds") {
            def.params["SearchDamageRounds"] = "0";
            x = 0;
        }
        SUBCASE("outside the damage radius") {}
        Simulation sim(setup);
        const auto crate = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {x, 0, 0}, 0, kNoPlayer});
        sim.tick();
        CHECK(sim.weather().flash_until > sim.time());
        CHECK(sim.freeplay_events().empty());
        CHECK_FALSE(sim.fire().is_burning(crate));
    }
    SUBCASE("all local fires must be put out") {
        Simulation sim(setup);
        const auto a = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {0, 0, 0}, 0, kNoPlayer});
        const auto b = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {7, 0, 0}, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.fire().is_burning(a));
        REQUIRE(sim.fire().is_burning(b));
        sim.execute(cmd::StopBurning{a, {}});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        sim.execute(cmd::StopBurning{b, {}});
        sim.tick();
        CHECK(sim.freeplay_score() == 120);
    }
}

TEST_CASE("sim freeplay: lightning ignites a target and flashes once") {
    auto setup = make_freeplay_setup(17);
    setup.freeplay_params->events.front().name = "EFPEventFlashStrike";
    Simulation sim(setup);
    const auto crate = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {}, 0, kNoPlayer});
    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.weather().flash_until > sim.time());
    CHECK(sim.fire().is_burning(crate));
    sim.execute(cmd::StopBurning{crate, {}});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
}

TEST_CASE("sim freeplay: earthquake remains open until both house and patient are resolved") {
    auto setup = make_freeplay_setup(19, 0, 100000);
    setup.freeplay_params->cleanup.wait_min = 2;
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEarthquake";
    def.params = {{"AverageNumberOfBurningHouses", "1"}, {"AverageNumberOfInjuredPersons", "1"}};
    Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "crate.e4p", "home", {}, 0, kNoPlayer});
    const auto patient = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "patient", {5000, 0, 0}, 0, kNoPlayer});
    const auto sound = sim.next_sound_id();
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.script_camera().shake_seconds == 5);
    CHECK(sim.script_camera().shake_strength == 20);
    REQUIRE(sim.find_sound(sound));
    CHECK_FALSE(sim.find_sound(sound)->positional);
    CHECK(sim.find_sound(sound)->path.ends_with("earthquake.wav"));
    run_rescue(sim, 4.8f);
    CHECK(sim.freeplay_events().empty());
    CHECK_FALSE(sim.fire().is_burning(house));
    CHECK_FALSE(sim.persons().find(patient)->injured);
    run_rescue(sim, 0.5f);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events()[0].target == house);
    REQUIRE(sim.persons().find(patient)->injured);
    REQUIRE(sim.fire().is_burning(house));
    sim.execute(cmd::StopBurning{house, {}});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::KillPerson{patient, InjuryReason::Unknown});
    run_rescue(sim, 1.5f);
    REQUIRE(sim.freeplay_events().size() == 1);
    run_rescue(sim, 0.6f);
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: earthquake draws from existing civilians and staggers injuries") {
    auto setup = make_freeplay_setup(20, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEarthquake";
    def.params = {{"AverageNumberOfBurningHouses", "0"}, {"AverageNumberOfInjuredPersons", "4"},
                  {"CameraShakeDuration", "4"}, {"CameraShakeStrength", "12"}};
    Simulation sim(setup);
    std::vector<ObjectId> people;
    for (int i = 0; i < 2; ++i) {
        people.push_back(sim.world().next_id());
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "patient", {}, 0, kNoPlayer});
    }
    const auto next = sim.world().next_id();
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.script_camera().shake_strength == 12);
    run_rescue(sim, 1.5f);
    CHECK(sim.freeplay_events().empty());
    CHECK(std::ranges::count_if(people, [&](auto id) { return sim.persons().find(id)->injured; }) == 1);
    run_rescue(sim, 2.8f);
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.world().next_id() == next);
    for (auto id : people) {
        REQUIRE(sim.persons().find(id)->injured);
        sim.execute(cmd::Remove{id});
    }
    sim.tick();
    CHECK(sim.freeplay_score() == 120);
}

TEST_CASE("sim freeplay: electric shock needs a named box and a four second Use action") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPElectricShock";
    def.params["AreaRadius"] = "100";
    Simulation sim(setup);
    const auto patient = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "passerby", {50, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::SetPersonValue{patient, PersonValue::MaxLife, 1600});
    sim.execute(cmd::SetPersonValue{patient, PersonValue::InjuredLifeDrain, 0});
    const auto engineer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "engineer", {0, 50, 0}, 0, kHostPlayer});
    sim.execute(cmd::AssignCommand{engineer, "uSe"});
    const auto outside = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "outside", {500, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "not_ebox", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK_FALSE(sim.persons().find(patient)->injured);

    const auto box = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "EBox01", {}, 0, kNoPlayer});
    sim.execute(cmd::SetObjectFlags{box, 128});
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == box);
    CHECK(sim.object_flags(box) == 132);
    sim.tick();
    REQUIRE(sim.persons().find(patient)->injured);
    CHECK(sim.persons().find(patient)->reason == InjuryReason::Energy);
    CHECK(sim.persons().find(patient)->life == 800);
    CHECK_FALSE(sim.persons().find(outside)->injured);
    CHECK_FALSE(sim.persons().find(engineer)->injured);

    SUBCASE("the fault stays dangerous until Use finishes and rescue is still required") {
        cmd::PushOrder use;
        use.object = engineer;
        use.kind = OrderKind::Use;
        use.target = box;
        sim.execute(use);
        sim.tick();
        CHECK(sim.world().mover(engineer)->actions.empty());
        sim.execute(cmd::SetEquipment{engineer, model::kEquipThwCase});
        sim.execute(use);
        run_rescue(sim, 3.5f);
        CHECK(sim.object_flags(box) == 132);
        sim.execute(cmd::SetPosition{outside, {0, 10, 0}});
        run_rescue(sim, 1);
        CHECK(sim.persons().find(outside)->injured);
        CHECK(sim.object_flags(box) == 128);
        REQUIRE(sim.freeplay_events().size() == 1);
        sim.execute(cmd::Remove{patient});
        sim.execute(cmd::Remove{outside});
        sim.tick();
        CHECK(sim.freeplay_score() == 120);
    }
    SUBCASE("periodic sparks and manual cancellation") {
        const auto sound = sim.next_sound_id();
        run_rescue(sim, 9.5f);
        CHECK(sim.next_sound_id() == sound);
        for (int i = 0; i < 150 && !sim.find_sound(sound); ++i) sim.tick();
        REQUIRE(sim.find_sound(sound));
        CHECK(sim.find_sound(sound)->positional);
        CHECK(sim.find_sound(sound)->path.ends_with("electricity01.wav"));
        sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, false, 0});
        CHECK(sim.object_flags(box) == 128);
        sim.execute(cmd::SetPosition{outside, {0, 10, 0}});
        sim.tick();
        CHECK_FALSE(sim.persons().find(outside)->injured);
    }
}

namespace {

void add_drive_path(model::Map& map, const std::string& name, float y) {
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = name;
    path.points = {{-1600, y, 0}, {1600, y, 0}};
}

void add_theft_scene(model::Map& map, SimSetup& setup) {
    setup.compat.lists["car_thieves"] = {"Gangster 02"};
    setup.units["walker"].label = "gangster 02";
    auto& car = map.objects.emplace_back();
    car.id = 1;
    car.kind = model::MapObjectKind::Vehicle;
    car.name = "StolenCar";
    car.prototype = "saloon";
    car.parked = true;
    add_drive_path(map, "CarThief01", 500);
    add_drive_path(map, "carthief02", 0);
}

} // namespace

TEST_CASE("sim freeplay: car theft checks the label, parked marker, edge distance and route before entry") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCarTheft";
    def.params["MaxRadius"] = "75";
    auto map = test::flat_map();
    add_theft_scene(map, setup);
    float gap = 75;
    SUBCASE("the radius is exclusive") {}
    SUBCASE("ordinary bystander with a matching placement name") {
        setup.units["walker"].label = "Passerby";
        gap = 20;
    }
    SUBCASE("unmarked parking space") {
        map.objects.front().name = "parking";
        gap = 20;
    }
    SUBCASE("a stationary vehicle is not necessarily parked") {
        map.objects.front().parked = false;
        gap = 20;
    }
    SUBCASE("no theft route") {
        map.entities.clear();
        gap = 20;
    }
    Simulation sim(map, setup);
    const auto car = sim.world().movers().front().id;
    const auto thief = sim.world().next_id();
    const float distance = gap + sim.world().radius_xy(sim.world().slot(car)) + 20;
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "Gangster 02", {0, distance, 0}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.world().mover(thief)->actions.empty());
    CHECK(sim.freeplay_tasks().empty());
    CHECK(sim.persons().find(thief)->role == PersonRole::Civilian);
}

TEST_CASE("sim freeplay: car theft dispatches only after boarding and follows the nearest route") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPEventCarTheft";
    def.params["MaxRadius"] = "300";
    setup.freeplay_params->event_scores["CarTheft"] = 70;
    setup.freeplay_params->cleanup.wait_min = 2;
    auto map = test::flat_map();
    add_theft_scene(map, setup);
    Simulation sim(map, setup);
    const auto car = sim.world().find_by_name("StolenCar");
    REQUIRE(car);
    const auto seats = sim.world().mover(car)->max_passengers;
    const auto thief = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "", {0, 260, 0}, 0, kNoPlayer});
    sim.tick();
    sim.execute(cmd::SetEventFrequency{0});
    REQUIRE(sim.freeplay_tasks().empty());
    REQUIRE_FALSE(sim.world().mover(thief)->actions.empty());
    CHECK(sim.world().mover(thief)->actions.front().type == Action::Type::EnterVehicle);
    SUBCASE("interrupting the approach releases the car without a score") {
        sim.execute(cmd::ClearActions{thief});
        sim.tick();
        CHECK(sim.world().mover(car)->max_passengers == seats);
        CHECK(sim.freeplay_tasks().empty());
        CHECK(sim.freeplay_score() == 0);
        return;
    }
    SUBCASE("a spikestrip starts the foot chase and a dead thief fails after the cleanup delay") {
        const auto officer = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", {0, 0, 0}, 0, kHostPlayer});
        sim.execute(cmd::SetEquipment{officer, model::kEquipRoadblock});
        cmd::UseEquipment place;
        place.person = officer;
        place.point = {};
        place.seconds = 0.1f;
        sim.execute(place);
        for (int i = 0; i < 150 && sim.freeplay_events().empty(); ++i) sim.tick();
        REQUIRE(sim.has_roadblock());
        REQUIRE(sim.freeplay_events().size() == 1);
        // The base game has no ground pursuit order. The strip alone must work.
        for (int i = 0; i < 20 && sim.world().mover(thief)->vehicle; ++i) sim.tick();
        REQUIRE(sim.world().mover(car)->gave_up);
        REQUIRE_FALSE(sim.world().mover(thief)->vehicle);
        CHECK(sim.freeplay_score() == 0);
        sim.execute(cmd::KillPerson{thief, InjuryReason::Shot});
        for (int i = 0; i < 35; ++i) sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        for (int i = 0; i < 4; ++i) sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK_FALSE(sim.world().exists(thief));
        CHECK(sim.freeplay_score() == -def.worth);
    }
    SUBCASE("the car leaves the map with its driver") {
        for (int i = 0; i < 150 && sim.freeplay_events().empty(); ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_events().front().target == car);
        CHECK(sim.persons().find(thief)->role == PersonRole::Gangster);
        CHECK(sim.persons().find(thief)->behaviour == static_cast<int>(GangsterBehaviour::AttackSquad));
        CHECK(sim.world().mover(thief)->vehicle == car);
        CHECK(sim.world().mover(car)->object_path == 1);
        CHECK(sim.vehicle_type(car) == model::vehicle_type::kGangsterGetaway);
        for (int i = 0; i < 300 && sim.world().exists(car); ++i) sim.tick();
        CHECK_FALSE(sim.world().exists(car));
        CHECK_FALSE(sim.world().exists(thief));
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
        CHECK(sim.money() == -70);
        run_rescue(sim, 4);
        const auto parked = sim.world().find_by_name("StolenCar");
        REQUIRE(sim.world().mover(parked));
        CHECK(parked != car);
        CHECK(sim.world().mover(parked)->initially_parked);
        CHECK(sim.world().mover(parked)->max_passengers == seats);
        CHECK(sim.vehicle_type(parked) != model::vehicle_type::kGangsterGetaway);
    }
}

TEST_CASE("sim freeplay: amok driving requires an assigned civilian path and both escape routes") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPAmokDrive";
    def.params["MaxPathDistance"] = "150";
    setup.compat.lists["amok_drivers"] = {"racer"};
    setup.compat.lists["rail_vehicle_folders"] = {"train"};
    auto map = test::flat_map();
    add_drive_path(map, "traffic", 0);
    add_drive_path(map, "AmokDrivePath_1", 150);
    add_drive_path(map, "EscapePath_A", 0);
    SUBCASE("exact path limit") {}
    SUBCASE("no pedestrian route") {
        map.entities.pop_back();
        def.params["MaxPathDistance"] = "151";
    }
    SUBCASE("missing driver asset") {
        def.params["MaxPathDistance"] = "151";
        setup.load_prototype = [](const std::string&) { return model::PrototypeData{}; };
    }
    SUBCASE("taxi on a permitted path") {
        def.params["MaxPathDistance"] = "151";
        setup.units["car"].type = model::vehicle_type::kTaxi;
    }
    Simulation sim(map, setup);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {}, 0, kNoPlayer});
    sim.execute(cmd::FollowPath{car, "traffic"});
    const auto next = sim.world().next_id();
    sim.tick();
    CHECK(sim.freeplay_tasks().empty());
    CHECK(sim.world().next_id() == next);
    CHECK(sim.world().mover(car)->passengers.empty());
    REQUIRE_FALSE(sim.world().mover(car)->actions.empty());
    CHECK(sim.world().mover(car)->actions.front().path == 0);
}

TEST_CASE("sim freeplay: amok driving hands the chase to the driver and waits for recovery") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& def = setup.freeplay_params->events.front();
    def.name = "EFPAmokDrive";
    setup.compat.lists["amok_drivers"] = {"racer"};
    setup.compat.lists["rail_vehicle_folders"] = {"train"};
    setup.freeplay_params->event_scores["AmokDrive"] = 90;
    setup.units["police_heli"].type = model::vehicle_type::kPoliceHeli;
    setup.units["police_heli"].mover_class = model::MoverClass::Airplane;
    auto map = test::flat_map();
    add_drive_path(map, "traffic", 0);
    add_drive_path(map, "amokdrivepath1", 400);
    add_drive_path(map, "AmokDrivePath2", 0);
    add_drive_path(map, "EscapePath_A", 150);
    Simulation sim(map, setup);
    const auto squad = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {800, 700, 0}, 0, kHostPlayer});
    sim.execute(cmd::FollowPath{squad, "traffic"});
    const auto train = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "Vehicles/Train/dieselloc01", "",
                            {-500, 700, 0}, 0, kNoPlayer});
    sim.execute(cmd::FollowPath{train, "traffic"});
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "", {}, 0, kNoPlayer});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    sim.execute(cmd::FollowPath{car, "traffic"});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0});
    CHECK(sim.freeplay_events().front().target == car);
    const auto* vehicle = sim.world().mover(car);
    REQUIRE(vehicle->passengers.size() == 1);
    const auto driver = vehicle->passengers.front();
    CHECK(sim.world().prototype(sim.world().slot(driver)) == "racer");
    CHECK(sim.persons().find(driver)->role == PersonRole::Gangster);
    CHECK(sim.persons().find(driver)->behaviour == static_cast<int>(GangsterBehaviour::CivilUnarmed));
    CHECK(sim.persons().find(driver)->escape_path == "EscapePath_A");
    REQUIRE_FALSE(vehicle->actions.empty());
    CHECK(vehicle->actions.front().type == Action::Type::FollowPath);
    CHECK(vehicle->actions.front().path == 2);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(car));
    CHECK((snap.find(car)->flags & kFleeingSuspect) != 0);

    SUBCASE("pedestrians hit by the moving car must be recovered") {
        const auto victim = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "walker", {0, 0, 0}, 0, kNoPlayer});
        sim.tick();
        REQUIRE(sim.persons().find(victim)->injured);
        CHECK(sim.persons().find(victim)->reason == InjuryReason::Energy);
        sim.execute(cmd::Remove{car});
        sim.tick();
        REQUIRE(sim.freeplay_events().size() == 1);
        sim.execute(cmd::Remove{victim});
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
    }
    SUBCASE("losing the driver is a failure") {
        sim.execute(cmd::Remove{car});
        sim.tick();
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == -def.worth);
        CHECK(sim.money() == -90);
    }
    SUBCASE("stopping alone gives no points and arrest is remembered until removal") {
        // The helicopter must see the moving car for a whole second, so it starts near enough to
        // keep up. The other traffic waits, or it would hold the car up on the same road.
        sim.execute(cmd::ClearActions{squad});
        sim.execute(cmd::ClearActions{train});
        const auto heli = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "police_heli", "", {400, 300, 0}, 0, kHostPlayer});
        sim.execute(cmd::WaterAirAction{heli, WaterAirKind::HeliFollow, car, 0, ActionInsert::NewList});
        for (int i = 0; i < 80 && sim.world().mover(driver) && sim.world().mover(driver)->vehicle; ++i)
            sim.tick();
        REQUIRE(sim.world().mover(driver));
        REQUIRE_FALSE(sim.world().mover(driver)->vehicle);
        CHECK(sim.world().mover(car)->object_path == -1);
        CHECK(sim.follow_target(heli) == kNoObject);
        CHECK(sim.world().mover(driver)->object_path == 3);
        CHECK(sim.freeplay_events().size() == 1);
        CHECK(sim.freeplay_score() == 0);
        CHECK((sim.object_flags(car) & 16) != 0);
        sim.write_snapshot(snap);
        REQUIRE(snap.find(car));
        CHECK((snap.find(car)->flags & kFleeingSuspect) == 0);
        const auto officer = sim.world().next_id();
        const auto at = sim.world().position(sim.world().slot(driver));
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "officer", at, 0, kHostPlayer});
        sim.execute(cmd::Arrest{officer, driver, false, ActionInsert::NewList});
        for (int i = 0; i < 120 && !sim.persons().find(driver)->arrested; ++i) sim.tick();
        REQUIRE(sim.persons().find(driver)->arrested);
        sim.tick();
        sim.execute(cmd::Remove{driver});
        sim.tick();
        CHECK(sim.freeplay_events().size() == 1);
        const auto tow = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "tow", {200, 0, 0}, 0, kHostPlayer});
        cmd::PushOrder load;
        load.kind = OrderKind::LoadUp;
        load.object = tow;
        load.target = car;
        sim.execute(load);
        for (int i = 0; i < 4; ++i) sim.tick();
        REQUIRE(sim.world().mover(car)->loaded_on == tow);
        sim.execute(cmd::ReturnToBase{tow});
        for (int i = 0; i < 4; ++i) sim.tick();
        CHECK_FALSE(sim.world().exists(car));
        CHECK(sim.freeplay_events().empty());
        CHECK(sim.freeplay_score() == def.worth);
        CHECK(sim.money() == 90);
    }
}

TEST_CASE("sim freeplay: opening call limits grow only as director scenes close") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& params = *setup.freeplay_params;
    params.min_duration_between_events = 0;
    params.rating.upper_limit_hard = 1000;
    params.events.clear();
    for (const char* type : {"EFPEventFall", "EFPEventStroke", "EFPEventShock", "EFPEventHeartAttack"}) {
        auto& event = params.events.emplace_back();
        event.name = type;
        event.enabled = true;
        event.average_frequency = 1;
    }
    Simulation sim(setup);
    for (int i = 0; i < 10; ++i)
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {100.f * static_cast<float>(i), 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::ShowFreeplayEvent{"notice", {}, "", 0});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 2);
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, true, 0});
    for (std::size_t limit = 1; limit <= 4; ++limit) {
        for (int i = 0; i < 10; ++i) sim.tick();
        REQUIRE(sim.freeplay_events().size() == limit);
        std::set<std::string> types;
        for (const auto& event : sim.freeplay_events()) CHECK(types.insert(event.type).second);
        const auto first = sim.freeplay_events().front();
        sim.execute(cmd::FinishFreeplayEvent{first.id, limit != 2, 0});
        if (limit == 1) {
            sim.tick();
            REQUIRE(sim.freeplay_events().size() == 1);
            CHECK(sim.freeplay_events().front().type != first.type);
        }
    }
}

TEST_CASE("sim freeplay: idle boost uses time since completion and respects the minimum gap") {
    auto setup = make_freeplay_setup(5, 0, 1);
    auto& params = *setup.freeplay_params;
    params.events.front().name = "EFPEventFall";
    params.events.front().average_frequency = 0.000001f;
    params.initial_event_frequency_boost = 1e12f;
    params.min_duration_between_events = 1;
    params.max_idle_duration = 0.5f;
    Simulation sim(setup);
    for (int i = 0; i < 3; ++i)
        sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {100.f * static_cast<float>(i), 0, 0}, 0, kNoPlayer});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, true, 0});
    for (int i = 0; i < 18; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    for (int i = 0; i < 5; ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    for (int i = 0; i < 30; ++i) sim.tick();
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, false, 0});
    for (int i = 0; i < 9; ++i) sim.tick();
    CHECK(sim.freeplay_events().empty());
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK(sim.freeplay_events().size() == 1);
}

TEST_CASE("sim freeplay: an open theft leaves room for medical calls in fair weather") {
    auto setup = make_freeplay_setup(21, 0, 100000);
    auto& params = *setup.freeplay_params;
    params.min_duration_between_events = 0;
    model::FreeplayWeather fair;
    fair.name = "fair";
    params.climate = {fair};
    setup.compat.max_open_events["EFPEventCarTheft"] = 1;
    auto& theft = params.events.front();
    theft.name = "EFPEventCarTheft";
    theft.average_frequency = 50;
    auto medical = theft;
    medical.name = "EFPEventFall";
    medical.average_frequency = 0.7f;
    auto lightning = theft;
    lightning.name = "EFPEventFlashStrike";
    lightning.average_frequency = 90;
    params.events.push_back(medical);
    params.events.push_back(lightning);
    auto map = test::flat_map();
    add_theft_scene(map, setup);
    Simulation sim(map, setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "first patient", {800, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {}, 0, kNoPlayer});
    sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, true, 0});
    sim.execute(cmd::Spawn{ObjectKind::Person, "walker", "", {0, 80, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {1800, 80, 0}, 0, kNoPlayer});
    for (int i = 0; i < 100 && sim.freeplay_events().size() < 2; ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 2);
    const auto& events = sim.freeplay_events();
    CHECK(std::ranges::count(events, "EFPEventCarTheft", &ActiveFreeplayEvent::type) == 1);
    CHECK(std::ranges::count(events, "EFPEventFall", &ActiveFreeplayEvent::type) == 1);
}

TEST_CASE("sim freeplay: arsonist ignites nearby fuel without targeting squad equipment") {
    auto setup = make_freeplay_setup(40);
    setup.freeplay_params->events.front().name = "EFPArsonist";
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {}, 0, kNoPlayer});
    const auto protected_id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "squad", {50, 0, 0}, 0, kHostPlayer});
    const auto fuel = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "crate", {300, 0, 0}, 0, kNoPlayer});
    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.tick();
    CHECK(sim.fire().is_burning(fuel));
    CHECK_FALSE(sim.fire().is_burning(protected_id));
}

TEST_CASE("sim freeplay: pays Earnings at noon capped by MaxBudget") {
    auto setup = make_freeplay_setup(40);
    setup.money = 75000;
    setup.freeplay_params->start_time_seconds = 12 * 3600 - 1;
    setup.freeplay_params->earnings = 30000;
    setup.freeplay_params->max_budget = 90000;
    Simulation sim(setup);
    for (int i = 0; i < 40; ++i) sim.tick();
    CHECK(sim.money() == 90000);
}

TEST_CASE("sim freeplay: a natural noon pays earnings once up to the budget cap") {
    SimSetup setup;
    setup.freeplay = true;
    setup.freeplay_params.emplace();
    setup.money = 75000;
    Simulation sim(setup);
    CHECK(sim.day_speed() == 24);
    sim.execute(cmd::SetTimeOfDay{43198});
    sim.tick();
    CHECK(sim.money() == 75000);
    sim.execute(cmd::SetGameSpeed{0});
    sim.tick();
    CHECK(sim.money() == 75000);
    sim.execute(cmd::SetGameSpeed{1});
    sim.tick();
    CHECK(sim.money() == 105000);
    sim.tick();
    sim.execute(cmd::SetTimeOfDay{86399});
    sim.tick();
    CHECK(sim.money() == 105000);
    CHECK(sim.time_of_day() < 1);
    sim.execute(cmd::SetTimeOfDay{43201});
    sim.tick();
    CHECK(sim.money() == 105000);
    sim.execute(cmd::SetMoney{150000});
    sim.execute(cmd::SetTimeOfDay{43199});
    sim.tick();
    CHECK(sim.money() == 160000);

    setup.freeplay_params->max_budget = 0;
    Simulation capped(setup);
    capped.execute(cmd::SetTimeOfDay{43199});
    capped.tick();
    CHECK(capped.money() == 75000);
}

namespace {
// A map charge "bomb": one BombExplosion fire point that burns out fast and blasts.
void add_bomb_charge(SimSetup& setup, model::FireMaterials& materials) {
    auto mat = materials.materials.front();
    mat.name = "BombExplosion";
    mat.growth_time = 0.1f;
    mat.burn_time = 0.5f;
    mat.explodes = true;
    mat.force = 5000.0f;
    mat.force_radius = 600.0f;
    materials.materials.push_back(mat);
    setup.fire.materials = &materials;
    setup.fire.original = true; // as in a game: the charge burns for its material's own time
    auto proto = setup.fire.prototypes.at("crate.e4p");
    proto.children.front().material = "BombExplosion";
    setup.fire.prototypes["bomb"] = proto;
}
} // namespace

TEST_CASE("sim freeplay: bomber spawns fleeing gangster and resolves on arrest before detonation") {
    auto setup = make_freeplay_setup(55);
    auto& ev = setup.freeplay_params->events.front();
    ev.name = "EFPBomber";
    ev.worth = 250;
    ev.params["MinBombTime"] = "10";
    ev.params["MaxBombTime"] = "10";
    ev.params["Armed"] = "0";
    model::FireMaterials materials = *setup.fire.materials;
    add_bomb_charge(setup, materials);

    model::UnitPrototype cop_proto;
    cop_proto.person = model::PersonPrototype{};
    cop_proto.person->role = 2;
    cop_proto.person->squad_type = 11;
    cop_proto.type = 11;
    setup.units["cop.e4p"] = cop_proto;

    Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "crate.e4p", "target_house", {600, 0, 0}, 0, kNoPlayer});
    const auto charge = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "bomb", "", {800, 0, 0}, 0, kNoPlayer});
    const auto bomber = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 0, 0}, 0, kNoPlayer});
    const auto cop = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "cop.e4p", "cop", {20, 0, 0}, 0, kHostPlayer});

    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().type == "EFPBomber");
    CHECK(sim.freeplay_events().front().target == bomber);

    const PersonState* suspect = sim.persons().find(bomber);
    REQUIRE(suspect != nullptr);
    CHECK(suspect->role == PersonRole::Gangster);
    CHECK(suspect->behaviour == static_cast<std::int32_t>(GangsterBehaviour::CivilUnarmed));

    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.find(bomber) != nullptr);
    CHECK((snap.find(bomber)->flags & kFleeingSuspect) != 0);

    sim.execute(cmd::SetEventFrequency{0});
    sim.execute(cmd::Arrest{cop, bomber, false, ActionInsert::NewList});
    for (int i = 0; i < 120 && !sim.freeplay_events().empty(); ++i) sim.tick();

    CHECK(sim.freeplay_events().empty());
    REQUIRE(sim.persons().find(bomber) != nullptr);
    CHECK(sim.persons().find(bomber)->arrested);
    CHECK(sim.freeplay_score() == 250);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Complete);
    CHECK(!sim.fire().is_burning(house));
    CHECK_FALSE(sim.fire().is_burning(charge));

    Snapshot after;
    sim.write_snapshot(after);
    const bool exploded = std::ranges::any_of(after.recent_fire_events, [](const auto& entry) {
        return std::holds_alternative<event::Exploded>(entry.event);
    });
    CHECK_FALSE(exploded);
}

TEST_CASE("sim freeplay: bomber detonates on fuse expiry, ignites building, and fails on resolution") {
    auto setup = make_freeplay_setup(66);
    auto& ev = setup.freeplay_params->events.front();
    ev.name = "EFPBomber";
    ev.worth = 250;
    ev.params["MinBombTime"] = "0.5";
    ev.params["MaxBombTime"] = "0.5";
    model::FireMaterials materials = *setup.fire.materials;
    add_bomb_charge(setup, materials);

    Simulation sim(setup);
    const auto house = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "crate.e4p", "target_house", {850, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "bomb", "", {800, 0, 0}, 0, kNoPlayer});
    const auto bomber = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "civilian", {0, 0, 0}, 0, kNoPlayer});

    for (int i = 0; i < 40 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK(sim.freeplay_events().front().target == bomber);
    sim.execute(cmd::SetEventFrequency{0});

    // Past the 0.5 s fuse, with the bomber alive and at large, the charge burns through and blasts.
    for (int i = 0; i < 60; ++i)
        sim.tick();

    CHECK(sim.fire().is_burning(house));
    // The call fails as soon as the fuse runs out.
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -250);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);

    Snapshot after_blast;
    sim.write_snapshot(after_blast);
    bool exploded_at_house = false;
    for (const auto& entry : after_blast.recent_fire_events) {
        if (const auto* ex = std::get_if<event::Exploded>(&entry.event)) {
            if (ex->position.x == doctest::Approx(800.0f) && ex->position.y == doctest::Approx(0.0f)) {
                exploded_at_house = true;
            }
        }
    }
    CHECK(exploded_at_house);

    // Dealing with the bomber afterwards changes nothing.
    sim.execute(cmd::KillPerson{bomber, InjuryReason::Shot});
    sim.tick();
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == -250);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks().front().state == TaskState::Failed);
}

TEST_CASE("sim freeplay: traffic light failure disables a signal lamp and resolves when repaired") {
    auto setup = make_freeplay_setup(11);
    setup.freeplay_params->events.front().name = "EFPEventTrafficLightFailure";

    Simulation without_lights(test::flat_map(), setup);
    for (int i = 0; i < 40; ++i) {
        without_lights.tick();
    }
    CHECK(without_lights.freeplay_events().empty());

    model::Map map = test::flat_map();
    for (int i = 0; i < 2; ++i) {
        model::MapEntity line;
        line.kind = model::MapEntityKind::VirtualObject;
        line.name = "traffic_1_" + std::to_string(i);
        line.area.emplace();
        const float y = i == 0 ? -100.f : 100.f;
        line.area->points = {{-200, y, 0}, {200, y, 0}, {200, y + 20, 0}, {-200, y + 20, 0}};
        map.entities.push_back(line);

        model::MapObject lamp;
        lamp.kind = model::MapObjectKind::Object;
        lamp.id = static_cast<std::uint32_t>(i + 1);
        lamp.name = "traffic_1_" + std::to_string(i) + "_15";
        lamp.position = {0, y, 0};
        map.objects.push_back(lamp);
    }

    Simulation sim(map, setup);
    for (int i = 0; i < 200 && sim.freeplay_events().empty(); ++i) {
        sim.tick();
    }
    REQUIRE(sim.freeplay_events().size() == 1);
    sim.execute(cmd::SetEventFrequency{0.0f});
    CHECK(sim.freeplay_events()[0].type == "EFPEventTrafficLightFailure");
    const ObjectId lamp = sim.freeplay_events()[0].target;
    CHECK((lamp == ObjectId{1} || lamp == ObjectId{2}));
    CHECK(sim.world().lights(lamp).traffic == 0);
    CHECK((sim.object_flags(lamp) & 4u) != 0);

    const Vec3 lamp_pos = sim.world().position(sim.world().slot(lamp));
    const ObjectId engineer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "engineer", lamp_pos, 0, kHostPlayer});
    cmd::PushOrder order;
    order.object = engineer;
    order.target = lamp;
    sim.execute(cmd::SetEquipment{engineer, model::kEquipThwCase});
    SUBCASE("a scripted repair") {
        order.kind = OrderKind::Repair;
        sim.execute(order);
        run_rescue(sim, 6);
    }
    SUBCASE("the engineer must finish using the light") {
        order.kind = OrderKind::Use;
        sim.execute(order);
        run_rescue(sim, 9);
        sim.execute(cmd::ClearActions{engineer});
        run_rescue(sim, 12);
        REQUIRE(sim.freeplay_events().size() == 1);
        CHECK(sim.world().lights(lamp).traffic == 0);
        CHECK((sim.object_flags(lamp) & 4u) != 0);
        sim.execute(order);
        run_rescue(sim, 11);
    }
    CHECK(sim.freeplay_events().empty());
    CHECK(sim.freeplay_score() == 120);
    CHECK((sim.object_flags(lamp) & 4u) == 0);
    CHECK(sim.world().lights(lamp).traffic != 0);
    REQUIRE(sim.freeplay_tasks().size() == 1);
    CHECK(sim.freeplay_tasks()[0].state == TaskState::Complete);
}

// Script-less freeplay director (oe::sim::Simulation, Specs/fp_params_*.xml).
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/vec.hpp"
#include "freeplay_fixture.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <set>

using namespace oe;
using namespace oe::sim;

using oe::sim::test::make_freeplay_setup;
using oe::sim::test::run_rescue;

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
    rain.storm = 0.4f;
    rain.fog = 0.6f;
    rain.fog_blue = 0.25f;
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
    const Weather& live = sim.current_weather();
    CHECK(live.target().rain == doctest::Approx(0.5f));
    CHECK(live.target().storm == doctest::Approx(0.4f));
    CHECK(sim.weather().fog < rain.fog); // a gradual change, not a cut
    for (int i = 0; i < setup.tick_rate; ++i) sim.tick();
    CHECK(live.now().rain > 0);
    CHECK(live.now().rain < 0.1f);
    CHECK(sim.weather().fog > 0);
    CHECK(sim.weather().fog_blue < 1);
    CHECK(live.wetness_at(0, 0) > 0);
    const float during_rain = live.now().rain;
    for (int i = 0; i < setup.tick_rate + 2; ++i) {
        sim.tick();
    }
    CHECK(sim.weather().name == "fair");
    CHECK(live.target().rain == 0);
    CHECK(live.target().storm == 0);
    CHECK(live.now().rain > during_rain); // interrupted blend resumes from the live value
}

TEST_CASE("sim freeplay: weather blends the atmosphere, surface and looping sound together") {
    SimSetup setup = make_freeplay_setup(3, 0, 0);
    setup.tick_rate = 20;
    model::FreeplayWeather wet;
    wet.name = "squall";
    wet.change_seconds = 2;
    wet.rain = 0.8f;
    wet.storm = 0.5f;
    wet.fog = 0.6f;
    wet.fog_green = 0.2f;
    wet.sound = "mod:Audio/Ambient/drizzle.wav";
    wet.sound2 = "base:Audio/Ambient/wind.wav";
    auto lighter = wet;
    lighter.name = "passing";
    lighter.rain = 0.2f;
    lighter.storm = 0;
    lighter.sound = R"(mod:Audio\Ambient\DRIZZLE.wav)";
    lighter.sound2 = wet.sound; // do not play one file twice
    model::FreeplayWeather dry;
    dry.name = "dry";
    dry.change_seconds = 0;
    setup.freeplay_params->climate = {wet, lighter, dry};
    Simulation sim(setup);
    const auto advance = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) sim.tick();
    };
    sim.tick();
    REQUIRE(sim.sounds().size() == 2);
    const auto id = sim.sounds().front().id;
    CHECK(sim.sounds().front().loop);
    CHECK_FALSE(sim.sounds().front().positional);
    CHECK(sim.sounds().back().path == wet.sound2);
    advance(20);
    CHECK(sim.current_weather().now().rain == doctest::Approx(0.4f));
    CHECK(sim.current_weather().now().storm == doctest::Approx(0.25f));
    CHECK(sim.weather().fog == doctest::Approx(0.3f));
    CHECK(sim.weather().fog_green == doctest::Approx(0.6f));
    CHECK(sim.sounds().front().volume == doctest::Approx(0.5f));
    sim.execute(cmd::SetWeather{lighter.name});
    advance(20);
    REQUIRE(sim.sounds().size() == 2);
    CHECK(sim.sounds().front().id == id);
    CHECK(sim.sounds().front().volume == doctest::Approx(0.75f));
    CHECK(sim.sounds().back().volume == doctest::Approx(0.25f));
    sim.execute(cmd::SetWeather{lighter.name}); // interrupt a fade without cutting the outgoing clip
    advance(20);
    REQUIRE(sim.sounds().size() == 2);
    CHECK(sim.sounds().back().volume == doctest::Approx(0.125f));
    advance(21);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().id == id);
    CHECK(sim.current_weather().now().rain == doctest::Approx(0.2f));
    sim.execute(cmd::SetWeather{dry.name});
    CHECK(sim.sounds().empty());
    CHECK(sim.weather().fog == 0);
    CHECK(sim.current_weather().now().rain == 0);
    CHECK(sim.current_weather().wetness_at(0, 0) > 0);
}

TEST_CASE("sim freeplay: climate waits for a free sound slot without evicting scripts") {
    SimSetup setup = make_freeplay_setup(3, 0, 0);
    model::FreeplayWeather wet;
    wet.name = "rain";
    wet.sound = "mod:Audio/Ambient/drizzle.wav";
    setup.freeplay_params->climate = {wet};
    Simulation sim(setup);
    for (std::size_t i = 0; i < kMaxScriptSounds; ++i) {
        sim.execute(cmd::PlaySound{"mod:alarm.wav", {}, true, true, 0.f, kNoObject});
    }
    sim.tick();
    REQUIRE(sim.sounds().size() == kMaxScriptSounds);
    CHECK(sim.sounds().back().path == "mod:alarm.wav");
    sim.execute(cmd::StopSound{sim.sounds().front().id});
    sim.tick();
    REQUIRE(sim.sounds().size() == kMaxScriptSounds);
    CHECK(sim.sounds().back().path == wet.sound);
}

TEST_CASE("sim freeplay: climate preserves script and host controls until the next weather change") {
    SimSetup setup = make_freeplay_setup(3, 0, 0);
    model::FreeplayWeather squall;
    squall.name = "squall";
    squall.min_seconds = squall.max_seconds = 1;
    squall.next = {{"squall", 1}}; // the same forecast must not undo a manual clear
    squall.rain = 1;
    squall.storm = 0.5f;
    squall.fog = 1;
    squall.sound = "mod:Audio/Ambient/rain.wav";
    squall.change_seconds = 1;
    auto snow = squall;
    snow.name = "snow";
    snow.rain = 0;
    snow.snow = 0.8f;
    snow.change_seconds = 0;
    snow.sound.clear();
    setup.freeplay_params->climate = {squall, snow};
    Simulation sim(setup);
    const auto& live = sim.current_weather();
    sim.execute(cmd::SetWeatherTarget{kWeatherAll, {0, 0.4f, 0, 2, 1}, 0});
    sim.execute(cmd::SetAtmosphere{});
    sim.tick();
    CHECK(live.target() == WeatherValues{0, 0.4f, 0, 2, 1});
    CHECK(sim.sounds().empty());
    sim.execute(cmd::SetWeather{squall.name});
    sim.tick();
    CHECK(live.target() == WeatherValues{1, 0.4f, 0.5f, 2, 1});
    CHECK(sim.weather().fog > 0);
    CHECK_FALSE(sim.sounds().empty());
    sim.execute(cmd::PlaySound{"mod:Audio/siren.wav", {}, true, true, 0.f, kNoObject});
    const auto siren = sim.sounds().back().id;
    sim.execute(cmd::SetWeatherTarget{kWeatherAll, {}, 0});
    sim.execute(cmd::SetAtmosphere{});
    for (int i = 0; i < 2 * setup.tick_rate; ++i) sim.tick();
    CHECK(sim.weather().fog == 0);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().id == siren);
    sim.execute(cmd::StopSound{siren});
    CHECK(live.now() == WeatherValues{});
    sim.execute(cmd::SetWeather{snow.name});
    CHECK(live.now().snow == doctest::Approx(0.8f));
    sim.execute(cmd::SetWeather{squall.name});
    CHECK(live.target().snow == 0);
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, {0, 0.3f}, 0});
    sim.execute(cmd::SetWeather{squall.name});
    CHECK(live.target().snow == doctest::Approx(0.3f));
    sim.execute(cmd::EndFreeplay{});
    CHECK(sim.sounds().empty());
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
    sim.tick();
    CHECK(sim.place_free(patient, world.position(world.slot(patient)), 0));
}

TEST_CASE("sim freeplay: map casualties clear a scripted wreck at startup or when it appears") {
    SimSetup setup;
    setup.freeplay = true; // no director and no injury or show commands
    setup.person_traits = [](const model::MapObject&) {
        model::PersonTraits traits;
        traits.injured = true;
        return traits;
    };
    auto map = test::flat_map();
    const auto place = [&](model::MapObjectKind kind, const char* name, Vec3 point = {}) {
        auto& o = map.objects.emplace_back();
        o.id = static_cast<std::uint32_t>(map.objects.size());
        o.kind = kind;
        o.name = name;
        o.position = point;
        return ObjectId{o.id};
    };
    const auto first = place(model::MapObjectKind::Person, "first");
    const auto wreck = place(model::MapObjectKind::Vehicle, "crash");
    map.objects.back().object_flags = 17;
    map.objects.back().linked_object = "driver";
    const auto driver = place(model::MapObjectKind::Person, "driver");
    const auto second = place(model::MapObjectKind::Person, "second");
    const auto pinned = place(model::MapObjectKind::Person, "pinned");
    map.objects.back().object_flags = 1u << 31;
    const Vec3 parked{900, 0, 0};
    place(model::MapObjectKind::Vehicle, "parked", parked);
    const auto unrelated = place(model::MapObjectKind::Person, "unrelated", parked);
    Simulation sim(map, setup);
    const auto& world = sim.world();
    const auto at = [&](ObjectId id) { return world.position(world.slot(id)); };
    SUBCASE("initially visible") {}
    SUBCASE("the wreck is revealed after the injured people") {
        sim.execute(cmd::SetHidden{wreck, true});
        sim.tick();
        REQUIRE(at(first) == at(wreck));
        REQUIRE(at(second) == at(wreck));
        sim.execute(cmd::SetHidden{wreck, false});
    }
    sim.tick();
    REQUIRE(world.mover(wreck)->enclosed_person == driver);
    CHECK(world.mover(driver)->vehicle == wreck);
    CHECK(at(driver) == at(wreck));
    CHECK(at(pinned) == at(wreck));
    CHECK(at(unrelated) == parked);
    for (const auto id : {first, second}) {
        CHECK(sim.place_free(id, at(id), 0));
        CHECK(distance_xy(at(id), at(wreck)) <= 400);
        CHECK_FALSE(world.mover(id)->vehicle);
    }
    CHECK(distance_xy(at(first), at(second)) >= 45);

    sim.execute(cmd::SetPosition{first, at(wreck)});
    sim.tick();
    CHECK(at(first) == at(wreck)); // a later scripted placement is authoritative
}

TEST_CASE("sim freeplay: scripted accident placement waits for the final enclosure and visibility") {
    SimSetup setup;
    setup.freeplay = true; // no director
    Simulation sim(test::flat_map(), setup);
    const auto& world = sim.world();
    const auto spawn = [&](ObjectKind kind, bool unplaced = false) {
        const auto id = world.next_id();
        sim.execute(cmd::Spawn{kind, "", "", {}, 0, kNoPlayer, unplaced});
        return id;
    };
    const auto at = [&](ObjectId id) { return world.position(world.slot(id)); };
    const auto wreck = spawn(ObjectKind::Vehicle);
    const auto driver = spawn(ObjectKind::Person);
    const auto first = spawn(ObjectKind::Person);
    const auto second = spawn(ObjectKind::Person);
    const auto third = spawn(ObjectKind::Person, true);
    const auto parked = spawn(ObjectKind::Vehicle);
    const auto unrelated = spawn(ObjectKind::Person);
    sim.execute(cmd::SetPosition{parked, {1000, 0, 0}});
    sim.execute(cmd::SetPosition{unrelated, at(parked)});
    sim.execute(cmd::SetHidden{wreck, true});
    sim.execute(cmd::SetHidden{second, true});
    sim.execute(cmd::InjurePerson{second});
    sim.execute(cmd::InjurePerson{third});
    sim.tick();
    CHECK(at(second) == Vec3{});

    sim.execute(cmd::InjurePerson{first});
    sim.execute(cmd::InjurePerson{unrelated});
    sim.execute(cmd::SetHidden{second, false});
    sim.execute(cmd::SetPosition{third, {}});
    sim.execute(cmd::InjurePerson{driver});
    sim.execute(cmd::SetHidden{wreck, false});
    sim.execute(cmd::SetEnclosedPerson{wreck, driver});
    sim.tick();
    REQUIRE(world.mover(wreck)->enclosed_person == driver);
    CHECK(at(unrelated) == at(parked)); // ordinary vehicle, no evidence of an accident
    CHECK(world.mover(driver)->vehicle == wreck);
    CHECK(at(driver) == at(wreck));
    CHECK((world.flags(world.slot(driver)) & (kInVehicle | kHidden)) == (kInVehicle | kHidden));
    for (const auto id : {first, second, third}) {
        CHECK(sim.place_free(id, at(id), 0));
        CHECK_FALSE(world.mover(id)->vehicle);
        CHECK((world.flags(world.slot(id)) & (kInVehicle | kHidden | kUnplaced)) == 0);
    }
    CHECK(distance_xy(at(first), at(second)) >= 40);
    CHECK(distance_xy(at(first), at(third)) >= 40);
    CHECK(distance_xy(at(second), at(third)) >= 40);

    // Not a continuous push away from traffic or a rewrite of a script's later placements.
    const Vec3 clear{500, 300, 0};
    sim.execute(cmd::RemoveEnclosedPerson{wreck});
    sim.execute(cmd::SetPosition{driver, clear});
    sim.execute(cmd::SetPosition{first, at(wreck)});
    sim.tick();
    CHECK(at(driver) == clear);
    CHECK(at(first) == at(wreck));
}

TEST_CASE("sim freeplay: direct enclosure release respects real and explicit casualty positions") {
    SimSetup setup;
    setup.freeplay = true;
    Simulation sim(test::flat_map(), setup);
    const auto& world = sim.world();
    const auto wreck = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "", {}, 0, kNoPlayer, true});
    const auto patient = world.next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, kNoPlayer, true});
    const auto slot = world.slot(patient);
    sim.execute(cmd::InjurePerson{patient});
    sim.execute(cmd::SetEnclosedPerson{wreck, patient});
    REQUIRE(world.mover(wreck)->enclosed_person == patient);
    const Vec3 crash{800, 0, 0};

    SUBCASE("the wreck supplies the first position, then the patient moves clear") {
        sim.execute(cmd::SetPosition{wreck, crash});
        sim.execute(cmd::RemoveEnclosedPerson{wreck});
        CHECK((world.flags(slot) & (kHidden | kInVehicle | kUnplaced)) == 0);
        CHECK(world.position(slot) == crash);
        sim.tick();
        CHECK(distance_xy(world.position(slot), crash) <= 400);
        CHECK(sim.place_free(patient, world.position(slot), 0));
    }
    SUBCASE("an unplaced wreck cannot supply a position") {
        sim.execute(cmd::RemoveEnclosedPerson{wreck});
        sim.tick();
        CHECK((world.flags(slot) & kUnplaced) != 0);
    }
    SUBCASE("an explicit height inside the vehicle bounds survives the placement check") {
        sim.execute(cmd::SetPosition{wreck, crash});
        sim.execute(cmd::RemoveEnclosedPerson{wreck});
        const Vec3 raised{crash.x, crash.y, 40};
        sim.execute(cmd::SetPosition{patient, raised});
        sim.tick();
        CHECK(world.position(slot) == raised);
    }
}

TEST_CASE("sim freeplay: accident layouts keep clear casualties and move only those overlapping vehicles") {
    auto setup = casualty_setup();
    setup.freeplay_params->events.front().name = "EFPEventCarAccident";
    setup.vehicle_sizes["wreck"] = {360, 96};
    setup.person_traits = [](const model::MapObject& o) {
        model::PersonTraits traits;
        traits.injured = o.name != "ccard_2";
        return traits;
    };
    auto map = test::flat_map();
    const auto place = [&](model::MapObjectKind kind, const char* name, Vec3 point) {
        auto& o = map.objects.emplace_back();
        o.id = static_cast<std::uint32_t>(map.objects.size());
        o.kind = kind;
        o.name = name;
        o.position = point;
        return ObjectId{o.id};
    };
    const auto wreck = place(model::MapObjectKind::Vehicle, "ccar_2", {});
    map.objects.back().prototype = "wreck";
    map.objects.back().rotation = rotation_z(kPi / 2);
    map.objects.back().object_flags = 16; // towable, no OF_PERSON_ENCLOSED
    map.objects.back().linked_object = "ccarp_2a";
    const Vec3 blocked{0, 135, 0}, clear{-110, 0, 5};
    const auto patient = place(model::MapObjectKind::Person, "ccarp_2a", blocked);
    const auto roadside = place(model::MapObjectKind::Person, "ccarp_2b", clear);
    const auto pinned = place(model::MapObjectKind::Person, "ccarp_2c", {});
    map.objects.back().object_flags = 1u << 31; // OF_BLOCKED
    const auto bystander = place(model::MapObjectKind::Person, "ccard_2", {0, -40, 0});
    const auto scenery = place(model::MapObjectKind::Vehicle, "ccard_2", {140, 135, 0});
    map.objects.back().linked_object = "ccarp_2b"; // stray link, no recovery flags
    Simulation sim(map, setup);
    const auto& world = sim.world();
    const auto at = [&](ObjectId id) { return world.position(world.slot(id)); };
    for (int i = 0; i < 30 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    CHECK((sim.object_flags(wreck) & 17u) == 16u);
    CHECK((sim.object_flags(scenery) & 17u) == 0);
    for (const auto id : {patient, roadside}) {
        CHECK(sim.persons().find(id)->injured);
        CHECK_FALSE(world.mover(id)->vehicle);
        CHECK((world.flags(world.slot(id)) & (kInVehicle | kHidden)) == 0);
        CHECK(sim.place_free(id, at(id), 0));
    }
    CHECK(at(patient) != blocked);
    CHECK(distance_xy(at(patient), blocked) <= 400);
    CHECK(at(roadside) == clear);
    CHECK(at(pinned) == at(wreck));
    CHECK_FALSE(sim.persons().find(bystander)->injured);
    CHECK(at(bystander).y == -40);

    sim.execute(cmd::FinishFreeplayEvent{sim.freeplay_events().front().id, false, 0});
    const auto replacement = world.find_by_name("ccarp_2c");
    REQUIRE(replacement);
    CHECK(replacement != pinned);
    CHECK((sim.object_flags(replacement) & (1u << 31)) != 0);
}

TEST_CASE("sim freeplay: multi-wreck accidents separate shared casualty and extraction points") {
    auto setup = casualty_setup();
    setup.freeplay_params->events.front().name = "EFPEventCarAccident";
    auto map = test::flat_map();
    const auto place = [&](model::MapObjectKind kind, const char* name, Vec3 point) {
        auto& o = map.objects.emplace_back();
        o.id = static_cast<std::uint32_t>(map.objects.size());
        o.kind = kind;
        o.name = name;
        o.position = point;
        return ObjectId{o.id};
    };
    const auto car = place(model::MapObjectKind::Vehicle, "ccar_9", {});
    map.objects.back().object_flags = 17;
    map.objects.back().linked_object = "ccarp_9a";
    const auto van = place(model::MapObjectKind::Vehicle, "ccars_9", {500, 0, 0});
    map.objects.back().object_flags = 17;
    map.objects.back().linked_object = "ccarp_9b";
    const auto driver = place(model::MapObjectKind::Person, "ccarp_9a", {});
    const auto passenger = place(model::MapObjectKind::Person, "ccarp_9b", {});
    const Vec3 roadside{0, 100, 0};
    const auto first = place(model::MapObjectKind::Person, "ccarp_9c", roadside);
    const auto second = place(model::MapObjectKind::Person, "ccarp_9d", roadside);
    const auto inside = place(model::MapObjectKind::Person, "ccarp_9e", {});
    Simulation sim(map, setup);
    const auto& world = sim.world();
    const auto at = [&](ObjectId id) { return world.position(world.slot(id)); };
    for (int i = 0; i < 30 && sim.freeplay_events().empty(); ++i) sim.tick();
    REQUIRE(sim.freeplay_events().size() == 1);
    REQUIRE(world.mover(car)->enclosed_person == driver);
    REQUIRE(world.mover(van)->enclosed_person == passenger);
    CHECK(at(driver) == at(car));
    CHECK(at(passenger) == at(van));
    CHECK((at(first) == roadside || at(second) == roadside));
    for (const auto id : {first, second, inside}) {
        CHECK(sim.place_free(id, at(id), 0));
        CHECK(distance_xy(at(id), id == inside ? at(car) : roadside) <= 400);
        CHECK_FALSE(world.mover(id)->vehicle);
    }
    CHECK(distance_xy(at(first), at(second)) >= 45);
    CHECK(distance_xy(at(first), at(inside)) >= 45);
    CHECK(distance_xy(at(second), at(inside)) >= 45);

    const auto a = at(first), b = at(second);
    sim.execute(cmd::RemoveEnclosedPerson{car});
    sim.execute(cmd::SetPosition{driver, roadside});
    sim.tick();
    CHECK(at(first) == a);
    CHECK(at(second) == b);
    CHECK(world.mover(van)->enclosed_person == passenger);
    CHECK(sim.place_free(driver, at(driver), 0));
    for (const auto id : {first, second, inside}) CHECK(distance_xy(at(driver), at(id)) >= 45);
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
    map.objects.back().object_flags = 17; // enclosed and transportable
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
    const auto outside = sim.world().position(sim.world().slot(ObjectId{2}));
    CHECK(sim.place_free(ObjectId{2}, outside, 0));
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
    CHECK(sim.world().position(sim.world().slot(next)) == outside);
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

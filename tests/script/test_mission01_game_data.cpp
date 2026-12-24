// Run the installed campaign script through a real local client and the integrated server.
#include "oe/net/client.hpp"
#include "oe/server/server.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <vector>

using namespace oe;

TEST_CASE("campaign: Mission 01 guided rescue with teleports and direct commands" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs.add_mount("base", std::move(*base));
    server::ServerOptions options;
    options.map = "Maps/m01.e4m";
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    auto& server = **created;
    auto [mine, theirs] = net::make_local_connection();
    server.connect(std::move(theirs), true);
    net::GameClient client(std::move(mine), "host");
    auto& s = server.simulation();
    const auto& world = s.world();
    using Kind = sim::MissionCall::Kind;
    const auto step = [&] {
        server.step();
        REQUIRE(client.update());
    };
    step();
    REQUIRE(s.mission_status().active);
    for (int i = 0; i < 30; ++i) s.tick();
    step();
    CHECK(s.script_audio().soundtrack == "1");
    CHECK(client.navigator().ambulance_blink);
    REQUIRE_FALSE(s.messages().empty());
    CHECK(s.messages().back().kind == sim::MessageKind::HintWindow);
    CHECK_FALSE(s.messages().back().text.empty());
    s.execute(sim::cmd::SetGameSpeed{0});
    s.execute(sim::cmd::SetMissionUpdateOnPause{true});
    const auto updates = s.mission_calls_made(Kind::Update);
    const auto time = s.mission_time();
    s.tick();
    CHECK(s.mission_time() == time);
    CHECK(s.mission_calls_made(Kind::Update) == updates + 1);
    s.execute(sim::cmd::SetMissionUpdateOnPause{false});
    s.execute(sim::cmd::SetGameSpeed{1});
    net::NavigatorReport report;
    report.window_open = report.ambulance_window_open = true;
    client.send(report);
    step();
    CHECK(s.mission_calls_made(Kind::BrowserOpened) == 1);
    CHECK_FALSE(client.navigator().blinking_vehicles.empty());
    report.selected_vehicle = "RTW";
    client.send(report);
    step();
    CHECK(s.mission_calls_made(Kind::BrowserClicked) == 1);
    CHECK(client.navigator().target_blink);
    report.crew_count = 2;
    client.send(report);
    step();
    CHECK(s.mission_calls_made(Kind::BrowserOpened) == 1);
    CHECK(s.mission_calls_made(Kind::BrowserClicked) == 1);
    net::CallUnit call;
    call.service = 2;
    call.unit = "RTW";
    const auto ambulance = world.next_id();
    client.send(call);
    step();
    REQUIRE(world.exists(ambulance));
    CHECK(std::ranges::any_of(s.sounds(), [&](const auto& sound) {
        return sound.loop && sound.positional && sound.object == ambulance &&
               sound.path == "mod:Audio/FX/sirens/Emsiren04.wav";
    }));
    CHECK(s.mission_calls_made(Kind::SquadVehicleArrived) == 1);
    CHECK_FALSE(client.navigator().target_blink);
    report.jump_to_entry = true;
    client.send(report);
    step();
    client.command(sim::cmd::SetSelected{ambulance, true});
    step();
    CHECK(s.mission_calls_made(Kind::JumpToEntry) == 1);
    CHECK(s.mission_calls_made(Kind::UnitSelected) == 1);
    const auto at = [&](sim::ObjectId id) { return world.position(world.slot(id)); };
    const auto until = [&](auto done, int ticks = 600) {
        while (!done() && ticks-- > 0) s.tick();
        return done();
    };
    bool fail = false, medical = false;
    SUBCASE("two civilian deaths end the mission") { fail = true; }
    SUBCASE("first patient guidance") { medical = true; }
    SUBCASE("rescue") {}
    if (fail) {
        s.execute(sim::cmd::KillPerson{world.find_by_name("Injured")});
        s.execute(sim::cmd::KillPerson{world.find_by_name("Injured2")});
        REQUIRE(until([&] { return s.mission_status().result == sim::MissionResult::Failed; }, 40));
        return;
    }
    const auto teleport = [&](sim::ObjectId id, Vec3 point) {
        s.execute(sim::cmd::ClearActions{id});
        s.execute(sim::cmd::SetPosition{id, point});
    };
    // Exercise the same EmptyCar order as the command-bar button. The first
    // ambulance must still be identifiable in the passengers' post callbacks.
    const auto first_crew = world.mover(ambulance)->passengers;
    REQUIRE(first_crew.size() == 2);
    teleport(ambulance, {-1200, 200, -780});
    REQUIRE(s.is_in_trigger("target_church", at(ambulance)));
    for (int i = 0; i < 10; ++i) s.tick();
    step();
    CHECK(client.navigator().action_name == "EmptyCar");
    CHECK(std::ranges::none_of(s.sounds(), [&](const auto& sound) { return sound.object == ambulance; }));
    client.send(net::Order{{ambulance}, "EmptyCar", {}, true, 0});
    step();
    CHECK(std::ranges::any_of(s.sounds(), [](const auto& sound) {
        return sound.path.find("/voices/woman/0/") != std::string::npos;
    }));
    REQUIRE(until([&] { return world.mover(ambulance)->passengers.empty(); }, 150));
    client.command(sim::cmd::SetSelected{ambulance, false});
    client.command(sim::cmd::SetSelected{first_crew.front(), true});
    step();
    for (int i = 0; i < 120; ++i) s.tick();
    step();
    CHECK_FALSE(client.navigator().ambulance_blink);
    CHECK((world.flags(world.slot(world.find_by_name("Injured2"))) & sim::kHighlighted) != 0);
    if (medical) {
        const auto patient = world.find_by_name("Injured2");
        const auto doctor = first_crew.front(), team = first_crew.back();
        teleport(doctor, at(patient));
        s.execute(sim::cmd::Heal{doctor, patient});
        REQUIRE(until([&] { return s.persons().find(patient)->stable; }, 2400));
        client.command(sim::cmd::SetSelected{doctor, false});
        client.command(sim::cmd::SetSelected{team, true});
        step();
        step();

        CHECK(client.navigator().action_name == "Lift");
        teleport(team, at(patient));
        net::Click target{};
        target.target = patient;
        target.position = at(patient);
        (void)client.take_order_results();
        client.send(net::Order{{team}, "Lift", target});
        step();
        const auto replies = client.take_order_results();
        REQUIRE(replies.size() == 1);
        CHECK(replies.front().deselect.empty());
        CHECK(std::ranges::any_of(s.sounds(), [](const auto& sound) {
            return !sound.positional && sound.path.find("/voices/man/2/") != std::string::npos;
        }));
        REQUIRE(until([&] { return s.persons().find(patient)->carried_by == team; }, 300));
        for (int i = 0; i < 10; ++i) s.tick();
        teleport(team, at(ambulance));
        target.target = ambulance;
        target.position = at(ambulance);
        client.send(net::Order{{team}, "EnterCar", target});
        step();
        REQUIRE(until([&] { return !world.mover(ambulance)->transports.empty(); }, 300));
        for (int i = 0; i < 10; ++i) s.tick();
        // The next instruction must react to selecting the doctor alone.
        const auto seq = s.messages().back().seq;
        client.command(sim::cmd::SetSelected{team, false});
        client.command(sim::cmd::SetSelected{doctor, true});
        step();
        step();
        CHECK(s.messages().back().seq > seq);
        return;
    }
    const auto plank = world.find_by_name("Plank");
    REQUIRE(plank);
    report = {};
    report.window_open = report.fire_window_open = true;
    report.selected_vehicle = "RW";
    client.send(report);
    step();
    CHECK(s.mission_calls_made(Kind::BrowserOpened) == 2);
    CHECK(s.mission_calls_made(Kind::BrowserClicked) == 2);
    const auto rw = world.next_id();
    net::CallUnit engine;
    engine.unit = "RW";
    client.send(engine);
    step();
    REQUIRE(world.mover(rw));
    CHECK(std::ranges::any_of(s.sounds(), [&](const auto& sound) {
        return sound.loop && sound.positional && sound.object == rw &&
               sound.path == "mod:Audio/FX/sirens/Emsiren01.wav";
    }));
    REQUIRE_FALSE(world.mover(rw)->passengers.empty());
    const auto ff = world.mover(rw)->passengers.front();
    // Shorten the journeys to each work site. The mission still receives normal action
    // callbacks, and the vehicle drives back to base with the patient aboard.
    teleport(rw, {-900, 600, -780});
    s.execute(sim::cmd::LeaveVehicle{ff});
    for (int i = 0; i < 50; ++i) s.tick();
    const auto original = at(plank);
    teleport(ff, {original.x + 450, original.y, original.z});
    CHECK((s.object_flags(plank) & 32u) != 0);
    net::Click click{};
    click.target = plank;
    click.position = at(plank);
    click.scenery = true;
    client.send(net::Order{{ff}, "Pull", click});
    step();
    REQUIRE(until([&] { return world.mover(ff)->pulling == plank; }, 240));
    step();
    const auto snap = client.view().newest;
    REQUIRE(snap);
    REQUIRE(snap->find(plank));
    CHECK(snap->find(plank)->position != original);
    CHECK(snap->script_audio.soundtrack == "1");
    CHECK(std::ranges::any_of(snap->sounds, [](const auto& sound) {
        return sound.path.ends_with("/HINT_M01_CAUTION.wav");
    }));
    CHECK(s.is_mission_timer_started("cs0"));
    client.command(sim::cmd::SetSelected{first_crew.front(), false});
    client.command(sim::cmd::SetSelected{ff, true});
    step();
    step();
    net::Click ground{};
    ground.position = {original.x + 450, original.y, original.z};
    const auto grabbed = at(plank);
    client.send(net::Order{{ff}, "MoveTo", ground});
    step();
    REQUIRE(until([&] { return at(ff).x > original.x + 250; }, 180));
    step();
    REQUIRE(client.view().newest->find(plank));
    CHECK(client.view().newest->find(plank)->position != grabbed);
    client.send(net::Order{{ff}, "StopPull", {}, true, 0});
    step();
    CHECK(until([&] { return !world.mover(ff)->pulling; }, 30));
    const auto trapped = world.find_by_name("Injured");
    REQUIRE(trapped);
    teleport(ff, at(trapped));
    net::Click victim{};
    victim.target = trapped;
    victim.position = at(trapped);
    client.send(net::Order{{ff}, "Lift", victim});
    step();
    client.command(sim::cmd::SetSelected{ff, false});
    step();
    REQUIRE(until([&] { return s.persons().find(trapped)->carried_by == ff; }, 180));
    client.command(sim::cmd::SetSelected{ff, true});
    client.send(net::RequestCommandBar{{ff}});
    client.send(net::RequestPointer{{ff}, {}, victim});
    step();
    REQUIRE(client.view().newest->find(ff));
    CHECK(client.view().newest->find(ff)->patient == trapped);
    const auto heap = world.find_by_name("Heap");
    const auto barrel = world.find_by_name("Barrel");
    REQUIRE(heap);
    REQUIRE(barrel);
    REQUIRE(until([&] { return s.mission_status().cutscene; }));
    const auto ignitions = s.mission_calls_made(Kind::StartBurning);
    const auto burning = until([&] { return s.fire().is_burning(heap); }, 500);
    CAPTURE(s.mission_calls_made(Kind::Collision));
    CAPTURE(s.mission_calls_made(Kind::StartBurning));
    CAPTURE(s.mission_counter("Injured Persons"));
    CAPTURE(s.mission_counter("Civil deaths"));
    REQUIRE(burning);
    REQUIRE(s.mission_calls_made(Kind::Collision) > 0);
    // Particle effects are not drawn yet; starting one draws no mission ring in their place.
    CHECK((world.flags(world.slot(world.find_by_name("Sparks"))) & sim::kHighlighted) == 0);
    CHECK_FALSE(s.mission_status().cutscene);
    REQUIRE(until([&] { return s.mission_calls_made(Kind::StartBurning) > ignitions; }));
    REQUIRE(until([&] { return s.has_mission_objective("EXTINGUISH_FIRES"); }));
    s.execute(sim::cmd::UnloadPerson{ff});
    REQUIRE(until([&] { return !s.persons().find(trapped)->carried_by; }, 100));
    const auto hydrant = world.find_by_name("hydrant01");
    REQUIRE(s.is_hydrant(hydrant));
    teleport(ff, at(rw));
    s.execute(sim::cmd::GetEquipment{ff, rw, model::kEquipFireHose});
    REQUIRE(until([&] { return s.equipment(ff) == model::kEquipFireHose; }, 50));
    teleport(ff, at(hydrant));
    s.execute(sim::cmd::ConnectHose{ff, hydrant});
    REQUIRE(s.hose_of(ff));
    teleport(ff, {-1650, 1000, -780});
    for (const auto target : {heap, barrel}) {
        sim::cmd::ExtinguishAction spray;
        spray.object = ff;
        spray.target = target;
        spray.point = at(target);
        spray.rate = 3.33f;
        spray.agent = sim::Agent::WaterSpray;
        spray.insert = sim::ActionInsert::NewList;
        s.execute(spray);
        REQUIRE(until([&] { return !s.fire().is_burning(target); }));
        REQUIRE(s.hose_of(ff));
    }
    REQUIRE(until([&] { return s.is_mission_objective_accomplished("EXTINGUISH_FIRES"); }, 50));
    std::vector<sim::ObjectId> patients;
    for (const auto& person : s.persons().all()) {
        if (person.injured && !person.dead) patients.push_back(person.id);
    }
    REQUIRE(patients.size() == 3);
    auto rtw = ambulance;

    for (const auto patient : patients) {
        CAPTURE(patient.value);
        if (!world.exists(rtw)) {
            rtw = world.next_id();
            client.send(call);
            step();
        }
        REQUIRE(world.mover(rtw));
        const auto crew = rtw == ambulance ? first_crew : world.mover(rtw)->passengers;
        REQUIRE(crew.size() == 2);
        const auto doctor = crew[0], team = crew[1];
        teleport(rtw, {-1800, 200, -780});
        if (rtw != ambulance) client.send(net::Order{{rtw}, "EmptyCar", {}, true, 0});
        step();
        REQUIRE(until([&] { return world.mover(rtw)->passengers.empty(); }, 150));
        teleport(doctor, at(patient));
        s.execute(sim::cmd::Heal{doctor, patient});
        REQUIRE(until([&] { return s.persons().find(patient)->stable; }, 2400));
        teleport(team, at(patient));
        s.execute(sim::cmd::Lift{team, patient});
        REQUIRE(until([&] { return s.persons().find(patient)->carried_by == team; }, 300));
        teleport(team, at(rtw));
        s.execute(sim::cmd::EnterVehicle{team, rtw});
        REQUIRE(until([&] { return !world.mover(rtw)->transports.empty(); }, 300));
        CHECK(world.mover(rtw)->transports.front() == patient);

        s.execute(sim::cmd::ReturnToBase{rtw});
        REQUIRE(until([&] { return !world.exists(rtw); }, 900));
        CHECK_FALSE(world.exists(patient));
    }
    REQUIRE(until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 50));
    CHECK(s.default_message_group() == "2");
    CHECK(s.all_mission_objectives_accomplished());
    CHECK(s.is_mission_objective_accomplished("TRANSPORT_INJURED"));
}

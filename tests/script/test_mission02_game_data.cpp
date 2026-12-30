#include "patrol_mission.hpp"

#include <cmath>

using namespace oe;

namespace {

void tyre_yard(test_campaign::Scene& scene) {
    auto& s = scene.s;
    const auto& world = scene.world;
    auto& client = scene.client;
    const auto until = [&](auto done, int ticks = 600) { return scene.until(done, ticks); };
    const auto advance = [&](int ticks) {
        while (ticks-- > 0) s.tick();
        scene.step();
    };
    const auto order = [&](sim::ObjectId who, const char* command, sim::ObjectId target) {
        net::Click click{};
        click.target = target;
        click.position = scene.at(target);
        client.send(net::Order{{who}, command, click, who == target});
        scene.step();
    };
    const auto dispatch = [&](net::CallUnit call) {
        const auto id = world.next_id();
        client.send(call);
        scene.step();
        REQUIRE(world.mover(id));
        return id;
    };
    advance(20);
    CHECK(s.script_audio().soundtrack == "2");
    CHECK(client.navigator().fire_blink);
    REQUIRE(s.has_mission_objective("EXTINGUISH_FIRES"));
    REQUIRE(s.has_mission_objective("TRANSPORT_INJURED"));
    net::NavigatorReport report;
    report.window_open = report.fire_window_open = true;
    client.send(report);
    scene.step();
    advance(12);
    CHECK(!client.navigator().blinking_vehicles.empty());
    report.selected_vehicle = "GTF";
    client.send(report);
    scene.step();
    advance(12);
    CHECK(client.navigator().blinking_vehicles.empty());
    net::CallUnit engine;
    engine.unit = "GTF";
    engine.crew_chosen = true;
    engine.crew.assign(4, "FIREFIGHTERMASK");
    const auto gtf = dispatch(engine);
    const auto crew = world.mover(gtf)->passengers;
    REQUIRE(crew.size() == 4);
    const Vec3 parking{-1600, -350, -782};
    scene.teleport(gtf, {-1850, 100, -782});
    order(gtf, "EmptyCar", gtf);
    REQUIRE(until([&] { return world.mover(gtf)->passengers.empty(); }));
    for (auto ff : crew) order(ff, "GetFirehose", gtf);
    for (const auto ff : crew) REQUIRE(until([&] { return s.equipment(ff) == model::kEquipFireHose; }));
    CHECK_FALSE(s.is_mission_timer_started("CheckTutorialState"));
    for (auto ff : crew) order(ff, "AttachFireHose", gtf);
    for (const auto ff : crew) REQUIRE(until([&] { return s.hose_of(ff) != nullptr; }, 150));
    std::vector<sim::ObjectId> fires;
    s.fire().burning_objects(fires);
    REQUIRE(fires.size() >= 4);
    const auto hall = world.find_by_name("tireshall");
    REQUIRE(hall);
    // One team per fire, then reinforce the warehouse with the freed lines.
    std::vector<sim::ObjectId> targets(crew.size());
    for (int wave = 0; wave < 120 && !fires.empty(); ++wave) {
        for (std::size_t n = 0; n < crew.size(); ++n) {
            const auto ff = crew[n];
            if (targets[n] && s.fire().is_burning(targets[n]) && !world.mover(ff)->actions.empty()) continue;
            const auto id = wave && s.fire().is_burning(hall) ? hall : fires[n % fires.size()];
            targets[n] = id;
            order(ff, "Extinguish", id);
        }
        advance(20);
        s.fire().burning_objects(fires);
    }
    CAPTURE(fires.size());
    for (const auto ff : crew) CHECK_FALSE(s.persons().find(ff)->injured);
    REQUIRE(until([&] { return s.is_mission_objective_accomplished("EXTINGUISH_FIRES"); }, 50));
    // Return the first hose and send that firefighter through the unlocked
    // entrance. The office itself requires a click on its door child.
    const auto fireman = crew.front();
    order(fireman, "RemoveFirehose", gtf);
    REQUIRE(until([&] { return !s.hose_of(fireman); }));
    order(fireman, "GetAxe", gtf);
    REQUIRE(until([&] { return s.equipment(fireman) == model::kEquipFireAxe; }));
    const auto* building = s.unit(hall);
    REQUIRE(building);
    REQUIRE(building->entrance_door());
    const auto front = s.house_door_point(hall, building->entrance_door()->id, 60);
    REQUIRE(front);
    const auto door = std::ranges::find(building->doors, "office_door", &model::UnitDoor::name);
    REQUIRE(door != building->doors.end());
    const int child = door->id;
    REQUIRE(world.house_state(hall).doors.at(child).second);
    // An open cutaway accepts a floor click. EnterHouse is only offered
    // while the roof is still on.
    if (!(world.flags(world.slot(hall)) & sim::kRoofOff)) {
        order(fireman, "EnterHouse", hall);
        REQUIRE(until([&] { return world.mover(fireman)->house == hall; }));
    }
    const auto office = s.house_door_point(hall, child, 60);
    REQUIRE(office);
    net::Click floor{};
    floor.position = floor.floor = *office;
    client.send(net::Order{{fireman}, "MoveTo", floor});
    scene.step();
    REQUIRE(until([&] { return world.mover(fireman)->actions.empty(); }));
    REQUIRE(world.mover(fireman)->house == hall);
    REQUIRE(std::hypot(office->x - scene.at(fireman).x, office->y - scene.at(fireman).y) < 100);
    net::Click click{};
    click.scenery = true;
    click.position = click.floor = *office;
    click.target = hall;
    click.door = child;
    client.send(net::Order{{fireman}, "UseAxe", click});
    scene.step();
    REQUIRE(until([&] { return !world.house_state(hall).doors.at(child).second; }));
    CHECK(world.house_state(hall).doors.at(child).first);

    std::vector<sim::ObjectId> patients;
    for (const auto& person : s.persons().all()) {
        if (person.injured && !person.dead) patients.push_back(person.id);
    }
    REQUIRE(patients.size() == 3);
    // Masked crews can work in the smoke. Bring each casualty to the
    // ambulance before sending an unprotected doctor to treat them.
    order(fireman, "RemoveEquipment", fireman);
    REQUIRE(until([&] { return !s.equipment(fireman); }));
    const auto walk_outside = [&](sim::ObjectId who, Vec3 point) {
        net::Click ground{};
        ground.position = ground.floor = point;
        client.send(net::Order{{who}, "MoveTo", ground});
        scene.step();
        REQUIRE(until([&] {
            return !world.mover(who)->house && world.mover(who)->actions.empty();
        }));
    };
    net::CallUnit ambulance;
    ambulance.unit = "RTW";
    ambulance.service = 2;
    for (const auto patient : patients) {
        CAPTURE(patient.value);
        order(fireman, "Lift", patient);
        REQUIRE(until([&] { return s.persons().find(patient)->carried_by == fireman; }));
        walk_outside(fireman, {-1190, -350, -782});
        order(fireman, "UnloadPerson", fireman);
        REQUIRE(until([&] { return !s.persons().find(patient)->carried_by; }));
        REQUIRE_FALSE(world.mover(patient)->house);
        const auto rtw = dispatch(ambulance);
        const auto entry = scene.at(rtw);
        const auto medics = world.mover(rtw)->passengers;
        REQUIRE(medics.size() == 2);
        const auto doctor = medics.front(), team = medics.back();
        scene.teleport(rtw, parking);
        order(rtw, "EmptyCar", rtw);
        REQUIRE(until([&] { return world.mover(rtw)->passengers.empty(); }));
        order(doctor, "Heal", patient);
        REQUIRE(until([&] { return s.persons().find(patient)->stable; }, 3600));
        CHECK_FALSE(s.persons().find(doctor)->injured);
        walk_outside(doctor, {-1900, -500, -782});
        order(team, "Lift", patient);
        REQUIRE(until([&] { return s.persons().find(patient)->carried_by == team; }));
        const auto rear = s.door_point(rtw, model::DoorUse::Special, scene.at(team));
        REQUIRE(rear);
        order(team, "EnterCar", rtw);
        REQUIRE(until([&] { return !world.mover(rtw)->transports.empty(); }));
        CHECK(world.mover(rtw)->transports.front() == patient);
        scene.teleport(rtw, entry);
        order(rtw, "GoHome", rtw);
        REQUIRE(until([&] { return !world.exists(rtw); }, 1800));
        CHECK_FALSE(world.exists(patient));
    }
    REQUIRE(until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 50));
    CHECK(s.all_mission_objectives_accomplished());
    CHECK(s.mission_counter("Civil deaths") == 0);
}

} // namespace

TEST_CASE("campaign: Mission 02 tyre yard" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m02.e4m", tyre_yard);
}

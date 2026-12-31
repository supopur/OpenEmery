#include "patrol_rescue.hpp"
#include "base_dive.hpp"

#include <cmath>
#include <optional>

using namespace oe;

namespace {
using test_campaign::Scene;

// The same orders for several suspects, with all officers working at the same time.
void intercept(Scene& scene, const std::vector<sim::ObjectId>& suspects, sim::ObjectId officer) {
    const auto& world = scene.world;
    const auto getaway = world.find_by_name("terroristcar");
    REQUIRE(getaway);
    net::Click ground{};
    ground.position = ground.floor = scene.at(suspects.front());
    scene.client.send(net::Order{{officer}, "MoveTo", ground});
    scene.step();
    REQUIRE(scene.until([&] { return world.mover(getaway)->stopped_by_roadblock; }, 800));
    REQUIRE(world.mover(getaway)->passengers.size() == suspects.size());
    const auto stop = scene.at(getaway);
    struct Patrol {
        sim::ObjectId suspect, car, cop;
        Vec3 entry;
        bool escorting = false;
    };
    std::vector<Patrol> teams;
    for (const auto suspect : suspects) {
        REQUIRE(world.mover(suspect));
        net::CallUnit call;
        call.service = 1;
        call.unit = "STW";
        const auto car = world.next_id();
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(car));
        REQUIRE_FALSE(world.mover(car)->passengers.empty());
        teams.push_back({suspect, car, world.mover(car)->passengers.front(), scene.at(car)});
        // Clear the shared entry before requesting another patrol. Otherwise
        // the server queues it until the first car has driven off the lane.
        // Use the nearest open parking spot. Officers still need to reach a moving suspect.
        auto park = stop;
        park.x += teams.size() % 2 ? 270.f : -270.f;
        park.y += teams.size() <= 2 ? 180.f : -180.f;
        const auto bay = scene.s.nearest_free_place(car, park, world.mover(car)->heading, 2000);
        REQUIRE(bay);
        scene.teleport(car, *bay);
    }
    for (const auto& t : teams) {
        order(scene, t.car, "EmptyCar", t.car);
    }
    for (const auto& t : teams) {
        REQUIRE(scene.until([&] { return world.mover(t.car)->passengers.empty(); }, 180));
    }
    REQUIRE(scene.until([&] { return world.mover(getaway)->passengers.empty(); }, 180));
    for (const auto& t : teams) {
        order(scene, t.cop, "Arrest", t.suspect);
    }
    // Send each prisoner to the car as soon as the arrest finishes.
    // Leaving an officer standing in the line of fire until a different
    // pursuit ends can get that officer shot and release their prisoner.
    const auto deadline = scene.s.time() + 60;
    std::size_t chasing = teams.size();
    while (chasing && scene.s.time() < deadline) {
        scene.s.tick();
        for (auto& t : teams) {
            if (t.escorting) continue;
            const auto* cop = world.mover(t.cop);
            if (cop->linked != t.suspect && !cop->actions.empty()) continue;
            CAPTURE(t.suspect.value);
            REQUIRE_FALSE(scene.s.persons().find(t.cop)->injured);
            REQUIRE(cop->linked == t.suspect);
            order(scene, t.cop, "PutInCar", t.car);
            t.escorting = true;
            --chasing;
        }
    }
    REQUIRE(chasing == 0);
    for (const auto& t : teams) {
        CAPTURE(t.suspect.value);
        REQUIRE(scene.until([&] {
            return world.mover(t.suspect)->vehicle == t.car || world.mover(t.cop)->actions.empty();
        }, static_cast<int>(75 / scene.s.dt())));
        CAPTURE(scene.s.persons().find(t.cop)->injured);
        CAPTURE(world.mover(t.cop)->linked.value);
        CAPTURE(scene.at(t.cop).x);
        CAPTURE(scene.at(t.cop).y);
        CAPTURE(scene.at(t.car).x);
        CAPTURE(scene.at(t.car).y);
        REQUIRE(world.mover(t.suspect)->vehicle == t.car);
        scene.teleport(t.car, scene.exit.value_or(t.entry));
        order(scene, t.car, "GoHome", t.car);
        REQUIRE(scene.until([&] { return !world.exists(t.car); }, 900));
        REQUIRE_FALSE(world.exists(t.suspect));
    }
}

// These scenarios place every responder at its work site and force the casualty transports,
// fires and air drops (rescue_mission.hpp). Crane, diver, shears and bridge work are orders.
void rescue_swimmers(Scene& scene, std::size_t expected) {
    std::vector<sim::ObjectId> people;
    for (const auto& p : scene.s.persons().all()) {
        if (p.drowning() && !(scene.world.flags(scene.world.slot(p.id)) & sim::kHidden)) people.push_back(p.id);
    }
    REQUIRE(people.size() == expected);
    for (const auto id : people) {
        CAPTURE(scene.world.name(scene.world.slot(id)));
        const auto diver = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", id);
        order(scene, diver, "Lift", id);
        REQUIRE(scene.until([&] { return scene.s.persons().find(id)->carried_by == diver; }, 180));
        const auto shore = scene.s.grid().nearest_passable(sim::MoverClass::Squad, scene.at(diver), 4000);
        REQUIRE(shore);
        scene.teleport(diver, *shore);
        order(scene, diver, "UnloadPerson", diver);
        REQUIRE(scene.until([&] { return !scene.s.persons().find(id)->carried_by; }, 60));
    }
}

void recover_wrecks(Scene& scene, std::initializer_list<const char*> names) {
    auto& s = scene.s;
    auto& world = scene.world;
    net::CallUnit call;
    call.service = 3;
    call.unit = "FGRR";
    const auto crane = world.next_id();
    scene.client.send(call);
    scene.step();
    REQUIRE(world.mover(crane));
    for (const auto* name : names) {
        CAPTURE(std::string(name));
        const auto wreck = world.find_by_name(name);
        REQUIRE(wreck);
        const auto site = scene.at(wreck);
        CAPTURE(s.inside_water(wreck));
        CAPTURE(s.is_submergible(site));
        if (s.is_submergible(site)) {
            const auto diver = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", wreck);
            net::Click dive{};
            dive.position = site;
            scene.client.send(net::Order{{diver}, "Dive", dive, false});
            scene.step();
            REQUIRE_FALSE(world.mover(diver)->actions.empty());
            check_base_dive(scene, diver);
            REQUIRE(world.mover(diver)->actions.empty());
        }
        REQUIRE((s.object_flags(wreck) & 2048) != 0);
        // A road can run over a submerged wreck. Place the whole crane on dry ground,
        // using the deck's elevation as the initial hint instead of the wreck's depth.
        const Vec3 above{site.x, site.y, s.ground_height(site.x, site.y)};
        const auto bank = s.free_places(crane, {&above, 1}, above, world.mover(crane)->heading,
                                        sim::kCraneReach, 0, 0, true).front();
        REQUIRE(bank);
        scene.teleport(crane, *bank);
        REQUIRE_FALSE(s.inside_water(crane));
        order(scene, crane, "LiftWithCrane", wreck);
        REQUIRE(scene.until([&] { return world.mover(wreck)->loaded_on == crane; }, 1200));
        net::Click drop{};
        auto dest = scene.at(crane);
        dest.y += 500;
        // The nearest free ground to `dest` where the load fits beside the crane and the scenery.
        std::optional<Vec3> clear;
        for (int ring = 0; ring < 12 && !clear; ++ring) {
            for (int i = 0; i < 16 && !clear; ++i) {
                const float turn = static_cast<float>(i) * 0.3927f, out = static_cast<float>(ring) * 100;
                const auto at = s.grid().nearest_passable(
                    sim::MoverClass::SquadCar, {dest.x + out * std::cos(turn), dest.y + out * std::sin(turn), dest.z}, 100);
                if (!at) continue;
                // A driveable cell can still lie inside the authored water volume. Test the
                // actual ground click that DropWithCrane.script will receive from the server.
                const Vec3 point{at->x, at->y, s.ground_height_near({at->x, at->y, dest.z})};
                if (!s.water_at(point, false) && !s.water_at(point) && s.crane_can_drop(crane, point)) clear = point;
            }
        }
        REQUIRE(clear);
        drop.position = *clear;
        CHECK_FALSE(s.water_at(drop.position, false));
        CAPTURE(drop.position.x);
        CAPTURE(drop.position.y);
        CAPTURE(drop.position.z);
        (void)scene.client.take_order_results();
        scene.client.send(net::Order{{crane}, "DropWithCrane", drop, false});
        scene.step();
        const auto replies = scene.client.take_order_results();
        REQUIRE(replies.size() == 1);
        REQUIRE(replies.front().drop_current);
        REQUIRE_FALSE(world.mover(crane)->actions.empty());
        INFO("crane at " << scene.at(crane).x << ", " << scene.at(crane).y << ", " << scene.at(crane).z
             << " clearance " << s.crane_can_drop(crane, drop.position)
             << " actions " << world.mover(crane)->actions.size());
        REQUIRE(scene.until([&] { return !world.mover(wreck)->loaded_on; }, 1200));
        CHECK_FALSE(s.inside_water(wreck));
    }
}

void clear_scene(Scene& scene) {
    force_extinguish(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
    force_transport(scene, "RTW");
    victory(scene);
}
} // namespace

TEST_CASE("campaign: Mission 07 mine rescue objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m07.e4m", [](Scene& scene) {
        use_switches(scene, {"signal1", "signal2", "signal3"});
        recover_wrecks(scene, {"lorrySea"});
        force_release(scene, true);
        clear_scene(scene);
    });
}

TEST_CASE("campaign: Mission 13 bridge rescue objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m13.e4m", [](Scene& scene) {
        auto& s = scene.s;
        recover_wrecks(scene, {"waterwreck3", "waterwreck4"});
        force_release(scene, true);
        rescue_swimmers(scene, 2);
        net::CallUnit call;
        call.service = 3;
        call.unit = "FGRB";
        const auto pontoon = scene.world.next_id();
        scene.client.send(call);
        scene.step();
        REQUIRE(scene.world.mover(pontoon));
        REQUIRE(s.bridge_points().size() == 1);
        const auto& site = s.bridge_points().front();
        const auto bank = s.grid().nearest_passable(sim::MoverClass::SquadCar, site.start, 400);
        REQUIRE(bank);
        scene.teleport(pontoon, *bank);
        net::Click click{};
        click.position = site.centre;
        // The middle of this river is over 400 below the bridge at the bed.
        // A surface click is in range for installation, a riverbed click is not.
        const auto water = s.water_height(click.position.x, click.position.y);
        REQUIRE(water);
        click.position.z = *water;
        CHECK(site.distance_to_span(click.position) < 300);
        Vec3 bed = click.position;
        bed.z = s.ground_height_near(bed);
        CHECK(site.distance_to_span(bed) > 300);
        scene.client.send(net::Order{{pontoon}, "Install", click, false});
        scene.step();
        REQUIRE_FALSE(scene.world.mover(pontoon)->actions.empty());
        REQUIRE(scene.until([&] { return s.is_mission_timer_started("Cutscene"); }, 300));
        CHECK(s.bridge_layer_empty(pontoon));
        CHECK_FALSE(s.bridge_point_free(site));
        CHECK(s.grid().passable(sim::MoverClass::SquadCar, site.centre.x, site.centre.y));
        REQUIRE(scene.until([&] { return s.mission_status().cutscene; }, 200));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 800));
        clear_scene(scene);
    });
}

TEST_CASE("campaign: Mission 14 derailment rescue objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m14.e4m", [](Scene& scene) {
        const auto house = scene.world.find_by_name("virtual_house");
        const auto person = scene.world.find_by_name("person_bridge");
        REQUIRE(house);
        REQUIRE(person);
        const auto pad = scene.s.jumppad_target(house);
        REQUIRE(pad);
        const auto ff = force_spawn(scene, "mod:Prototypes/Persons/Fire Department/firefightermask.e4p", house);
        scene.teleport(ff, *pad);
        scene.s.execute(sim::cmd::SetEquipment{ff, model::kEquipJumppad});
        order(scene, ff, "UseJumppad", house);
        REQUIRE(scene.until([&] { return !scene.world.mover(person)->house; }, 180));
        recover_wrecks(scene, {"waggon_slide", "loc"});
        const auto part = scene.world.find_by_name("waggon_slide_part1");
        REQUIRE(part);
        REQUIRE(scene.until([&] { return !(scene.world.flags(scene.world.slot(part)) & sim::kHidden); }, 100));
        force_release(scene, true);
        rescue_swimmers(scene, 4);
        REQUIRE(scene.until([&] { return scene.s.mission_status().cutscene; }, 300));
        const auto carriage = scene.world.find_by_name("waggon_fall");
        REQUIRE(carriage);
        // The script waits for a real impact before it starts the second
        // camera transition. The river follows an open centreline here.
        bool floated = false;
        const auto completed = scene.until([&] {
            if (const auto* body = scene.s.physics().find(carriage)) floated |= body->floating;
            return !scene.s.mission_status().cutscene;
        }, 800);
        REQUIRE(floated);
        REQUIRE(completed);
        clear_scene(scene);
    });
}

TEST_CASE("campaign: Mission 15 summit rescue objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m15.e4m", [](Scene& scene) {
        std::vector<sim::ObjectId> suspects;
        for (const auto& p : scene.s.persons().all()) {
            if (scene.world.name(scene.world.slot(p.id)) == "terrorist") suspects.push_back(p.id);
        }
        REQUIRE_FALSE(suspects.empty());
        force_air_drops(scene);
        const auto& paths = scene.s.paths();
        const auto route = std::ranges::find(paths, "path_terroristcar", &sim::Simulation::MapPath::name);
        REQUIRE(route != paths.end());
        REQUIRE(route->points.size() >= 2);
        const auto stop = route->points[1];
        const auto officer = scene.world.next_id();
        scene.s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "mod:Prototypes/Persons/Police/policeman_m.e4p",
                                        "", stop, 0, sim::kHostPlayer});
        scene.s.execute(sim::cmd::SetEquipment{officer, model::kEquipRoadblock});
        net::Click ground{};
        ground.position = ground.floor = stop;
        scene.client.send(net::Order{{officer}, "UseRoadBlock", ground});
        scene.step();
        REQUIRE(scene.until([&] { return scene.s.has_roadblock(); }, 120));
        intercept(scene, suspects, officer);
        force_release(scene, true);
        clear_scene(scene);
    });
}

#include "patrol_rescue.hpp"

using namespace oe;

namespace {
using test_campaign::Scene;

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
            REQUIRE(scene.until([&] { return world.mover(diver)->actions.empty(); }, 180));
        }
        REQUIRE((s.object_flags(wreck) & 2048) != 0);
        const auto bank = s.grid().nearest_passable(sim::MoverClass::SquadCar, site, sim::kCraneReach);
        REQUIRE(bank);
        scene.teleport(crane, *bank);
        order(scene, crane, "LiftWithCrane", wreck);
        REQUIRE(scene.until([&] { return world.mover(wreck)->loaded_on == crane; }, 120));
        net::Click drop{};
        auto dest = *bank;
        dest.y += 500;
        const auto clear = s.grid().nearest_passable(sim::MoverClass::SquadCar, dest, 600);
        REQUIRE(clear);
        drop.position = *clear;
        scene.client.send(net::Order{{crane}, "DropWithCrane", drop, false});
        scene.step();
        REQUIRE(scene.until([&] { return !world.mover(wreck)->loaded_on; }, 120));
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
        // Approach from beside the target so the scripted retreat has a direction.
        scene.teleport(ff, {pad->x + 100, pad->y, pad->z});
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
        REQUIRE(scene.until([&] { return !scene.s.mission_status().cutscene; }, 800));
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
        test_campaign::player_escort_all(scene, suspects);
        force_release(scene, true);
        clear_scene(scene);
    });
}

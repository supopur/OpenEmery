#include "patrol_rescue.hpp"

using namespace oe;

namespace {
using test_campaign::Scene;

void rescue_swimmers(Scene& scene, std::size_t expected) {
    std::vector<sim::ObjectId> people;
    for (const auto& p : scene.s.persons().all()) {
        if (p.drowning() && !(scene.world.flags(scene.world.slot(p.id)) & sim::kHidden)) people.push_back(p.id);
    }
    REQUIRE(people.size() == expected);
    for (const auto id : people) {
        CAPTURE(scene.world.name(scene.world.slot(id)));
        const auto diver = responder(scene, "mod:Prototypes/Persons/Fire Department/diver.e4p", id);
        scene.s.execute(sim::cmd::Lift{diver, id});
        REQUIRE(scene.until([&] { return scene.s.persons().find(id)->carried_by == diver; }, 60));
        scene.place(diver, {0, 0, scene.s.ground_height(0, 0)});
        scene.s.execute(sim::cmd::UnloadPerson{diver});
        REQUIRE(scene.until([&] { return !scene.s.persons().find(id)->carried_by; }, 60));
    }
}

void clear_scene(Scene& scene) {
    suppress(scene, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p");
    transport(scene, "RTW");
    victory(scene);
}
} // namespace

TEST_CASE("campaign: Mission 07 mine rescue" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m07.e4m", [](Scene& scene) {
        release_patients(scene);
        clear_scene(scene);
    });
}

TEST_CASE("campaign: Mission 13 bridge rescue" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m13.e4m", [](Scene& scene) {
        auto& s = scene.s;
        release_patients(scene);
        rescue_swimmers(scene, 2);
        net::CallUnit call;
        call.service = 3;
        call.unit = "FGRB";
        const auto pontoon = scene.world.next_id();
        scene.client.send(call);
        scene.step();
        REQUIRE(scene.world.mover(pontoon));
        scene.place(pontoon, {0, 0, s.ground_height(0, 0)});
        sim::cmd::PushLadder install;
        install.object = pontoon;
        install.op = sim::LadderOp::Install;
        s.execute(install);
        REQUIRE(scene.until([&] { return s.is_mission_timer_started("Cutscene"); }, 300));
        REQUIRE(scene.until([&] { return s.mission_status().cutscene; }, 200));
        REQUIRE(scene.until([&] { return !s.mission_status().cutscene; }, 800));
        clear_scene(scene);
    });
}

TEST_CASE("campaign: Mission 14 derailment rescue" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m14.e4m", [](Scene& scene) {
        release_patients(scene);
        rescue_swimmers(scene, 4);
        clear_scene(scene);
    });
}

TEST_CASE("campaign: Mission 15 summit rescue" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    test_campaign::run("Maps/m15.e4m", [](Scene& scene) {
        std::vector<sim::ObjectId> suspects;
        for (const auto& p : scene.s.persons().all()) {
            if (scene.world.name(scene.world.slot(p.id)) == "terrorist") suspects.push_back(p.id);
        }
        REQUIRE_FALSE(suspects.empty());
        water_drops(scene);
        scene.escort(suspects);
        release_patients(scene);
        clear_scene(scene);
    });
}

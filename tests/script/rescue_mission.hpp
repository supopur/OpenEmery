#pragma once

#include "patrol_mission.hpp"

#include "oe/model/unit.hpp"

#include <initializer_list>
#include <string>

namespace oe::test_campaign {

inline sim::ObjectId responder(Scene& scene, const char* prototype, sim::ObjectId target) {
    const auto id = scene.world.next_id();
    scene.s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, prototype, "", scene.at(target), 0,
                                    sim::kHostPlayer});
    REQUIRE(scene.world.mover(id));
    return id;
}

inline void use_switches(Scene& scene, std::initializer_list<const char*> names) {
    for (const auto* name : names) {
        INFO("switch " << name);
        const auto target = scene.world.find_by_name(name);
        REQUIRE(target);
        sim::cmd::PushOrder use;
        use.object = responder(scene, "mod:Prototypes/Persons/TEC/engineer.e4p", target);
        use.kind = sim::OrderKind::Use;
        use.target = target;
        scene.s.execute(use);
    }
}

// Keep the test focused on the script's transport and fire objectives. Dispatch
// real vehicles through the local client but skip travel, treatment and loading.
inline void transport(Scene& scene, const char* type) {
    auto& s = scene.s;
    const auto& world = scene.world;
    std::vector<sim::ObjectId> patients;
    for (const auto& p : s.persons().all()) {
        if (!p.injured && !p.dead) continue;
        const auto* mover = world.mover(p.id);
        if ((world.flags(world.slot(p.id)) & sim::kHidden) && !(mover && mover->house)) continue;
        patients.push_back(p.id);
    }
    CAPTURE(patients.size());
    REQUIRE_FALSE(patients.empty());
    for (const auto patient : patients) {
        CAPTURE(patient.value);
        CAPTURE(world.name(world.slot(patient)));
        const auto ambulance = world.next_id();
        net::CallUnit call;
        call.service = 2;
        call.unit = type;
        scene.client.send(call);
        scene.step();
        REQUIRE(world.mover(ambulance));
        s.execute(sim::cmd::AddTransport{ambulance, patient});
        REQUIRE(world.mover(patient)->vehicle == ambulance);
        scene.depart(ambulance);
        REQUIRE_FALSE(world.exists(patient));
    }
}

inline void suppress(Scene& scene, const char* prototype) {
    auto& s = scene.s;
    struct Target {
        sim::FireId fire;
        sim::ObjectId owner;
        Vec3 point;
    };
    std::vector<sim::ObjectId> engines;
    for (int pass = 0; pass < 100 && s.mission_status().result == sim::MissionResult::Running; ++pass) {
        std::vector<Target> targets;
        s.fire().for_each_burning([&](sim::FireId fire, sim::ObjectId owner, Vec3 point) {
            if (scene.world.exists(owner) && scene.world.kind(scene.world.slot(owner)) != sim::ObjectKind::Person)
                targets.push_back({fire, owner, point});
        });
        if (targets.empty()) break;
        for (std::size_t i = 0; i < 6; ++i) {
            const auto& target = targets[i % targets.size()];
            auto at = target.point;
            at.y += 900;
            at.x += static_cast<float>(i) * 100;
            at.z = s.ground_height(at.x, at.y);
            if (i == engines.size()) {
                engines.push_back(scene.world.next_id());
                s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, prototype, "", at, 0, sim::kHostPlayer});
                REQUIRE(scene.world.mover(engines[i]));
            }
            if (!scene.world.mover(engines[i])->actions.empty()) continue;
            scene.place(engines[i], at);
            sim::cmd::ExtinguishAction spray;
            spray.object = engines[i];
            spray.target = target.owner;
            spray.fire = target.fire;
            spray.mode = sim::ExtinguishMode::Cannon;
            s.execute(spray);
        }
        for (int i = 0; i < 20; ++i) s.tick();
    }
}

inline void victory(Scene& scene) {
    auto& s = scene.s;
    const bool won = scene.until([&] { return s.mission_status().result == sim::MissionResult::Succeeded; }, 60);
    std::string pending;
    for (const auto& obj : s.mission_objectives()) {
        if (!obj.accomplished) {
            pending += " ";
            pending += obj.key;
        }
    }
    INFO(pending);
    CAPTURE(s.mission_counter("Drowning"));
    CAPTURE(s.mission_counter("Injured Persons"));
    CAPTURE(s.mission_counter("Dead Persons"));
    CAPTURE(s.mission_counter("Burning Objects"));
    CAPTURE(s.mission_counter("Burning Houses"));
    CHECK(won);
}
} // namespace oe::test_campaign

#pragma once
// Forced setup for campaign checks. The force_ helpers change the world directly: they spawn
// free units and equipment, teleport them, load casualties and aim water without player orders,
// money, roster, travel or reachability. A scenario using them checks that the installed mission
// script reaches success once its conditions are met, not that a player can bring them about.

#include "player_patrol.hpp"

#include "oe/model/unit.hpp"

#include <initializer_list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace oe::test_campaign {

// A free unit appears at the target.
inline sim::ObjectId force_spawn(Scene& scene, const char* prototype, sim::ObjectId target) {
    const auto id = scene.world.next_id();
    scene.s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, prototype, "", scene.at(target), 0,
                                    sim::kHostPlayer});
    REQUIRE(scene.world.mover(id));
    return id;
}

// A free engineer appears on each switch and gets the player's Use order. The missions that use
// this light their switches at the start and switch the light off when the use counted.
inline void use_switches(Scene& scene, std::initializer_list<const char*> names) {
    std::vector<std::pair<const char*, sim::ObjectId>> switches;
    for (const auto* name : names) {
        INFO("switch " << name);
        const auto target = scene.world.find_by_name(name);
        REQUIRE(target);
        REQUIRE(scene.world.lights(target).special);
        const auto who = force_spawn(scene, "mod:Prototypes/Persons/TEC/engineer.e4p", target);
        order(scene, who, "Use", target);
        switches.emplace_back(name, target);
    }
    for (const auto& entry : switches) {
        INFO("switch " << entry.first);
        const auto target = entry.second;
        REQUIRE(scene.until([&] { return !scene.world.lights(target).special; }, 400));
    }
}

// Every injured or dead person goes straight into a freshly called ambulance, which leaves at
// once. No first aid, doctor, stretcher or walking.
inline void force_transport(Scene& scene, const char* type) {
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

// Burning outdoor places on anything but people, for failure messages; empty when there are none.
inline std::string outdoor_fires(const Scene& scene) {
    std::string burning;
    scene.s.fire().for_each_burning([&](sim::FireId id, sim::ObjectId owner, Vec3) {
        if (!scene.world.exists(owner) ||
            scene.world.kind(scene.world.slot(owner)) == sim::ObjectKind::Person) return;
        const auto f = scene.s.fire().fire(id);
        if (!f || f->inside) return;
        burning += " ";
        burning += scene.world.name(scene.world.slot(owner));
        burning += "/" + f->name + " " + std::to_string(f->temperature);
    });
    return burning;
}

// A free water bomber is teleported over each fire. The drop volume and area are the
// simulation's own; flight and refilling are skipped.
inline void force_air_drops(Scene& scene) {
    auto& s = scene.s;
    sim::ObjectId plane;
    for (int pass = 0; pass < 30; ++pass) {
        std::optional<Vec3> target;
        s.fire().for_each_burning([&](sim::FireId, sim::ObjectId owner, Vec3 point) {
            if (!target && scene.world.exists(owner) &&
                scene.world.kind(scene.world.slot(owner)) != sim::ObjectKind::Person) target = point;
        });
        if (!target) break;
        auto at = *target;
        at.z += 1500;
        if (!plane) {
            plane = scene.world.next_id();
            s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle,
                                      "mod:Prototypes/Vehicles/Fire Department/lf.e4p", "", at,
                                      0, sim::kHostPlayer});
            REQUIRE(scene.world.mover(plane));
        }
        scene.teleport(plane, at);
        sim::cmd::ExtinguishAction drop;
        drop.object = plane;
        drop.point = *target;
        drop.mode = sim::ExtinguishMode::Air;
        s.execute(drop);
        // The plane settles to its cruise height before the drop; it starts 1500 above the fire.
        REQUIRE(scene.until([&] { return scene.world.mover(plane)->actions.empty(); }, 200));
    }
    if (plane) s.execute(sim::cmd::Remove{plane});
    if (s.mission_status().result == sim::MissionResult::Running) {
        const auto left = outdoor_fires(scene);
        INFO("still burning after the drops:" << left);
        REQUIRE(left.empty());
    }
}

// Six free fire engines are teleported next to the fires and told to use their cannons.
inline void force_extinguish(Scene& scene, const char* prototype) {
    auto& s = scene.s;
    struct Target {
        sim::FireId fire;
        sim::ObjectId owner;
        Vec3 point;
    };
    std::vector<sim::ObjectId> engines;
    for (int pass = 0; pass < 200 && s.mission_status().result == sim::MissionResult::Running; ++pass) {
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
            scene.teleport(engines[i], at);
            sim::cmd::ExtinguishAction spray;
            spray.object = engines[i];
            spray.target = target.owner;
            spray.fire = target.fire;
            spray.mode = sim::ExtinguishMode::Cannon;
            s.execute(spray);
        }
        for (int i = 0; i < 20; ++i) s.tick();
    }
    if (s.mission_status().result == sim::MissionResult::Running) {
        const auto left = outdoor_fires(scene);
        INFO("still burning after the cannons:" << left);
        REQUIRE(left.empty());
    }
}

// The installed script reports success.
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

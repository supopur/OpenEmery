// Exercise the installed hijack script's guarded refuelling and hostage timers. Setup is forced:
// free units appear next to their targets, arrests, casualty loading and fire engines use direct
// commands, and prisoners are moved out of harm. It does not show that a player can win.
#include "oe/net/client.hpp"
#include "oe/server/server.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

using namespace oe;

TEST_CASE("campaign: Mission 18 hijack objectives with forced setup" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs.add_mount("base", std::move(*base));
    server::ServerOptions options;
    options.map = "Maps/m18.e4m";
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    auto& server = **created;
    auto [mine, theirs] = net::make_local_connection();
    server.connect(std::move(theirs), true);
    net::GameClient client(std::move(mine), "host");
    server.step();
    REQUIRE(client.update());
    auto& s = server.simulation();
    const auto& world = s.world();
    REQUIRE(s.has_mission_objective("M18_STOP_PLANE"));
    REQUIRE(s.is_mission_timer_started("t_plane"));
    const auto find = [&](std::string_view name) {
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            if (world.name(slot) == name) return world.id(slot);
        }
        return sim::kNoObject;
    };
    const auto guard = find("guard_outside1");
    const auto plane = find("plane");
    const auto first = find("tankwaggon1");
    const auto second = find("tankwaggon2");
    REQUIRE(guard);
    REQUIRE(plane);
    REQUIRE(first);
    REQUIRE(second);
    // Shorten the journeys. The mission script sets the duration of both uses
    // and decides whether the guards allow engineers to approach.
    const auto force_spawn = [&](const char* prototype, sim::ObjectId near) {
        const auto id = world.next_id();
        auto at = world.position(world.slot(near));
        at.x += 200;
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, prototype, "", at, 0, sim::kHostPlayer});
        REQUIRE(world.mover(id));
        return id;
    };
    const auto order = [&](sim::ObjectId who, const char* command, sim::ObjectId target) {
        INFO("order " << command);
        net::Click click{};
        click.target = target;
        click.position = world.position(world.slot(target));
        client.send(net::Order{{who}, command, click, false});
        server.step();
        REQUIRE(client.update());
        REQUIRE_FALSE(world.mover(who)->actions.empty());
    };
    const auto profiler = force_spawn("mod:Prototypes/Persons/Police/profiler.e4p", guard);
    order(profiler, "Negotiate", guard);
    s.tick();
    for (const auto truck : {first, second}) {
        const auto engineer = force_spawn("mod:Prototypes/Persons/TEC/engineer.e4p", truck);
        order(engineer, "Use", truck);
    }
    for (int i = 0; i < 260; ++i) s.tick();
    CHECK_FALSE(s.is_mission_objective_accomplished("M18_STOP_PLANE"));
    for (int i = 0; i < 80; ++i) s.tick();
    REQUIRE(s.is_mission_objective_accomplished("M18_STOP_PLANE"));
    CHECK_FALSE(s.is_mission_timer_started("t_plane"));
    REQUIRE(s.is_mission_timer_started("t_kill"));
    const auto left = s.mission_timer_left("t_kill");
    const auto at_guard = world.position(world.slot(profiler));
    s.execute(sim::cmd::SetPosition{profiler, s.approach_point(plane, at_guard, 400)});
    order(profiler, "Negotiate", plane);
    for (int i = 0; i < 300 && s.mission_timer_left("t_kill") <= left; ++i) s.tick();
    CHECK(s.mission_timer_left("t_kill") > left);
    CHECK(s.mission_status().result == sim::MissionResult::Running);

    const auto until = [&](auto done, int ticks) {
        while (!done() && ticks-- > 0) s.tick();
        return done();
    };
    const auto officer = "mod:Prototypes/Persons/Police/policeman_m.e4p";
    const auto arrest = [&](sim::ObjectId suspect) {
        REQUIRE(suspect);
        const auto cop = force_spawn(officer, suspect);
        s.execute(sim::cmd::SetPosition{cop, world.position(world.slot(suspect))});
        s.execute(sim::cmd::Arrest{cop, suspect});
    };
    arrest(guard);
    arrest(find("guard_outside2"));
    const auto leader = find("colonel");
    REQUIRE(leader);
    const auto boarding = force_spawn(officer, plane);
    if (const auto* unit = s.unit(plane); unit && unit->entrance_door()) {
        REQUIRE(unit->has_ground_entrance());
        const auto entrance = s.house_door_point(plane, unit->entrance_door()->id, 60);
        REQUIRE(entrance);
        s.execute(sim::cmd::SetPosition{boarding, *entrance});
    }
    order(boarding, "EnterHouse", plane);
    REQUIRE(until([&] { return world.mover(boarding)->house == plane; }, 120));
    REQUIRE_FALSE(s.is_mission_timer_started("t_kill"));
    arrest(find("guard_storm"));
    arrest(find("guard_entrance"));
    REQUIRE(until([&] { return s.is_mission_timer_started("t_flight"); }, 90));
    REQUIRE(until([&] { return !s.is_mission_timer_started("t_flight"); }, 90));
    arrest(leader);
    REQUIRE(until([&] { return s.is_mission_timer_started("t_bomb"); }, 120));
    REQUIRE(until([&] { return s.mission_status().cutscene; }, 140));
    REQUIRE(until([&] { return !s.mission_status().cutscene; }, 240));
    CHECK(s.is_mission_timer_started("t_cs_burn_end_mission"));

    const char* suspects[] = {"guard_outside1", "guard_outside2", "guard_storm", "guard_entrance", "colonel"};
    auto safe = world.position(world.slot(plane));
    safe.y -= 3000;
    for (const auto name : suspects) {
        INFO("suspect " << name);
        const auto* p = s.persons().find(find(name));
        REQUIRE(p);
        REQUIRE((p->arrested || p->injured));
        if (p->arrested && p->led_by && !p->injured) {
            // Secure prisoners away from the burning aircraft before crews are hurt.
            safe.x += 400;
            s.execute(sim::cmd::SetPosition{p->led_by, safe});
        }
    }
    std::vector<sim::ObjectId> injured;
    for (const auto& p : s.persons().all()) {
        if (p.injured && !p.dead && !world.mover(p.id)->vehicle &&
            !(world.flags(world.slot(p.id)) & sim::kHidden)) injured.push_back(p.id);
    }
    auto triage = world.position(world.slot(plane));
    triage.y += 3000;
    for (const auto id : injured) {
        triage.x += 350;
        const auto ambulance = world.next_id();
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Ambulance/rtw.e4p", "",
                                  triage, 0, sim::kHostPlayer});
        s.execute(sim::cmd::AddTransport{ambulance, id});
        REQUIRE(world.mover(id)->vehicle == ambulance);
    }
    std::vector<sim::ObjectId> engines;
    for (const float x : {-900.0f, -300.0f, 300.0f, 900.0f}) {
        auto at = world.position(world.slot(plane));
        at.x += x;
        at.y += 900;
        engines.push_back(world.next_id());
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Vehicle, "mod:Prototypes/Vehicles/Fire Department/tlf.e4p",
                                  "", at, 0, sim::kHostPlayer});
        REQUIRE(world.mover(engines.back()));
    }
    for (int elapsed = 0; elapsed < 90 && s.mission_status().result == sim::MissionResult::Running; ++elapsed) {
        std::vector<sim::FireId> targets;
        s.fire().for_each_burning([&](sim::FireId fire, sim::ObjectId owner, Vec3) {
            if (owner == plane) targets.push_back(fire);
        });
        if (!targets.empty()) {
            for (std::size_t i = 0; i < engines.size(); ++i) {
                if (!world.mover(engines[i])->actions.empty()) continue;
                sim::cmd::ExtinguishAction spray;
                spray.object = engines[i];
                spray.target = plane;
                spray.fire = targets[i % targets.size()];
                spray.mode = sim::ExtinguishMode::Cannon;
                s.execute(spray);
            }
        }
        for (int i = 0; i < 20; ++i) s.tick();
    }
    std::string remaining;
    s.fire().for_each_burning([&](sim::FireId, sim::ObjectId owner, Vec3) {
        if (world.exists(owner)) {
            remaining += " burning ";
            remaining += world.prototype(world.slot(owner));
        }
    });
    for (const auto& obj : s.mission_objectives()) {
        if (!obj.accomplished) {
            remaining += " pending ";
            remaining += obj.key;
        }
    }
    for (const auto name : suspects) {
        const auto* p = s.persons().find(find(name));
        remaining += " ";
        remaining += name;
        if (!p) remaining += " absent";
        else if (p->arrested) remaining += " arrested";
        else if (p->injured) remaining += " injured";
        else remaining += " unsecured";
    }
    INFO(remaining);
    CHECK(s.mission_status().result == sim::MissionResult::Succeeded);
}

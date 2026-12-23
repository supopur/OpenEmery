// Exercise the installed hijack script's guarded refuelling and hostage timers.
#include "oe/net/client.hpp"
#include "oe/server/server.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <string_view>

using namespace oe;

TEST_CASE("campaign: Mission 18 stop refuelling and negotiate" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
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
    const auto responder = [&](const char* prototype, sim::ObjectId near) {
        const auto id = world.next_id();
        auto at = world.position(world.slot(near));
        at.x += 200;
        s.execute(sim::cmd::Spawn{sim::ObjectKind::Person, prototype, "", at, 0, sim::kHostPlayer});
        return id;
    };
    const auto order = [&](sim::ObjectId who, sim::OrderKind kind, sim::ObjectId target) {
        sim::cmd::PushOrder c;
        c.object = who;
        c.kind = kind;
        c.target = target;
        s.execute(c);
    };
    const auto profiler = responder("mod:Prototypes/Persons/Police/profiler.e4p", guard);
    order(profiler, sim::OrderKind::Negotiate, guard);
    s.tick();
    for (const auto truck : {first, second}) {
        const auto engineer = responder("mod:Prototypes/Persons/TEC/engineer.e4p", truck);
        order(engineer, sim::OrderKind::Use, truck);
    }
    for (int i = 0; i < 260; ++i) s.tick();
    CHECK_FALSE(s.is_mission_objective_accomplished("M18_STOP_PLANE"));
    for (int i = 0; i < 80; ++i) s.tick();
    REQUIRE(s.is_mission_objective_accomplished("M18_STOP_PLANE"));
    CHECK_FALSE(s.is_mission_timer_started("t_plane"));
    REQUIRE(s.is_mission_timer_started("t_kill"));
    const auto left = s.mission_timer_left("t_kill");
    order(profiler, sim::OrderKind::Negotiate, plane);
    for (int i = 0; i < 175; ++i) s.tick();
    CHECK(s.mission_timer_left("t_kill") > left);
    CHECK(s.mission_status().result == sim::MissionResult::Running);
}

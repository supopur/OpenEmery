#pragma once
// Run the installed campaign script through a real local client and the integrated server.
#include "oe/net/client.hpp"
#include "oe/server/server.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <vector>

namespace oe::test_campaign {

struct Scene {
    server::GameServer& server;
    net::GameClient& client;
    sim::Simulation& s;
    const sim::World& world;
    std::optional<Vec3> exit = std::nullopt; // for maps whose departure lane is across town

    void step() {
        server.step();
        REQUIRE(client.update());
    }

    Vec3 at(sim::ObjectId id) const { return world.position(world.slot(id)); }

    // Ticks the simulation alone: during a wait the server does not replicate to the client.
    bool until(auto done, int ticks) {
        while (!done() && ticks-- > 0) s.tick();
        return done();
    }

    // Skips a journey. Nothing checks that the place could have been reached.
    void teleport(sim::ObjectId id, Vec3 point) {
        s.execute(sim::cmd::ClearActions{id});
        s.execute(sim::cmd::SetPosition{id, point});
    }

    void depart(sim::ObjectId vehicle) {
        if (exit) teleport(vehicle, *exit);
        s.execute(sim::cmd::ReturnToBase{vehicle});
        REQUIRE(until([&] { return !world.exists(vehicle); }, 900));
    }
};

template <typename Scenario>
void run(const char* map, Scenario scenario) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    vfs::Vfs vfs;
    auto base = vfs::DirectoryMount::open(game);
    REQUIRE(base);
    vfs.add_mount("base", std::move(*base));
    server::ServerOptions options;
    options.map = map;
    auto created = server::GameServer::create(vfs, std::move(options));
    REQUIRE(created);
    auto& server = **created;
    auto [mine, theirs] = net::make_local_connection();
    server.connect(std::move(theirs), true);
    net::GameClient client(std::move(mine), "host");
    auto& s = server.simulation();
    Scene scene{server, client, s, s.world()};
    scene.step();
    REQUIRE(s.mission_status().active);
    scenario(scene);
}

} // namespace oe::test_campaign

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

    bool until(auto done, int ticks) {
        while (!done() && ticks-- > 0) s.tick();
        return done();
    }

    void place(sim::ObjectId id, Vec3 point) {
        s.execute(sim::cmd::ClearActions{id});
        s.execute(sim::cmd::SetPosition{id, point});
    }

    void depart(sim::ObjectId vehicle) {
        if (exit) place(vehicle, *exit);
        s.execute(sim::cmd::ReturnToBase{vehicle});
        REQUIRE(until([&] { return !world.exists(vehicle); }, 900));
    }

    void escort(const std::vector<sim::ObjectId>& suspects) {
        struct Patrol {
            sim::ObjectId suspect, car, officer;
            Vec3 entry;
        };
        std::vector<Patrol> teams;
        for (const auto id : suspects) {
            REQUIRE(world.mover(id));
            teams.push_back({id, {}, {}, {}});
        }
        // Shorten the journeys, but use the campaign dispatch, real patrol crews,
        // arrests and vehicle transports. All officers act together.
        for (auto& team : teams) {
            net::CallUnit call;
            call.service = 1;
            call.unit = "STW";
            team.car = world.next_id();
            client.send(call);
            step();
            REQUIRE(world.mover(team.car));
            REQUIRE_FALSE(world.mover(team.car)->passengers.empty());
            team.officer = world.mover(team.car)->passengers.front();
            team.entry = at(team.car);
            s.execute(sim::cmd::ClearActions{team.car});
            auto park = at(team.suspect);
            park.x += 200;
            s.execute(sim::cmd::SetPosition{team.car, park});
            s.execute(sim::cmd::LeaveVehicle{team.officer});
        }
        REQUIRE(until([&] {
            return std::ranges::all_of(teams, [&](auto& t) { return !world.mover(t.officer)->vehicle; });
        }, 150));
        for (const auto& t : teams) {
            s.execute(sim::cmd::ClearActions{t.officer});
            s.execute(sim::cmd::SetPosition{t.officer, at(t.suspect)});
            s.execute(sim::cmd::Arrest{t.officer, t.suspect});
        }
        for (const auto& t : teams) {
            CAPTURE(world.name(world.slot(t.suspect)));
            REQUIRE(until([&] { return world.mover(t.officer)->linked == t.suspect; }, 250));
            s.execute(sim::cmd::SetPosition{t.officer, at(t.car)});
            s.execute(sim::cmd::PutInVehicle{t.officer, t.car, t.suspect});
        }
        for (const auto& t : teams) {
            CAPTURE(world.name(world.slot(t.suspect)));
            REQUIRE(until([&] { return world.mover(t.suspect)->vehicle == t.car; }, 250));
            s.execute(sim::cmd::SetPosition{t.car, t.entry});
            depart(t.car);
            CHECK_FALSE(world.exists(t.suspect));
        }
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

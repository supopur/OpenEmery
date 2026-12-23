// Game::ExecuteCommand and GameObject::PushActionExecuteCommand against scripts/execute_command.script.
#include "oe/model/map.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdio>
#include <string>

using namespace oe;
using namespace oe::script;

namespace {

std::string read_script(const char* name) {
    const std::string path = std::string(OE_TEST_SCRIPT_DIR) + "/" + name;
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[4096];
        std::size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        std::fclose(f);
    }
    return text;
}

int user_data(const sim::Simulation& sim, sim::ObjectId id) {
    const std::uint32_t s = sim.world().slot(id);
    return s != sim::World::kNoSlot ? sim.world().user_data(s) : -1;
}

} // namespace

TEST_CASE("execute command: Game::ExecuteCommand and GameObject::PushActionExecuteCommand") {
    sim::SimSetup setup;
    model::Map map;
    model::MapEntity area;
    area.kind = model::MapEntityKind::VirtualObject;
    area.name = "stop";
    area.area = model::MapPolygon{{{0, 0, 0}, {100, 0, 0}, {100, 100, 0}}, {}, {}};
    map.entities.push_back(area);
    model::MapEntity spawn;
    spawn.kind = model::MapEntityKind::SpawnPoint;
    spawn.name = "traffic";
    spawn.points = {{0, 0, 0}};
    map.entities.push_back(spawn);
    sim::Simulation sim(map, setup);

    const sim::ObjectId unit = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "unit.e4p", "unit", {0, 0, 0}, 0, sim::PlayerId{1}});
    const sim::ObjectId target = sim.world().next_id();
    sim.execute(sim::cmd::Spawn{sim::ObjectKind::Person, "target.e4p", "target", {100, 0, 0}, 0, sim::PlayerId{1}});
    REQUIRE(sim.world().exists(unit));
    REQUIRE(sim.world().exists(target));

    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    LegacyScriptHost& host = **created;
    host.set_simulation(&sim);
    REQUIRE(host.load_source("mod:Scripts/Game/Command/execute_command.script",
                             read_script("execute_command.script")));

    auto run = [&](const char* cmd, sim::ObjectId caller, sim::ObjectId tgt, int child) {
        const CommandInfo* c = host.find_command(cmd);
        REQUIRE(c != nullptr);
        const Value args[] = {game_object_ref(caller), game_object_ref(tgt), std::int64_t{child}};
        REQUIRE(host.call_method(c->script, c->name, "PushActions", args));
    };

    SUBCASE("map targets and their user data survive nested calls and queued commands") {
        sim.execute(sim::cmd::SetData{sim::DataOwner::global(), "oe.user_data", sim::data_int(7)});
        run("MapDriver", unit, sim::kNoObject, 0);
        CHECK(user_data(sim, unit) == 0);
        std::int32_t saved = 0;
        REQUIRE(sim.world().data().get_int(sim::DataOwner::area(1), "oe.user_data", saved));
        CHECK(saved == 32);
        for (int i = 0; i < 8; ++i) sim.tick();
        CHECK(user_data(sim, unit) == 11);
        CHECK_FALSE(sim.world().data().has(sim::DataOwner::area(1), "oe.user_data"));
        REQUIRE(sim.world().data().get_int(sim::DataOwner::global(), "oe.user_data", saved));
        CHECK(saved == 7);
        for (const auto invalid : {0u, 2u}) {
            sim.execute(sim::cmd::SetData{sim::DataOwner::area(invalid), "test", sim::data_int(8)});
            CHECK_FALSE(sim.world().data().has(sim::DataOwner::area(invalid), "test"));
        }
    }

    SUBCASE("Game::ExecuteCommand runs immediately, case-insensitively, and handles unknown names") {
        run("ImmediateDriver", unit, sim::kNoObject, 1);
        CHECK(user_data(sim, unit) == 100);

        run("ImmediateDriver", unit, target, 2);
        CHECK(user_data(sim, target) == 100);

        run("ImmediateDriver", unit, sim::kNoObject, 3);
        CHECK(user_data(sim, unit) == 55);
    }

    SUBCASE("Game::ExecuteCommand with four arguments passes the child id on") {
        run("ImmediateDriver", unit, sim::kNoObject, 4);
        CHECK(user_data(sim, unit) == 107); // target = caller, child id 7

        run("ImmediateDriver", unit, target, 5);
        CHECK(user_data(sim, target) == 109); // child id 9 on the given target

        run("ImmediateDriver", unit, sim::kNoObject, 6); // unknown name: false, no crash
        CHECK(user_data(sim, unit) == 66);
    }

    SUBCASE("PushActionExecuteCommand waits its turn in the action queue and passes target and childID") {
        run("QueuedDriver", unit, target, 1);
        // First tick advances the Wait(0.15s) action; StepCmd must not have run yet.
        sim.tick();
        CHECK(user_data(sim, target) == 0);

        for (int i = 0; i < 6; ++i) sim.tick();
        CHECK(user_data(sim, target) == 142);
    }

    SUBCASE("PushActionExecuteCommand respects CheckTarget flag") {
        run("QueuedDriver", unit, target, 2); // checkTarget = true, GuardedCmd::CheckTarget returns false
        sim.tick();
        CHECK(user_data(sim, unit) == 0);

        run("QueuedDriver", unit, target, 3); // checkTarget = false, skips CheckTarget
        sim.tick();
        CHECK(user_data(sim, unit) == 777);
    }

    SUBCASE("PushActionExecuteCommand Vector overload sets Game::GetCommandPos") {
        run("QueuedDriver", unit, sim::kNoObject, 4);
        sim.tick();
        CHECK(user_data(sim, unit) == 321);
    }

    SUBCASE("PushActionExecuteCommand Vector overload calls PushActionsWithPosition when defined") {
        run("QueuedDriver", unit, sim::kNoObject, 6);
        sim.tick();
        CHECK(user_data(sim, unit) == 777); // x + y; PushActions would leave 1
    }

    SUBCASE("PushActionExecuteCommand chains across ticks and ignores unknown commands") {
        run("ChainCmd", unit, target, 1);
        CHECK(user_data(sim, unit) == 10);
        CHECK(user_data(sim, target) == 0);

        for (int i = 0; i < 5; ++i) sim.tick();
        CHECK(user_data(sim, target) == 20);

        run("QueuedDriver", unit, target, 5);
        sim.tick();
        CHECK(user_data(sim, target) == 20);
    }
}

TEST_CASE("script: named spawn point lists retain distinct handles in map order") {
    model::Map map;
    model::MapEntity point;
    point.kind = model::MapEntityKind::SpawnPoint;
    for (const char* name : {"traffic", "other", "Traffic"}) {
        point.name = name;
        point.points = {{static_cast<float>(map.entities.size() + 1), 0, 0}};
        map.entities.push_back(point);
    }
    sim::Simulation sim(map, sim::SimSetup{});
    vfs::Vfs vfs;
    auto created = LegacyScriptHost::create(vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto id = host.load_source("spawn.script", R"(
        int CheckPoints() {
            SpawnPointList empty;
            SpawnPointList points("TRAFFIC");
            if (empty.GetNumSpawnPoints() || points.GetNumSpawnPoints() != 2) return -1;
            SpawnPoint* first = points.GetSpawnPoint(0);
            SpawnPoint* last = points.GetSpawnPoint(1);
            if (points.GetSpawnPoint(2)->IsValid()) return -2;
            Vector a = first->GetPosition();
            Vector b = last->GetPosition();
            return a.x == 1 && b.x == 3;
        }
    )");
    REQUIRE(id);
    const auto result = host.call_function(*id, "CheckPoints");
    REQUIRE(result);
    CHECK(std::get<std::int64_t>(*result) == 1);
    host.set_simulation(nullptr);
}

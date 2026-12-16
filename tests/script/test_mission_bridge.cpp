// Legacy Mission:: API and MissionScript callbacks (OnTimer, OnTrigger, OnCountDownEnded)
// and Game:: trigger queries against oe::sim::Simulation.
#include "../sim/sim_test_maps.hpp"

#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: Mission:: API, triggers, and MissionScript callbacks") {
    model::Map map = test::flat_map();
    model::MapEntity trig;
    trig.kind = model::MapEntityKind::Trigger;
    trig.name = "zone_1";
    trig.area = model::MapPolygon{{{-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}}, {}, {}};
    map.entities.push_back(trig);

    Simulation sim(map, SimSetup{});
    const ObjectId unit = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "Unit1", {200, 0, 0}, 0, kHostPlayer});
    sim.tick();

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    const char* source = R"(
int g_timers = 0;
int g_triggers = 0;
int g_countdowns = 0;

object TestMission : MissionScript
{
    void OnTimer(const char *Name, float Time)
    {
        g_timers++;
    }

    void OnTrigger(const char *Name, Actor *Triggerer)
    {
        if (Triggerer != NULL && Triggerer->IsValid()) {
            g_triggers++;
        }
    }

    void OnCountDownEnded()
    {
        g_countdowns++;
    }
};

int Setup()
{
    Mission::SetMoney(5000);
    if (Mission::GetMoneyLeft() != 5000) return 0;

    Mission::AddObjective("OBJ1", "c1", "h1");
    if (!Mission::HasObjective("OBJ1") || Mission::AllObjectivesAccomplished()) return 0;
    Mission::SetObjectiveAccomplished("OBJ1", true);
    if (!Mission::IsObjectiveAccomplished("OBJ1") || !Mission::AllObjectivesAccomplished()) return 0;

    Mission::PlayComment("ID_COMM");
    if (!Mission::IsCommentPlaying()) return 0;
    Mission::PlayHint("ID_HINT");

    Mission::StartSingleTimer("t1", 0.10f);
    if (!Mission::TimerIsStarted("t1")) return 0;

    Mission::SetCountDownColor(1.0f, 0.5f, 0.0f);
    Mission::StartCountDown(1);

    Mission::IncCounter("Injured Persons", 2);
    if (Mission::GetCounter("Injured Persons") != 2) return 0;

    if (!Game::IsInTrigger("zone_1", Vector(0.0f, 0.0f, 0.0f))) return 0;
    if (Game::IsSquadInTrigger("zone_1")) return 0;
    return 1;
}

int CheckTriggerAfterMove()
{
    GameObjectList list;
    Game::CollectObstaclesOnTrigger("zone_1", list);
    if (list.GetNumObjects() != 1) return 0;
    if (!Game::IsSquadInTrigger("zone_1")) return 0;
    Game::DeactivateTrigger("zone_1");
    if (Game::IsInTrigger("zone_1", Vector(0.0f, 0.0f, 0.0f))) return 0;
    Game::ActivateTrigger("zone_1");
    return Game::IsInTrigger("zone_1", Vector(0.0f, 0.0f, 0.0f)) ? 1 : 0;
}

int GetTimers() { return g_timers; }
int GetTriggers() { return g_triggers; }
int GetCountdowns() { return g_countdowns; }
)";

    auto sid = host.load_source("mission_test.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "Setup") == 1);

    // Move unit into trigger and advance 20 ticks (1s countdown + 0.1s timer).
    sim.execute(cmd::SetPosition{unit, {0, 0, 0}});
    for (int i = 0; i < 20; ++i) {
        sim.tick();
    }

    CHECK(call_int(host, *sid, "GetTimers") == 1);
    CHECK(call_int(host, *sid, "GetTriggers") == 1);
    CHECK(call_int(host, *sid, "GetCountdowns") == 1);
    CHECK(call_int(host, *sid, "CheckTriggerAfterMove") == 1);

    host.set_simulation(nullptr);
}

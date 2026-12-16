// OpenEmery's OETimer (timers that call a script back) from a script against a bound
// oe::sim::Simulation. Calls every function of api/openemery/timers.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int g_once = 0;
int g_every = 0;
int g_good = 0;
int g_free = 0;
int g_repeat = 0;

void OnOnce(GameObject *Owner, int Timer, int User)
{
    g_once++;
    if (Owner->IsValid() && User == 7 && !OETimer::IsActive(Timer)) g_good++;
    OEData::AddInt(Owner, "test.once", 1);
}

void OnFree(GameObject *Owner, int Timer, int User)
{
    if (!Owner->IsValid() && User == 0) g_free++;
}

object TimerWatch : CommandScript
{
    int runs;
    TimerWatch() { runs = 0; }
    void OnTick(GameObject *Owner, int Timer, int User)
    {
        runs++;
        g_every++;
        if (runs == 3) OETimer::Cancel(Timer);
    }
};

void OnWrong(int Timer) {}

int Start()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    int once = OETimer::After(0.5, "OnOnce", Car, 7);
    int every = OETimer::Every(0.25, "TimerWatch::OnTick");
    int freed = OETimer::After(0.0, "OnFree");
    g_repeat = OETimer::Every(10.0, "OnFree", NULL, 0, 0.1);
    int mask = 0;
    if (once > 0 && every > 0 && freed > 0 && g_repeat > 0) mask |= 1;
    if (OETimer::IsActive(once) && !OETimer::IsActive(0) && !OETimer::IsActive(-5)) mask |= 2;
    float left = OETimer::Remaining(once);
    if (left > 0.49 && left < 0.51) mask |= 4;
    OETimer::SetPaused(once, true);
    if (OETimer::IsActive(once)) mask |= 8;
    OETimer::SetPaused(once, false);
    int doomed = OETimer::After(100.0, "OnOnce", Car);
    OETimer::CancelAll(Car);
    if (!OETimer::IsActive(doomed) && !OETimer::IsActive(once)) mask |= 16;
    once = OETimer::After(0.5, "OnOnce", Car, 7);
    if (once > doomed) mask |= 32;
    return mask;
}

int Bad()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList ln("nobody"); GameObject *Nobody = ln.GetObject(0);
    int ids = 0;
    for (int i = 0; i < 3; i++) {
        ids += OETimer::After(1.0, "NoSuchFunction");
    }
    ids += OETimer::After(1.0, "OnWrong");
    ids += OETimer::After(1.0, "TimerWatch::Nothing");
    ids += OETimer::After(1.0, "Nothing::OnTick");
    ids += OETimer::After(1.0, "");
    ids += OETimer::After(1.0, NULL);
    ids += OETimer::After(-1.0, "OnFree");
    ids += OETimer::Every(1.0, "OnFree", Nobody);
    OETimer::Cancel(12345);
    OETimer::CancelAll(NULL);
    OETimer::SetPaused(12345, true);
    if (OETimer::Remaining(12345) != 0.0) ids += 1000;
    return ids;
}

int Once() { return g_once * 100 + g_good * 10 + g_free; }
int Ticks() { return g_every; }
void Stop() { OETimer::Cancel(g_repeat); }
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OETimer calls functions and methods back") {
    Simulation sim(SimSetup{});
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "x.e4p", "car", {0, 0, 0}, 0, PlayerId{1}});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("timers_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Start") == 63);
    CHECK(sim.world().timers().size() == 4);
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    // Once with its owner, gone by then; the free one, and the repeating one's early first run.
    CHECK(call_int(host, *sid, "Once") == 112);
    CHECK(call_int(host, *sid, "Ticks") == 3);
    std::int32_t once = 0;
    CHECK(sim.world().data().get_int(DataOwner::of(car), "test.once", once));
    CHECK(once == 1);
    CHECK(sim.world().timers().size() == 1);
    REQUIRE(host.call_function(*sid, "Stop"));
    CHECK(sim.world().timers().size() == 0);

    // A callback that cannot be gives 0 and says so once.
    CHECK(call_int(host, *sid, "Bad") == 0);
    CHECK(sim.world().timers().size() == 0);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("NoSuchFunction") != std::string::npos;
          }) == 1);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("(GameObject*, int, int)") != std::string::npos;
          }) == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: a repeating timer whose callback keeps failing cancels itself") {
    const char* source = R"(
void OnBroken(GameObject *Owner, int Timer, int User)
{
    ThisFunctionDoesNotExist(Timer);
}
int StartBroken() { return OETimer::Every(0.05, "OnBroken"); }
)";
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("timers_broken.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "StartBroken") > 0);
    CHECK(sim.world().timers().size() == 1);
    for (int i = 0; i < 2; ++i) {
        sim.tick();
    }
    CHECK(sim.world().timers().size() == 1); // two failures: still running
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    CHECK(sim.world().timers().size() == 0); // the third cancelled it
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("the repeating timer is cancelled") != std::string::npos;
          }) == 1);
    host.set_simulation(nullptr);
}

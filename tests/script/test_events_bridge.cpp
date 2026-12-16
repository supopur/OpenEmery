// OpenEmery's OEEvent (event bus) from a script against a bound oe::sim::Simulation.
// Calls every function of api/openemery/event.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int g_custom = 0;
int g_delayed = 0;
int g_filtered = 0;
int g_tagged = 0;
int g_fire = 0;
int g_once_sub = 0;

void OnCustom(GameObject *Obj, int Sub, int User)
{
    g_custom++;
    if (Obj->IsValid() && User == 42 && OEEvent::GetInt() == 42 && OEEvent::GetInt2() == 99) {
        OEData::SetString(Obj, "test.ev_text", OEEvent::GetText());
    }
    if (!OEEvent::GetOther()->IsValid() && OEEvent::GetFloat() == 0.0f) {
        OEData::AddInt(Obj, "test.ev_ok", 1);
    }
}

void OnDelayed(GameObject *Obj, int Sub, int User)
{
    if (User == 7) g_delayed++;
}

void OnFiltered(GameObject *Obj, int Sub, int User)
{
    g_filtered++;
}

void OnTagged(GameObject *Obj, int Sub, int User)
{
    g_tagged++;
}

void OnOnce(GameObject *Obj, int Sub, int User)
{
    g_once_sub++;
    OEEvent::Unsubscribe(Sub);
}

object FireWatcher : CommandScript
{
    void OnFire(GameObject *Obj, int Sub, int User)
    {
        if (Obj->IsValid()) {
            g_fire++;
        }
    }
};

void OnBadSig(int Sub) {}

int GetCustom() { return g_custom; }
int GetDelayed() { return g_delayed; }
int GetFiltered() { return g_filtered; }
int GetTagged() { return g_tagged; }
int GetFire() { return g_fire; }
int GetOnce() { return g_once_sub; }

int Setup()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList lt("truck"); GameObject *Truck = lt.GetObject(0);
    OETags::Add(Truck, "mod.heavy");

    int s1 = OEEvent::Subscribe("mod.custom", "OnCustom");
    int s2 = OEEvent::Subscribe("mod.delayed", "OnDelayed");
    int s3 = OEEvent::Subscribe("mod.custom", "OnFiltered", Car);
    int s4 = OEEvent::Subscribe("mod.custom", "OnTagged", NULL, "mod.heavy");
    int s5 = OEEvent::Subscribe("ObjectCreated", "FireWatcher::OnFire");
    int s6 = OEEvent::Subscribe("mod.once", "OnOnce");

    OEEvent::Raise("mod.custom", Car, 42, "hello", 99);
    OEEvent::Raise("mod.custom", Truck, 1, "truck", 2);
    OEEvent::RaiseLater("mod.delayed", 0.15, NULL, 7, "later");
    OEEvent::Raise("mod.once");
    OEEvent::Raise("mod.once");

    int mask = 0;
    if (s1 > 0 && s2 > 0 && s3 > 0 && s4 > 0 && s5 > 0 && s6 > 0) mask |= 1;
    return mask;
}

int Bad()
{
    GameObjectList ln("nobody"); GameObject *Nobody = ln.GetObject(0);
    int ids = 0;
    for (int i = 0; i < 3; i++) {
        ids += OEEvent::Subscribe("ev", "NoSuchFunction");
    }
    ids += OEEvent::Subscribe("ev", "OnBadSig");
    ids += OEEvent::Subscribe("ev", "FireWatcher::Missing");
    ids += OEEvent::Subscribe("", "OnCustom");
    ids += OEEvent::Subscribe("ev", "OnCustom", Nobody);
    ids += OEEvent::Subscribe("ev", "OnCustom", NULL, "bad,tag");
    return ids;
}
)";

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

int global_int(LegacyScriptHost& host, ScriptId sid, const char* name) {
    // Scripts expose their globals through Get<Name>() functions (the timer tests do the same).
    std::string fn = "Get";
    for (const char* c = name + 2; *c; ++c) {  // skip "g_"
        fn += (fn.size() == 3) ? static_cast<char>(std::toupper(*c)) : *c;
    }
    if (fn == "GetOnce_sub") fn = "GetOnce";
    return call_int(host, sid, fn.c_str());
}

} // namespace

TEST_CASE("script: OEEvent subscribes, raises custom and engine events, and filters") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "car", {0, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "truck", "truck", {100, 0, 0}, 0, kHostPlayer});
    sim.tick();

    const ObjectId car = sim.world().id(0);

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    auto sid = host.load_source("events_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Setup") == 1);
    sim.tick();

    CHECK(global_int(host, *sid, "g_custom") == 2);
    CHECK(global_int(host, *sid, "g_filtered") == 1);
    CHECK(global_int(host, *sid, "g_tagged") == 1);
    CHECK(global_int(host, *sid, "g_once_sub") == 1); // unsubscribed on first event
    CHECK(global_int(host, *sid, "g_delayed") == 0);
    const std::string* text = sim.world().data().get_string(DataOwner::of(car), "test.ev_text");
    REQUIRE(text != nullptr);
    CHECK(*text == "hello");
    std::int32_t ok = 0;
    CHECK(sim.world().data().get_int(DataOwner::of(car), "test.ev_ok", ok));
    CHECK(ok == 1);

    // Advance 3 ticks for RaiseLater(0.15s) at 20 Hz.
    for (int i = 0; i < 3; ++i) {
        sim.tick();
    }
    CHECK(global_int(host, *sid, "g_delayed") == 1);

    // Engine event: ObjectCreated, to a method of a script object (a bare spawn has no fire cells).
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "van", "van", {200, 0, 0}, 0, kHostPlayer});
    sim.tick();
    CHECK(global_int(host, *sid, "g_fire") == 1);

    // Bad registrations return 0 and report once per distinct message.
    CHECK(call_int(host, *sid, "Bad") == 0);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("NoSuchFunction") != std::string::npos;
          }) == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: an event handler that fails 3 times in a row is unsubscribed") {
    const char* source = R"(
void OnBroken(GameObject *Obj, int Sub, int User)
{
    ThisFunctionDoesNotExist(Sub);
}
int Setup() { return OEEvent::Subscribe("mod.broken", "OnBroken"); }
)";
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("events_broken.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Setup") > 0);
    CHECK(sim.world().events().subscription_count() == 1);
    for (int i = 0; i < 2; ++i) {
        sim.execute(cmd::RaiseEvent{"mod.broken", {}, {}, 0, 0, 0.0f, {}, 0.0f});
        sim.tick();
    }
    CHECK(sim.world().events().subscription_count() == 1);

    sim.execute(cmd::RaiseEvent{"mod.broken", {}, {}, 0, 0, 0.0f, {}, 0.0f});
    sim.tick();
    CHECK(sim.world().events().subscription_count() == 0);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("subscription removed") != std::string::npos;
          }) == 1);
    host.set_simulation(nullptr);
}

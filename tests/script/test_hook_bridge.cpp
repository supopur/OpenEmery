// OpenEmery's OEHook from a script against a bound oe::sim::Simulation. Calls every function
// of api/openemery/hook.json.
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
int g_calls = 0;
int g_refused = 0;

void OnOrder(GameObject *Subject, GameObject *Other)
{
    g_calls++;
    if (OEHook::Player() != 1 || OEHook::Kind() != 0 || OEHook::Amount() != 0.0f) return;
    if (OEHook::Point().x != 5.0f || Other->IsValid()) return;
    OEData::SetString(Subject, "hook.text", OEHook::Text());
    // Commands are refused: nothing moves, and no hook can be set or cleared from here.
    Subject->SetPosition(Vector(700.0f, 0.0f, 0.0f));
    if (!OEHook::Set("Damage", "OnOrder")) g_refused++;
    if (!OEHook::Clear("Order", "OnOrder")) g_refused++;
    OEHook::Deny();
}

void OnDamage(GameObject *Subject, GameObject *Other)
{
    OEHook::SetAmount(-1.0f);
    OEHook::SetAmount(OEHook::Amount() * 0.5f);
    OEData::SetFloat(Subject, "hook.amount", OEHook::Amount());
}

void OnBroken(GameObject *Subject, GameObject *Other)
{
    OEHook::Deny();
    ThisFunctionDoesNotExist();
}

void OnWrong(GameObject *Subject) {}

int Setup()
{
    if (OEHook::Has("Order")) return 1;
    if (OEHook::Set("Nothing", "OnOrder") || OEHook::Set("Order", "NoSuch")) return 2;
    if (OEHook::Set("Order", "OnWrong")) return 2;
    if (OEHook::Set(NULL, NULL) || OEHook::Clear("Order", "OnOrder")) return 3;
    if (!OEHook::Set("Order", "OnOrder") || !OEHook::Has("Order")) return 4;
    // Outside a hook the reads are empty and the answers do nothing.
    OEHook::Deny();
    OEHook::SetAmount(5.0f);
    if (OEHook::Amount() != 0.0f || OEHook::Kind() != 0) return 5;
    if (OEHook::Player() != 0 || OEHook::Point().x != 0.0f) return 5;
    OEHook::Text();
    return 0;
}

int SetDamage() { return OEHook::Set("Damage", "OnDamage"); }
int SetBroken() { return OEHook::Set("Order", "OnBroken"); }
int ClearOrder() { return OEHook::Clear("Order", "OnOrder"); }
int Calls() { return g_calls; }
int Refused() { return g_refused; }
)";

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    if (const bool* b = std::get_if<bool>(&*r)) return *b ? 1 : 0;
    return static_cast<int>(std::get<std::int64_t>(*r));
}

ObjectId spawn(Simulation& sim) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "p", {0, 0, 0}, 0, kHostPlayer});
    return id;
}

} // namespace

TEST_CASE("script: OEHook asks a callback, refuses commands inside it, and clears") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawn(sim);
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("hook_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(host, *sid, "Setup") == 0);

    CHECK_FALSE(sim.allow_order("MoveTo", p, kNoObject, {5, 0, 0}, kHostPlayer));
    CHECK(call_int(host, *sid, "Calls") == 1);
    CHECK(call_int(host, *sid, "Refused") == 2);
    CHECK(sim.world().position(sim.world().slot(p)).x == 0.0f);
    CHECK_FALSE(sim.hooks().has(HookKind::Damage));
    const std::string* text = sim.world().data().get_string(DataOwner::of(p), "hook.text");
    REQUIRE(text != nullptr);
    CHECK(*text == "MoveTo");

    CHECK(call_int(host, *sid, "ClearOrder") == 1);
    CHECK(sim.allow_order("MoveTo", p, kNoObject, {5, 0, 0}, kHostPlayer));
    CHECK(call_int(host, *sid, "Calls") == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEHook changes an amount, and a failing hook decides nothing and is switched off") {
    Simulation sim(SimSetup{});
    const ObjectId p = spawn(sim);
    sim.execute(cmd::InjurePerson{p, InjuryReason::Shot});
    sim.tick();
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("hook_damage.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "SetDamage") == 1);
    sim.tick(); // the life drain of the injured is asked
    float seen = 0;
    CHECK(sim.world().data().get_float(DataOwner::of(p), "hook.amount", seen));
    CHECK(seen > 0);

    CHECK(call_int(host, *sid, "SetBroken") == 1);
    for (int i = 0; i < kMaxHookFailures; ++i) {
        CHECK(sim.allow_order("MoveTo", p, kNoObject, {}, kHostPlayer));
    }
    CHECK_FALSE(sim.hooks().has(HookKind::Order));
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("the hook is off") != std::string::npos;
          }) == 1);
    host.set_simulation(nullptr);
}

// OpenEmery's OEAction (a mod's own actions) from a script against a bound
// oe::sim::Simulation. Calls every function of api/openemery/action.json.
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

ObjectId spawn(Simulation& sim, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
int gStarted = 0, gFinished = 0, gCancelled = 0, gUser = 0;

void OnAct(GameObject *Unit, int state, int user)
{
    if (state == OEAction::STARTED) gStarted++;
    if (state == OEAction::FINISHED) gFinished++;
    if (state == OEAction::CANCELLED) gCancelled++;
    gUser = user;
}

int Idle()
{
    GameObjectList lp("medic"); GameObject *P = lp.GetObject(0);
    if (OEAction::Count(P) != 0 || OEAction::Finish(P)) return 1;
    if (OEAction::GetProgress(P) != -1.0f || OEAction::GetTarget(P) != NULL) return 2;
    if (strcmp(OEAction::Current(P), "") != 0 || strcmp(OEAction::NameAt(P, 0), "") != 0) return 3;
    return 0;
}

int Bad()
{
    GameObjectList lp("medic"); GameObject *P = lp.GetObject(0);
    GameObject *None = NULL;
    if (OEAction::Push(None, "splint") || OEAction::Push(P, NULL) || OEAction::Push(P, "")) return 1;
    if (OEAction::Push(P, "EActionMove")) return 2;
    if (OEAction::Push(P, "splint", NULL, 1.0f, "", 0.0f, "NoSuchFunction")) return 3;
    if (OEAction::Count(None) != 0 || OEAction::Finish(None) || OEAction::GetProgress(None) != -1.0f) return 4;
    if (strcmp(OEAction::NameAt(P, -1), "") != 0) return 5;
    return 0;
}

int Push()
{
    GameObjectList lp("medic"); GameObject *P = lp.GetObject(0);
    GameObjectList lq("patient"); GameObject *Q = lq.GetObject(0);
    if (!OEAction::Push(P, "splint", Q, 0.0f, "", 100.0f, "OnAct", 7)) return 1;
    if (!OEAction::Push(P, "report", NULL, 100.0f, "", 0.0f, "OnAct", 8, ACTION_APPEND)) return 2;
    int mask = 0;
    if (OEAction::Count(P) == 2 && P->GetNumActions() == 2) mask |= 1;
    if (strcmp(OEAction::NameAt(P, 0), "splint") == 0 && strcmp(OEAction::NameAt(P, 1), "report") == 0) mask |= 2;
    if (strcmp(OEAction::Current(P), "splint") == 0 && P->IsCurrentAction("splint")
        && P->IsCurrentAction("EActionCustom")) mask |= 4;
    if (OEAction::GetTarget(P) != NULL && OEAction::GetProgress(P) == 0.0f) mask |= 8;
    return mask;
}

int Finish()
{
    GameObjectList lp("medic"); GameObject *P = lp.GetObject(0);
    return OEAction::Finish(P) ? 1 : 0;
}

int Clear()
{
    GameObjectList lp("medic"); GameObject *P = lp.GetObject(0);
    P->PushActionWait(ACTION_NEWLIST, 1.0f);
    return 0;
}

int Counts() { return gStarted * 100 + gFinished * 10 + gCancelled; }
int User() { return gUser; }
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OEAction pushes, finishes and hears of the end once") {
    Simulation sim{SimSetup{}};
    const ObjectId medic = spawn(sim, "medic", {0, 0, 0});
    spawn(sim, "patient", {300, 0, 0});
    sim.tick();

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("action.script", kScript);
    REQUIRE(script);
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            sim.tick();
        }
    };

    CHECK(call_int(host, *script, "Idle") == 0);
    CHECK(call_int(host, *script, "Bad") == 0);
    CHECK(call_int(host, *script, "Push") == 15);
    for (int i = 0; i < 1200 && call_int(host, *script, "Counts") == 0; ++i) {
        sim.tick();
    }
    CHECK(call_int(host, *script, "Counts") == 100);
    CHECK(call_int(host, *script, "Finish") == 1);
    run(60); // the first ended, the second started
    CHECK(call_int(host, *script, "Counts") == 210);
    CHECK(call_int(host, *script, "User") == 8);
    CHECK(call_int(host, *script, "Clear") == 0);
    run(120);
    CHECK(call_int(host, *script, "Counts") == 211);
    CHECK(sim.world().mover(medic)->actions.empty());
    host.set_simulation(nullptr);
}

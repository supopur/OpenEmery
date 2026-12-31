// Ladder basket, install, cannon and bucket through the legacy script API against a bound
// oe::sim::Simulation.
#include "oe/model/vehicle_type.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

void run(Simulation& sim, float seconds) {
    for (int i = 0, n = static_cast<int>(std::lround(seconds / sim.dt())); i < n; ++i) {
        sim.tick();
    }
}

const char* kScript = R"(
int Setup()
{
    GameObjectList l("dlk");
    Vehicle v(l.GetObject(0));
    int mask = 0;
    if (!v.IsInstalled()) mask |= 1;
    if (v.IsBasketEmpty()) mask |= 2;
    if (v.GetInstallTargetID() == -1) mask |= 4;
    if (!v.IsReady()) mask |= 8;
    if (!v.IsCannonInUse()) mask |= 16;
    if (v.IsBucketUp()) mask |= 32;
    if (!v.IsWaterCannonActive()) mask |= 64;
    v.PushActionInstall(ACTION_NEWLIST, l.GetObject(0));
    return mask;
}

int AfterInstall()
{
    GameObjectList l("dlk");
    Vehicle v(l.GetObject(0));
    int mask = 0;
    if (v.IsInstalled() && v.IsReady()) mask |= 1;
    if (v.GetInstallTargetID() == -1) mask |= 2;
    GameObjectList lp("ff");
    Person p(lp.GetObject(0));
    if (!p.IsInDLKBasket() && !p.CanLeaveDLK() && !p.CanUseDLKCannon()) mask |= 4;
    p.PushActionEnterBasket(ACTION_NEWLIST, l.GetObject(0));
    v.PushActionWaterOn(ACTION_NEWLIST);
    Vehicle waw(Game::GetGameObjects("waw").GetObject(0));
    waw.PushActionWaterOn(ACTION_NEWLIST);
    return mask;
}

int InBasket()
{
    GameObjectList l("dlk");
    Vehicle v(l.GetObject(0));
    GameObjectList lp("ff");
    Person p(lp.GetObject(0));
    int mask = 0;
    if (p.IsInDLKBasket()) mask |= 1;
    if (!v.IsBasketEmpty()) mask |= 2;
    if (p.CanLeaveDLK()) mask |= 4;
    if (p.CanUseDLKCannon()) mask |= 8;
    if (!p.CanStopUseDLKCannon()) mask |= 16;
    if (p.GetEnteredCarID() == v.GetID()) mask |= 32;
    if (p.GetEnteredCarTargetID() == -1) mask |= 64;
    Vehicle waw(Game::GetGameObjects("waw").GetObject(0));
    if (!v.IsWaterCannonActive() && waw.IsWaterCannonActive()) mask |= 128;
    waw.PushActionWaterOff(ACTION_NEWLIST);
    p.PushActionUseCannon(ACTION_NEWLIST);
    v.PushActionWaterOff(ACTION_NEWLIST);
    v.PushActionMoveBucket(ACTION_APPEND, l.GetObject(0), false);
    return mask;
}

int AfterBucket()
{
    GameObjectList l("dlk");
    Vehicle v(l.GetObject(0));
    int mask = 0;
    Vehicle waw(Game::GetGameObjects("waw").GetObject(0));
    if (!v.IsWaterCannonActive() && !waw.IsWaterCannonActive()) mask |= 1;
    if (!v.IsBucketUp() && !v.IsBucketMoving()) mask |= 2;
    GameObjectList lp("ff");
    Person p(lp.GetObject(0));
    if (v.IsCannonInUse() && p.CanStopUseDLKCannon()) mask |= 4;
    p.PushActionStopUseCannon(ACTION_NEWLIST);
    p.PushActionBasketDown(ACTION_APPEND, Vector(1500.f, 0.f, 0.f));
    return mask;
}

int AfterLeaving()
{
    GameObjectList l("dlk");
    Vehicle v(l.GetObject(0));
    GameObjectList lp("ff");
    Person p(lp.GetObject(0));
    int mask = 0;
    if (!p.IsInDLKBasket() && v.IsBasketEmpty()) mask |= 1;
    v.PushActionDeinstall(ACTION_NEWLIST);
    return mask;
}

int AfterDeinstall()
{
    GameObjectList l("dlk");
    Vehicle v(l.GetObject(0));
    return v.IsInstalled() ? 0 : 1;
}

int Travel()
{
    GameObject *truck = Game::GetGameObjects("dlk").GetObject(0);
    GameObject *ff = Game::GetGameObjects("ff").GetObject(0);
    MoveResult mr = Commands::CheckMoveConditions(truck, truck, 0);
    if (mr.Mode == MOVE_ABORT) return -1;
    int mask = 0;
    if (mr.UnInstall) mask |= 1;
    if (mr.BasketDown) mask |= 2;
    Vector base = truck->GetTargetPoint(ff, TARGET_DLK_BASKET_BASE);
    Vector basket = truck->GetTargetPoint(ff, TARGET_DLK_BASKET);
    if (base.x > 400 && base.z == 0) mask |= 4;
    if (basket.z > 0) mask |= 8;
    return mask;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: ladder basket, install and bucket bridge") {
    SimSetup setup;
    model::UnitPrototype dlk;
    dlk.type = model::vehicle_type::kTurntableLadder;
    dlk.mover_class = model::MoverClass::Car;
    dlk.passengers = 2;
    setup.units["dlk.e4p"] = dlk;
    setup.vehicle_sizes["dlk.e4p"] = {800, 250};
    model::UnitPrototype waw;
    waw.type = 18; // VT_POLICE_WAW
    waw.mover_class = model::MoverClass::Car;
    setup.units["waw.e4p"] = waw;
    Simulation sim(setup);
    spawn(sim, ObjectKind::Vehicle, "waw.e4p", "waw", Vec3{0, 4000, 0});
    const ObjectId veh = spawn(sim, ObjectKind::Vehicle, "dlk.e4p", "dlk", Vec3{0, 0, 0});
    spawn(sim, ObjectKind::Person, "ff.e4p", "ff", Vec3{500, 0, 0});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("ladder_basket_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "Setup") == 127);
    run(sim, 1);
    CHECK(call_int(host, *sid, "Travel") == -1);
    run(sim, 5);
    CHECK(call_int(host, *sid, "Travel") == 5);
    CHECK(call_int(host, *sid, "AfterInstall") == 7);
    run(sim, 1);
    CHECK(call_int(host, *sid, "InBasket") == 255);
    CHECK(call_int(host, *sid, "Travel") == -1);
    run(sim, 3);
    CHECK(call_int(host, *sid, "AfterBucket") == 7);
    run(sim, 12);
    CHECK(sim.world().ladder(veh).basket_person == kNoObject);
    CHECK(call_int(host, *sid, "AfterLeaving") == 1);
    run(sim, 5);
    CHECK(call_int(host, *sid, "AfterDeinstall") == 1);
    CHECK(call_int(host, *sid, "Travel") == 4);

    // Calling the basket back from a window still sends the firefighter to the ground.
    const auto house = spawn(sim, ObjectKind::OpenHouse, "", "house", {0, 1000, 0});
    sim.execute(cmd::PushLadder{veh, LadderOp::Install, house, {}});
    run(sim, 5);
    sim.execute(cmd::PushLadder{veh, LadderOp::BasketUp, {}, {}});
    run(sim, 1);
    CHECK(call_int(host, *sid, "Travel") == -1);
    run(sim, 6);
    CHECK(call_int(host, *sid, "Travel") == 15);
    host.set_simulation(nullptr);
}

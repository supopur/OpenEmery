// Pulling, crane, loading, train waggons and base delivery of the legacy script API against a
// bound oe::sim::Simulation (Stage S5).
#include "oe/model/map.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               PlayerId owner = PlayerId{1}) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, owner});
    return id;
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

SimSetup setup() {
    SimSetup s;
    auto vehicle = [&](const char* name, int type) {
        model::UnitPrototype u;
        u.type = type;
        u.mover_class = model::MoverClass::Car;
        s.units[name] = u;
        s.vehicle_sizes[name] = {300, 120};
    };
    vehicle("crane.e4p", 1);
    vehicle("wreck.e4p", 3);
    vehicle("dozer.e4p", 100);
    vehicle("trailer.e4p", 101);
    vehicle("boat.e4p", 12);
    vehicle("boattrailer.e4p", 13);
    vehicle("loco.e4p", 3);
    return s;
}

const char* kScript = R"(
int ApproachPlank()
{
    GameObjectList lf("ff"); GameObject *Ff = lf.GetObject(0);
    GameObjectList lp("plank"); GameObject *Plank = lp.GetObject(0);
    Ff->PushActionMove(ACTION_NEWLIST, Plank, TARGET_OBJECTSURFACE);
    Ff->PushActionPull(ACTION_APPEND, Plank);
    return 1;
}

int PullStart()
{
    GameObjectList lf("ff"); GameObject *Ff = lf.GetObject(0);
    GameObjectList lp("plank"); GameObject *Plank = lp.GetObject(0);
    int mask = 0;
    if (!Ff->IsPulling()) mask |= 1;
    Ff->PushActionPull(ACTION_NEWLIST, Plank);
    if (Ff->IsCurrentAction("EActionPull")) mask |= 2;
    return mask;
}

int PullState()
{
    GameObjectList lf("ff"); GameObject *Ff = lf.GetObject(0);
    return Ff->IsPulling() ? 1 : 0;
}

int PullStop()
{
    GameObjectList lf("ff"); GameObject *Ff = lf.GetObject(0);
    Ff->PushActionStopPulling(ACTION_NEWLIST);
    return Ff->IsCurrentAction("EActionStopPulling") ? 1 : 0;
}

int CraneApproach()
{
    GameObjectList lc("crane"); Vehicle C(lc.GetObject(0));
    GameObjectList lw("wreck"); Vehicle W(lw.GetObject(0));
    GameObjectList lf("farwreck"); GameObject *Far = lf.GetObject(0);
    GameObjectList ld("dozer"); Vehicle D(ld.GetObject(0));
    if (!D.CanBeDropped(lw.GetObject(0))) return -5;
    if (!C.IsReady() || C.IsInstalled() || W.CanBeTaken(lc.GetObject(0))) return -1;
    Vector stand;
    if (!C.FindReachablePosition(Far, stand)) return -2;
    if (stand.x < 18500.f || stand.x > 19700.f || stand.y < -1.f || stand.y > 1.f) return -3;
    float x = 0.f, y = 0.f, z = 0.f;
    if (!C.FindReachablePosition(Far, x, y, z) || x != stand.x || y != stand.y) return -4;
    return 1;
}

int CanReachWreck()
{
    GameObjectList lc("crane"); Vehicle C(lc.GetObject(0));
    GameObjectList lw("wreck");
    return C.CanBeTaken(lw.GetObject(0)) ? 1 : 0;
}

int CraneQueries()
{
    GameObjectList lc("crane"); Vehicle C(lc.GetObject(0));
    GameObjectList lw("wreck"); GameObject *W = lw.GetObject(0);
    GameObjectList lf("farwreck"); GameObject *Far = lf.GetObject(0);
    Vector Near; Near.Set(100.0, 400.0, 0.0);
    int mask = 0;
    if (C.CanBeTaken(W)) mask |= 1;
    if (!C.CanBeTaken(Far)) mask |= 2;
    if (!C.CanBeDropped(Near)) mask |= 4;
    if (!C.IsUplifted() && !C.IsUplifting()) mask |= 8;
    C.PushActionLiftWithCrane(ACTION_NEWLIST, W);
    if (C.IsCurrentAction("EActionLiftWithCrane")) mask |= 16;
    return mask;
}

int CraneCarrying()
{
    GameObjectList lc("crane"); Vehicle C(lc.GetObject(0));
    GameObjectList lw("wreck"); GameObject *W = lw.GetObject(0);
    GameObjectList lf("farwreck"); GameObject *Far = lf.GetObject(0);
    Vector Near; Near.Set(100.0, 400.0, 0.0);
    Vector Far2; Far2.Set(100.0, 40000.0, 0.0);
    int mask = 0;
    if (C.CanBeDropped(W)) return -1;
    if (C.IsCarryingAnything()) mask |= 1;
    if (C.GetCarriedObjects().GetNumObjects() == 1) mask |= 2;
    if (!C.CanBeTaken(Far)) mask |= 4;
    if (C.CanBeDropped(Near) && C.CanBeDropped(100.0, 400.0, 0.0)) mask |= 8;
    if (!C.CanBeDropped(Far2)) mask |= 16;
    if (C.CheckUnloadPossible(W, Near) && !C.CheckUnloadPossible(Far, Near)) mask |= 32;
    return mask;
}

int CraneDrop()
{
    GameObjectList lc("crane"); GameObject *C = lc.GetObject(0);
    Vector Near; Near.Set(100.0, 400.0, 0.0);
    C->PushActionDropWithCrane(ACTION_NEWLIST, Near);
    return C->IsCurrentAction("EActionDropWithCrane") ? 1 : 0;
}

int LoadDozer()
{
    GameObjectList lt("trailer"); Vehicle T(lt.GetObject(0));
    GameObjectList ld("dozer"); GameObject *D = ld.GetObject(0);
    int mask = 0;
    if (!T.HasVehicleUploaded() && !T.HasBoatUploaded()) mask |= 1;
    D->PushActionLoadUp(ACTION_NEWLIST, lt.GetObject(0));
    return mask;
}

int DozerLoaded()
{
    GameObjectList lt("trailer"); Vehicle T(lt.GetObject(0));
    int mask = 0;
    if (T.HasVehicleUploaded()) mask |= 1;
    if (!T.HasBoatUploaded()) mask |= 2;
    return mask;
}

int UnloadTrailer()
{
    GameObjectList lt("trailer"); GameObject *T = lt.GetObject(0);
    T->PushActionUnload(ACTION_NEWLIST);
    return 1;
}

int LoadBoat()
{
    GameObjectList lt("boattrailer"); GameObject *T = lt.GetObject(0);
    GameObjectList lb("boat"); GameObject *B = lb.GetObject(0);
    T->PushActionLoadUp(ACTION_NEWLIST, B);
    return 1;
}

int BoatLoaded()
{
    GameObjectList lt("boattrailer"); Vehicle T(lt.GetObject(0));
    return (T.HasBoatUploaded() ? 1 : 0) + (T.HasVehicleUploaded() ? 2 : 0);
}

int Train()
{
    GameObjectList ll("loco"); Vehicle L(ll.GetObject(0));
    GameObjectList lw("waggon"); GameObject *W1 = lw.GetObject(0); GameObject *W2 = lw.GetObject(1);
    int mask = 0;
    if (L.AddTrainWaggon(W1)) mask |= 1;
    if (L.AddTrainWaggon(W2)) mask |= 2;
    if (!L.AddTrainWaggon(W1)) mask |= 4;
    if (L.RemoveTrainWaggon(W1)) mask |= 8;
    if (!L.RemoveTrainWaggon(W1)) mask |= 16;
    return mask;
}

int PutInBase()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    Cop->PushActionPutInBase(ACTION_NEWLIST);
    return Cop->IsCurrentAction("EActionPutInBase") ? 1 : 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: pulling nearby debris keeps a crew in the upper of two overlapping rooms") {
    model::Map map;
    for (std::uint32_t i = 1; i <= 2; ++i) {
        auto& room = map.objects.emplace_back();
        room.id = i;
        room.kind = model::MapObjectKind::OpenHouse;
        room.position.z = i == 1 ? 0.f : 200.f;
        room.rotation = rotation_z(0);
        room.bounds = {{-300, -300, room.position.z}, {300, 300, room.position.z + 150}};
    }
    Simulation sim(map, setup());
    const auto worker = spawn(sim, ObjectKind::Person, "", "ff", {100, 0, 200});
    const auto debris = spawn(sim, ObjectKind::Object, "", "plank", {0, 0, 200}, kNoPlayer);
    sim.execute(cmd::SetPersonBehaviour{worker, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, ObjectId{2}});
    REQUIRE(sim.open_house_at({80, 0, 0}) == ObjectId{1});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("towing_test.script", kScript);
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "ApproachPlank") == 1);
    const auto& actions = sim.world().mover(worker)->actions;
    REQUIRE(actions.size() == 2);
    CHECK(actions.front().target.z == 200);
    run(sim, 2);
    CHECK(sim.world().mover(worker)->house == ObjectId{2});
    CHECK(sim.world().position(sim.world().slot(debris)).z == 200);
    CHECK(sim.world().mover(worker)->pulling == debris);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: towing, cranes and loading bridge") {
    Simulation sim(setup());
    spawn(sim, ObjectKind::Person, "ff.e4p", "ff", Vec3{0, -2000, 0});
    spawn(sim, ObjectKind::Object, "plank.e4p", "plank", Vec3{100, -2000, 0}, kNoPlayer);
    const ObjectId crane = spawn(sim, ObjectKind::Vehicle, "crane.e4p", "crane", Vec3{0, 0, 0});
    const ObjectId wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", "wreck", Vec3{600, 0, 0}, kNoPlayer);
    spawn(sim, ObjectKind::Vehicle, "wreck.e4p", "farwreck", Vec3{20000, 0, 0}, kNoPlayer);
    const ObjectId trailer = spawn(sim, ObjectKind::Vehicle, "trailer.e4p", "trailer", Vec3{0, 5000, 0});
    const ObjectId dozer = spawn(sim, ObjectKind::Vehicle, "dozer.e4p", "dozer", Vec3{-500, 5000, 0});
    const ObjectId btr = spawn(sim, ObjectKind::Vehicle, "boattrailer.e4p", "boattrailer", Vec3{0, 8000, 0});
    spawn(sim, ObjectKind::Vehicle, "boat.e4p", "boat", Vec3{-300, 8000, 0});
    spawn(sim, ObjectKind::Vehicle, "loco.e4p", "loco", Vec3{0, 11000, 0}, kNoPlayer);
    spawn(sim, ObjectKind::Object, "waggon.e4p", "waggon", Vec3{-900, 11000, 0}, kNoPlayer);
    spawn(sim, ObjectKind::Object, "waggon.e4p", "waggon", Vec3{-1500, 11000, 0}, kNoPlayer);
    (void)btr;

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("towing_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    SUBCASE("pulling") {
        CHECK(call_int(host, *sid, "PullStart") == 3);
        run(sim, 0.5f);
        CHECK(call_int(host, *sid, "PullState") == 1);
        CHECK(call_int(host, *sid, "PullStop") == 1);
        run(sim, 0.3f);
        CHECK(call_int(host, *sid, "PullState") == 0);
    }
    SUBCASE("crane approach and pickup height") {
        sim.execute(cmd::SetPosition{dozer, {-3000, 5000, 0}});
        CHECK(call_int(host, *sid, "CraneApproach") == 1);
        sim.execute(cmd::SetPosition{wreck, {600, 0, 351}});
        CHECK(call_int(host, *sid, "CanReachWreck") == 0);
        sim.execute(cmd::SetPosition{wreck, {600, 0, 350}});
        CHECK(call_int(host, *sid, "CanReachWreck") == 1);
    }
    SUBCASE("crane") {
        CHECK(call_int(host, *sid, "CraneQueries") == 31);
        run(sim, 4.5f);
        CHECK(sim.world().ladder(crane).installed);
        CHECK(call_int(host, *sid, "CraneCarrying") == 63);
        CHECK(sim.world().mover(wreck)->loaded_on == crane);
        CHECK(call_int(host, *sid, "CraneDrop") == 1);
        run(sim, 0.4f);
        CHECK(sim.world().mover(crane)->carried_objects.empty());
        CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    }
    SUBCASE("trailer and boat") {
        CHECK(call_int(host, *sid, "LoadDozer") == 1);
        run(sim, 0.4f);
        CHECK(call_int(host, *sid, "DozerLoaded") == 3);
        CHECK(sim.world().mover(dozer)->loaded_on == trailer);
        CHECK(call_int(host, *sid, "UnloadTrailer") == 1);
        run(sim, 0.4f);
        CHECK(call_int(host, *sid, "DozerLoaded") == 2);
        CHECK(call_int(host, *sid, "LoadBoat") == 1);
        run(sim, 0.4f);
        CHECK(call_int(host, *sid, "BoatLoaded") == 1);
    }
    SUBCASE("train and base") {
        CHECK(call_int(host, *sid, "Train") == 31);
        // Nothing to put into the base.
        spawn(sim, ObjectKind::Person, "cop.e4p", "cop", Vec3{0, -4000, 0});
        CHECK(call_int(host, *sid, "PutInBase") == 1);
    }
    host.set_simulation(nullptr);
}

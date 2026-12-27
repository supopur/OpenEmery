// Police, evacuation and carrying actions of the legacy script API against a bound
// oe::sim::Simulation (Stage S4).
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>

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

const char* kScript = R"(
int TestQueue()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    GameObjectList lb("block"); GameObject *Block = lb.GetObject(0);
    int mask = 0;
    if (!Cop->IsCarryingObjects() && !Cop->IsCarryingAnything()) mask |= 1;
    Cop->PushActionHalt(ACTION_NEWLIST, 250.0, HALT_PERSONS);
    if (Cop->IsCurrentAction("EActionHalt")) mask |= 2;
    Cop->PushActionTag(ACTION_NEWLIST, "stopped");
    if (Cop->IsCurrentAction("EActionTag")) mask |= 4;
    Cop->PushActionRedirect(ACTION_NEWLIST);
    if (Cop->IsCurrentAction("EActionRedirect")) mask |= 8;
    Cop->PushActionRiotPickUp(ACTION_NEWLIST, Block);
    if (Cop->IsCurrentAction("EActionPickUp")) mask |= 16;
    return mask;
}

int CheckSignal()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    if (Cop->IsCurrentAnimation("sendvehicle")) return 1;
    if (Cop->IsCurrentAnimation("cough")) return 2;
    if (Cop->IsCurrentAnimation("idle")) return 3;
    return 0;
}

int TestCarry()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    GameObjectList lb("block"); GameObject *Block = lb.GetObject(0);
    int mask = 0;
    Cop->PushActionPickUp(ACTION_NEWLIST, Block);
    return mask;
}

int CarryState()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    GameObjectList lb("block"); GameObject *Block = lb.GetObject(0);
    GameObjectList carried = Cop->GetCarriedObjects();
    int mask = 0;
    if (Cop->IsCarryingObjects()) mask |= 1;
    if (Cop->IsCarryingAnything()) mask |= 2;
    if (carried.GetNumObjects() == 1) mask |= 4;
    if (carried.GetNumObjects() == 1 && carried.GetObject(0)->GetID() == Block->GetID()) mask |= 8;
    return mask;
}

int DropIt()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    Cop->PushActionDrop(ACTION_NEWLIST);
    return 1;
}

int TestGangster()
{
    GameObjectList lg("gangster"); Person G(lg.GetObject(0));
    int mask = 0;
    if (!G.GetDisableGangsterSymbol()) mask |= 1;
    G.SetDisableGangsterSymbol(true);
    if (G.GetDisableGangsterSymbol()) mask |= 2;
    G.SetDisableGangsterSymbol(false);
    if (!G.GetDisableGangsterSymbol()) mask |= 4;
    return mask;
}

int TestRoadblock()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    GameObjectList lv("car"); Vehicle V(lv.GetObject(0));
    int mask = 0;
    if (!V.WasStoppedByRoadblock()) mask |= 1;
    Cop->PushActionHalt(ACTION_NEWLIST, 400.0, HALT_BOTH);
    return mask;
}

int RoadblockState()
{
    GameObjectList lv("car"); Vehicle V(lv.GetObject(0));
    return V.WasStoppedByRoadblock() ? 1 : 0;
}

int TestPeople()
{
    GameObjectList lc("cop"); GameObject *Cop = lc.GetObject(0);
    GameObjectList lg("gangster"); GameObject *G = lg.GetObject(0);
    Vector Where; Where.Set(0.0, 0.0, 0.0);
    Cop->PushActionNegotiate(ACTION_NEWLIST, G);
    int mask = 0;
    if (Cop->IsCurrentAction("EActionNegotiate")) mask |= 1;
    Cop->PushActionAskPerson(ACTION_NEWLIST, G);
    if (Cop->IsCurrentAction("EActionAskPerson")) mask |= 2;
    Cop->PushActionScoutArea(ACTION_APPEND);
    if (!Cop->IsCurrentAction("EActionAskPerson")) return -1;
    Cop->PushActionScoutArea(ACTION_NEWLIST);
    if (!Cop->IsCurrentAction("EActionScout")) return -2;
    Cop->PushActionSendPeople(ACTION_NEWLIST, 250.0, Where);
    if (Cop->IsCurrentAction("EActionSendPeople")) mask |= 4;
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

TEST_CASE("script: police and carrying actions bridge") {
    Simulation sim(SimSetup{});
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", "cop", Vec3{0, 0, 0});
    const ObjectId block = spawn(sim, ObjectKind::Object, "roadblock.e4p", "block", Vec3{100, 0, 0});
    const ObjectId gangster = spawn(sim, ObjectKind::Person, "g.e4p", "gangster", Vec3{200, 0, 0}, kNoPlayer);
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", Vec3{-100, 50, 0}, kNoPlayer);
    (void)gangster;

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("police_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    sim.execute(cmd::SetObjectAnimation{cop, cmd::AnimOp::Play, "idle"});
    sim.execute(cmd::SwitchAnim{cop, "cough", ActionInsert::NewList, 1});
    sim.tick();
    CHECK(call_int(host, *sid, "CheckSignal") == 2);
    cmd::PushOrder redirect;
    redirect.object = cop;
    redirect.kind = OrderKind::Redirect;
    redirect.insert = ActionInsert::NewList;
    sim.execute(redirect);
    sim.tick();
    CHECK(call_int(host, *sid, "CheckSignal") == 1);
    sim.execute(cmd::ClearActions{cop});
    CHECK(call_int(host, *sid, "CheckSignal") == 3);

    CHECK(call_int(host, *sid, "TestQueue") == 31);
    sim.execute(cmd::ClearActions{cop});

    CHECK(call_int(host, *sid, "TestCarry") == 0);
    run(sim, 0.5f);
    CHECK(call_int(host, *sid, "CarryState") == 15);
    CHECK((sim.world().flags(sim.world().slot(block)) & kHidden) != 0);
    CHECK(call_int(host, *sid, "DropIt") == 1);
    run(sim, 0.5f);
    CHECK(call_int(host, *sid, "CarryState") == 0);
    CHECK((sim.world().flags(sim.world().slot(block)) & kHidden) == 0);

    CHECK(call_int(host, *sid, "TestGangster") == 7);

    sim.execute(cmd::SetHeading{cop, 3.14159265f});
    CHECK(call_int(host, *sid, "TestRoadblock") == 1);
    run(sim, 0.2f);
    CHECK(call_int(host, *sid, "RoadblockState") == (sim.world().mover(car) ? 1 : 0));

    CHECK(call_int(host, *sid, "TestPeople") == 7);
    host.set_simulation(nullptr);
}

TEST_CASE("script: mission vetoes a police halt per vehicle and pedestrian") {
    Simulation sim(SimSetup{});
    const auto cop = spawn(sim, ObjectKind::Person, "cop", "cop", {});
    const auto car = spawn(sim, ObjectKind::Vehicle, "car", "car", {-100, 50, 0}, kNoPlayer);
    const auto dealer = spawn(sim, ObjectKind::Person, "p", "dealer", {100, 0, 0}, kNoPlayer);
    const auto witness = spawn(sim, ObjectKind::Person, "p", "witness", {200, 0, 0}, kNoPlayer);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    auto sid = (*host)->load_source("halt.script", R"(
int calls = 0;
int Count() { return calls; }
object HaltMission : MissionScript
{
    bool OnHalt(Person *officer, GameObject *receiver)
    {
        if (officer->HasName("cop")) calls++;
        return receiver->HasName("witness");
    }
};
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    sim.execute(cmd::SetHeading{cop, 3.14159265f});
    cmd::PushOrder halt;
    halt.object = cop;
    halt.kind = OrderKind::Halt;
    halt.value = 400;
    halt.halt_type = 2;
    halt.insert = ActionInsert::NewList;
    sim.execute(halt);
    run(sim, 0.5f);
    CHECK(call_int(**host, *sid, "Count") == 3);
    CHECK_FALSE(sim.world().mover(car)->stopped_by_roadblock);
    CHECK(sim.world().mover(dealer)->halted_time <= 0);
    CHECK(sim.world().mover(witness)->halted_time > 0);
    sim.execute(halt);
    run(sim, 0.5f);
    CHECK(call_int(**host, *sid, "Count") == 6);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: mission upgrades an arrest to a fight then observes the link") {
    Simulation sim(SimSetup{});
    const auto officer = spawn(sim, ObjectKind::Person, "cop", "cop", {});
    const auto suspect = spawn(sim, ObjectKind::Person, "person", "customer", {10, 0, 0}, kNoPlayer);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    sim.execute(cmd::SetMissionActive{true});
    auto sid = (*host)->load_source("arrest_callback.script", R"(
int attempts = 0;
int links = 0;
int Result() { return attempts * 10 + links; }
object ArrestMission : MissionScript
{
    ActionCallbackResult OnPreAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionArrestPerson") {
            attempts++;
            if (!data->Parameters[1].bValue) {
                Actor target = Game::GetActor(data->Parameters[0].iValue);
                data->Owner->PushActionArrest(ACTION_INSERTAFTERFIRST, &target, true);
                return ACTION_SKIP;
            }
        }
        return ACTION_CONTINUE;
    }
    void OnPostAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionLinkPerson") {
            Actor target = Game::GetActor(data->Parameters[0].iValue);
            if (target.HasName("customer")) links++;
        }
    }
};
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    sim.execute(cmd::Arrest{officer, suspect});
    run(sim, 5);
    CHECK(call_int(**host, *sid, "Result") == 21);
    CHECK(sim.world().mover(officer)->linked == suspect);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: OEPolice::Escape and SetArrestResistance reject invalid inputs") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car", "car", {0, 0, 0});
    const ObjectId crook = spawn(sim, ObjectKind::Person, "p", "crook", {100, 0, 0}, kNoPlayer);

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("police_invalid.script", R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int CheckEscape(float bad_seconds)
{
    GameObject *car = Find("car");
    OEPolice::Escape(NULL, 5.0f);
    OEPolice::Escape(car, -1.0f);
    OEPolice::Escape(car, bad_seconds);
    if (car->GetNumActions() != 0) return -1;
    OEPolice::Escape(car, 2.0f);
    if (car->GetNumActions() != 1) return -2;
    return 1;
}

int CheckResistance(float bad_chance)
{
    GameObject *crook = Find("crook");
    OEPolice::SetArrestResistance(crook, 0.4f, OEPolice::RESIST_FLEE);
    OEPolice::SetArrestResistance(crook, bad_chance, OEPolice::RESIST_SHOVE);
    if (OEPolice::GetArrestResistance(crook) < 0.39f || OEPolice::GetArrestResistance(crook) > 0.41f) return -1;
    return 1;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const Value args[] = {Value{nan}};
    auto r1 = host.call_function(*sid, "CheckEscape", args);
    REQUIRE(r1);
    CHECK(std::get<std::int64_t>(*r1) == 1);
    CHECK(sim.world().mover(car)->actions.size() == 1);

    auto r2 = host.call_function(*sid, "CheckResistance", args);
    REQUIRE(r2);
    CHECK(std::get<std::int64_t>(*r2) == 1);
    CHECK(sim.persons().find(crook)->resist_chance == doctest::Approx(0.4f));
    CHECK(sim.persons().find(crook)->resist_modes == kResistFlee);
    host.set_simulation(nullptr);
}

TEST_CASE("script: a profiler approaches a house from outside and a scout scans the area") {
    SimSetup setup;
    setup.units["hall"].doors = {{{120, 0, 0}, model::DoorUse::None, true, {}, {}, 1}};
    Simulation sim(setup);
    const auto& w = sim.world();
    const auto cop = spawn(sim, ObjectKind::Person, "cop", "cop", {420, 0, 0});
    const auto hall = spawn(sim, ObjectKind::OpenHouse, "hall", "hall", {}, kNoPlayer);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("profiler.script", R"(
int Approach()
{
    GameObjectList people("cop");
    GameObjectList buildings("hall");
    GameObject *cop = people.GetObject(0);
    GameObject *hall = buildings.GetObject(0);
    cop->PushActionMove(ACTION_NEWLIST, hall, TARGET_MEGAPHONE_DISTANCE);
    cop->PushActionTurnTo(ACTION_APPEND, hall);
    cop->PushActionNegotiate(ACTION_APPEND, hall);
    cop->PushActionAskPerson(ACTION_NEWLIST, hall);
    return cop->GetNumActions();
}
int Scan()
{
    GameObjectList people("cop");
    GameObject *cop = people.GetObject(0);
    cop->PushActionScoutArea(ACTION_NEWLIST);
    return cop->IsCurrentAction("EActionScout") ? 1 : 0;
}
)");
    REQUIRE_MESSAGE(sid, sid.error().message);
    CHECK(call_int(**host, *sid, "Approach") == 3);
    const auto& q = w.mover(cop)->actions;
    REQUIRE_FALSE(q.empty());
    CHECK(q.front().type == Action::Type::Move);
    CHECK(q.front().target.x == doctest::Approx(200 + w.radius_xy(w.slot(cop)) + w.radius_xy(w.slot(hall))));
    run(sim, 4);
    CHECK_FALSE(w.mover(cop)->house);
    CHECK(sim.equipment(cop) == model::kEquipMegaphone);

    bool scan_finished = false;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::PostAction && call.name == "EActionScout")
            scan_finished = call.params[0] == -2;
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::SetEquipment{cop, model::kEquipLaptop});
    CHECK(call_int(**host, *sid, "Scan") == 1);
    run(sim, 5);
    CHECK_FALSE(scan_finished);
    CHECK(sim.equipment(cop) == 0);
    run(sim, 2);
    REQUIRE_FALSE(q.empty());
    CHECK(q.front().phase == kScoutAreaPhase);
    CHECK_FALSE(scan_finished);
    run(sim, 3);
    REQUIRE_FALSE(q.empty());
    CHECK(sim.animation_name(q.front().path) == "scout_standup");
    CHECK_FALSE(scan_finished);
    run(sim, 2);
    CHECK(scan_finished);
    CHECK(sim.equipment(cop) == model::kEquipLaptop);
    CHECK(w.mover(cop)->actions.empty());
    (*host)->set_simulation(nullptr);
}

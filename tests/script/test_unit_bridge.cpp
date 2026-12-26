// Legacy unit actions and queries running against a bound oe::sim::Simulation: a
// command script's PushActions moves units, seats them in vehicles and gets them out.
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup unit_setup() {
    SimSetup s;
    model::UnitPrototype rtw;
    rtw.type = 24; // VT_AMBULANCE_RTW
    rtw.passengers = 2;
    rtw.transports = 1;
    rtw.doors = {{{80, -50, 60}, model::DoorUse::Person, false}, {{-150, 0, 60}, model::DoorUse::Special, false}};
    s.units["rtw.e4p"] = rtw;
    s.vehicle_sizes["rtw.e4p"] = {300, 120};
    model::UnitPrototype heli;
    heli.type = 22; // VT_AMBULANCE_RHC
    heli.mover_class = model::MoverClass::Airplane;
    heli.passengers = 2;
    s.units["rhc.e4p"] = heli;
    model::UnitPrototype house;
    house.doors = {{{0, -300, 0}, model::DoorUse::None, true, {}, {}, 7700, 0, {0, -1, 0}}};
    s.units["house.e4p"] = house;
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(id);
        if (!m || m->actions.empty()) {
            return true;
        }
    }
    return false;
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

// A command in the style of the base game's EnterCar, EmptyCar and MoveTo; written
// for this test.
const char* kScript = R"(
object TestBoard : CommandScript
{
    TestBoard() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Vehicle v(Target);
        TargetPoint door = TARGET_PASSENGERDOOR;
        if (v.GetVehicleType() != VT_AMBULANCE_RTW)
            door = TARGET_REARDOOR;
        Caller->PushActionMove(ACTION_NEWLIST, Target, door);
        Caller->PushActionTurnTo(ACTION_APPEND, Target);
        Caller->PushActionEnterCar(ACTION_APPEND, Target);
    }
};

object TestUnload : CommandScript
{
    TestUnload() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Vehicle v(Caller);
        v.PushActionWait(ACTION_NEWLIST, 0.05f);
        PersonList l = v.GetPassengers();
        for (int i = 0; i < l.GetNumPersons(); i++)
            l.GetPerson(i)->PushActionLeaveCar(ACTION_NEWLIST, Target);
    }
};

object TestWalk : CommandScript
{
    MoveResult mr;
    TestWalk() {}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID)
    {
        mr = Commands::CheckMoveConditions(Caller, Target, childID);
        return mr.Mode != MOVE_ABORT;
    }
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        if (mr.Mode == MOVE_TO_POSITION)
            Caller->PushActionMove(ACTION_NEWLIST, mr.Target, true);
        else if (mr.Mode == MOVE_INTO_HOUSE)
        {
            Caller->PushActionMove(ACTION_NEWLIST, mr.Intermediate1, true);
            Caller->PushActionEnterHouse(ACTION_APPEND, &mr.EnterHouse);
            Caller->PushActionMove(ACTION_APPEND, mr.Target, true);
        }
        else if (mr.Mode == MOVE_HOUSE_TO_POSITION)
        {
            Caller->PushActionMove(ACTION_NEWLIST, mr.Intermediate1, true);
            Caller->PushActionLeaveHouse(ACTION_APPEND, &mr.LeaveHouse);
            Caller->PushActionMove(ACTION_APPEND, mr.Target, true);
        }
    }
};

GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int CheckQueueQueries()
{
    GameObject *p = Find("medic");
    p->PushActionMove(ACTION_NEWLIST, Vector(900.f, 100.f, 0.f));
    if (p->IsMoving() || p->IsIdle()) return -1;
    p->PushActionWait(ACTION_NEWLIST, 0.f);
    if (!p->IsWaiting() || !p->IsCurrentAction("eAcTiOnWaIt")) return -2;
    p->PushActionNOP(ACTION_INSERT);
    if (p->IsWaiting() || !p->IsCurrentAction("EActionNOP") || p->GetNumActions() != 2) return -3;
    p->PushActionDogDig(ACTION_NEWLIST, 1.f);
    if (p->IsWaiting() || !p->IsCurrentAction("EActionDogDig")) return -4;
    p->PushActionInterruptAnim(ACTION_NEWLIST, "kneeldown");
    if (!p->IsCurrentAction("EActionInterruptAnim")) return -5;
    p->PushActionDisappear(ACTION_NEWLIST, 1.f, 0.f, false);
    if (p->GetNumActions() != 1 || !p->IsCurrentAction("EActionDisappear")) return -6;
    p->PushActionDisappear(ACTION_REPLACEFIRST, 1.f, 0.f, false);
    if (p->GetNumActions() != 1 || !p->IsCurrentAction("EActionDisappear")) return -7;
    p->PushActionMoveWithHose(ACTION_NEWLIST, Vector(900.f, 100.f, 0.f));
    if (!p->IsCurrentAction("EActionMoveWithHose") || p->IsCurrentAction("EActionFindPath")) return -8;
    GameObject *v = Find("van");
    v->PushActionMoveFollow(ACTION_NEWLIST, p, 100.f, 200.f);
    if (!v->IsCurrentAction("EActionFindPath") || v->IsCurrentAction("EActionMove")) return -9;
    v->ClearActions();
    p->ClearActions();
    return 1;
}

int CheckGetawayRole()
{
    Vehicle van(Find("van"));
    Vehicle other(Find("other"));
    if (van.GetVehicleType() != VT_AMBULANCE_RTW) return -1;
    van.SetVehicleRole(VT_GANGSTER_GETAWAY);
    if (van.GetVehicleType() != VT_GANGSTER_GETAWAY) return -2;
    if (other.GetVehicleType() != VT_AMBULANCE_RTW) return -3;
    return 1;
}

int QueueOrder()
{
    GameObject *p = Find("medic");
    p->PushActionWait(ACTION_NEWLIST, 10.0f);
    p->PushActionWait(ACTION_APPEND, 20.0f);
    p->PushActionTurnTo(ACTION_INSERT, Vector(0.f, 100.f, 0.f));
    p->PushActionSwitchAnim(ACTION_INSERTAFTERFIRST, "kneeldown");
    if (p->GetNumActions() != 4) return -1;
    if (!p->IsCurrentAction("EActionTurnTo")) return -2;
    if (!p->HasAnyAction() || p->IsMoving()) return -3;
    p->ClearActions();
    if (p->HasAnyAction()) return -4;
    return 1;
}

int Queries()
{
    Person medic(Find("medic"));
    Vehicle rtw(Find("rtw"));
    Vehicle heli(Find("rhc"));
    if (medic.GetEnteredCarID() != rtw.GetID()) return -1;
    if (Game::ExistsFreeVehicle(VT_AMBULANCE_RTW, 1, 0)) return -21;
    if (!Game::ExistsFreeVehicle(VT_AMBULANCE_RTW, 0, 1)) return -22;
    if (Game::GetNumActors(ACTOR_OPEN_HOUSE) != 1) return -23;
    if (rtw.GetNumPassengers() != 2 || rtw.GetFreePassengers() != 0) return -2;
    if (rtw.GetNumTransported() != 0 || rtw.GetFreeTransports() != 1) return -3;
    if (rtw.GetTransports().GetNumPersons() != 0) return -4;
    if (rtw.GetVehicleType() != VT_AMBULANCE_RTW || heli.GetVehicleType() != VT_AMBULANCE_RHC) return -5;
    if (!heli.IsOnGround() || rtw.IsOnGround()) return -6;
    PersonList crew = rtw.GetPassengers();
    if (crew.GetNumPersons() != 2 || crew.GetPerson(0)->GetID() != medic.GetID()) return -7;
    if (crew.GetPerson(5)->IsValid()) return -8;
    PersonList byName("doctor");
    if (byName.GetNumPersons() != 1) return -9;
    if (Commands::IsEnterCarPossible(&medic)) return -10; // already in a car
    return 1;
}

int TakeOff()
{
    GameObject *heli = Find("rhc");
    heli->PushActionFlyTo(ACTION_NEWLIST, Vector(2000.f, 0.f, 0.f), true, 90.f);
    return 1;
}

int Away()
{
    GameObject *rtw = Find("rtw");
    rtw->PushActionReturnToBase(ACTION_NEWLIST);
    GameObject *doctor = Find("doctor");
    doctor->PushActionWait(ACTION_NEWLIST, 0.5f);
    doctor->PushActionDeleteOwner(ACTION_APPEND);
    return 1;
}

float PointX(const char *target, const char *caller, int tp)
{
    GameObject *t = Find(target);
    return t->GetTargetPoint(Find(caller), (TargetPoint)tp).x;
}

float PointY(const char *target, const char *caller, int tp)
{
    GameObject *t = Find(target);
    return t->GetTargetPoint(Find(caller), (TargetPoint)tp).y;
}

float CommandPosX()
{
    return Game::GetCommandPos().x;
}

int Priority()
{
    return Input::PriorityKeyPressed() ? 1 : 0;
}
)";

} // namespace

TEST_CASE("script: a getaway reports its new vehicle role without changing its prototype") {
    Simulation sim(unit_setup());
    spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "van", {});
    spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "other", {500, 0, 0});
    vfs::Vfs empty_vfs;
    auto host = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/unit_test.script", kScript);
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "CheckGetawayRole") == 1);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: queue queries distinguish waiting, movement and single-entry actions") {
    Simulation sim(unit_setup());
    const ObjectId medic = spawn(sim, ObjectKind::Person, "", "medic", {600, -700, 0});
    spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "van", {});
    vfs::Vfs empty_vfs;
    auto host = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/unit_test.script", kScript);
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "CheckQueueQueries") == 1);
    CHECK(sim.world().mover(medic)->actions.empty());
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: unit actions move units in the simulation") {
    Simulation sim(unit_setup());
    const ObjectId rtw = spawn(sim, ObjectKind::Vehicle, "rtw.e4p", "rtw", {0, 0, 0});
    const ObjectId heli = spawn(sim, ObjectKind::Vehicle, "rhc.e4p", "rhc", {0, 3000, 0});
    const ObjectId medic = spawn(sim, ObjectKind::Person, "", "medic", {600, -700, 0});
    const ObjectId doctor = spawn(sim, ObjectKind::Person, "", "doctor", {700, -700, 0});
    const ObjectId house = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {-3000, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/unit_test.script", kScript);
    REQUIRE(sid);

    // Queue order through the insert modes.
    CHECK(call_int(*host, *sid, "QueueOrder") == 1);

    // Target points: the person door of the vehicle, outside it on the right.
    const auto point = [&](const char* target, const char* caller, int tp) {
        const Value args[] = {std::string(target), std::string(caller), std::int64_t{tp}};
        auto x = host->call_function(*sid, "PointX", args);
        auto y = host->call_function(*sid, "PointY", args);
        REQUIRE(x);
        REQUIRE(y);
        return Vec3{static_cast<float>(std::get<double>(*x)), static_cast<float>(std::get<double>(*y)), 0};
    };
    const Vec3 door = point("rtw", "medic", 3); // TARGET_PASSENGERDOOR
    CHECK(door.x == doctest::Approx(80));
    CHECK(door.y == doctest::Approx(-110));
    const Vec3 rear = point("rtw", "medic", 4); // TARGET_REARDOOR
    CHECK(rear.x == doctest::Approx(-210));
    const Vec3 treat = point("medic", "doctor", 17); // TARGET_TREATMENT: next to the person
    CHECK(distance_xy(treat, pos(sim, medic)) == doctest::Approx(65));

    // A vehicle target must not insert a walk to an unrelated earlier click.
    for (const Vec3 click : {Vec3{}, Vec3{900, 600, 0}}) {
        set_command_position(click);
        const Value args[] = {game_object_ref(medic), game_object_ref(rtw), std::int64_t{0}};
        auto ok = host->call_method(*sid, "TestWalk", "CheckTarget", args);
        REQUIRE(ok);
        CHECK_FALSE(std::get<bool>(*ok));
    }

    // Two people board through a command's PushActions: move to the door, turn, get in.
    for (const ObjectId p : {medic, doctor}) {
        const Value args[] = {game_object_ref(p), game_object_ref(rtw), std::int64_t{0}};
        REQUIRE(host->call_method(*sid, "TestBoard", "PushActions", args));
        const auto& q = sim.world().mover(p)->actions;
        REQUIRE(q.size() == 3);
        CHECK(q[0].type == Action::Type::Move);
        CHECK(distance_xy(q[0].target, door) < 1);
        CHECK(q[1].type == Action::Type::TurnTo);
        CHECK(q[2].type == Action::Type::EnterVehicle);
    }
    REQUIRE(run_until_idle(sim, medic, 30));
    REQUIRE(run_until_idle(sim, doctor, 30));
    CHECK(sim.world().mover(rtw)->passengers == std::vector<ObjectId>{medic, doctor});
    CHECK(call_int(*host, *sid, "Queries") == 1);

    // Everyone out: the vehicle stops, the crew gets out at the door.
    {
        const Value args[] = {game_object_ref(rtw), game_object_ref(rtw), std::int64_t{0}};
        REQUIRE(host->call_method(*sid, "TestUnload", "PushActions", args));
    }
    sim.tick();
    CHECK(sim.world().mover(rtw)->passengers.empty());
    CHECK(distance_xy(pos(sim, medic), door) < 100);
    CHECK(distance_xy(pos(sim, doctor), door) < 100);
    CHECK(distance_xy(pos(sim, medic), pos(sim, doctor)) > 40);

    // MoveTo-style walking into a house and out of it, by CheckMoveConditions.
    auto walk_to = [&](Vec3 at, ObjectId target) {
        set_command_position(at);
        const Value args[] = {game_object_ref(medic), game_object_ref(target), std::int64_t{0}};
        auto ok = host->call_method(*sid, "TestWalk", "CheckTarget", args);
        REQUIRE(ok);
        REQUIRE(std::get<bool>(*ok));
        REQUIRE(host->call_method(*sid, "TestWalk", "PushActions", args));
    };
    auto accepts = [&](int child) {
        const Value args[] = {game_object_ref(medic), game_object_ref(house), std::int64_t{child}};
        auto ok = host->call_method(*sid, "TestWalk", "CheckTarget", args);
        REQUIRE(ok);
        return std::get<bool>(*ok);
    };
    // An unlocked OpenHouse can be entered even while its roof is still closed (kRoofOff unset),
    // unless its entrance door is locked or a door child itself is targeted.
    CHECK((sim.world().flags(sim.world().slot(house)) & sim::kRoofOff) == 0);
    CHECK(accepts(0));
    CHECK_FALSE(accepts(7700));
    sim.execute(cmd::SetHouseState{house, 7700, false, true});
    CHECK_FALSE(accepts(0));
    sim.execute(cmd::SetHouseState{house, 7700, false, false});
    CHECK(accepts(0));
    walk_to({-3000, 50, 0}, house);
    CHECK(sim.world().mover(medic)->actions.size() == 3);
    REQUIRE(run_until_idle(sim, medic, 60));
    CHECK(sim.world().mover(medic)->house == house);
    CHECK(distance_xy(pos(sim, medic), {-3000, 50, 0}) < 1);
    // No footprint. Picking the house keeps us inside, picking open ground leaves it.
    walk_to({-3000, 75, 0}, house);
    REQUIRE(run_until_idle(sim, medic, 60));
    CHECK(sim.world().mover(medic)->house == house);
    walk_to({-2000, -1000, 0}, kNoObject);
    REQUIRE(sim.world().mover(medic)->actions.size() == 3);
    CHECK(sim.world().mover(medic)->actions[1].type == Action::Type::LeaveHouse);
    REQUIRE(run_until_idle(sim, medic, 60));
    CHECK_FALSE(sim.world().mover(medic)->house);
    CHECK(distance_xy(pos(sim, medic), {-2000, -1000, 0}) < 1);

    // The dispatcher's click and priority key reach the scripts.
    set_command_position({123, 0, 0});
    set_priority_key(true);
    CHECK(std::get<double>(*host->call_function(*sid, "CommandPosX")) == doctest::Approx(123));
    CHECK(call_int(*host, *sid, "Priority") == 1);
    set_priority_key(false);

    // A helicopter flies off and lands; a vehicle goes back to base; a person removes itself.
    CHECK(call_int(*host, *sid, "TakeOff") == 1);
    REQUIRE_FALSE(sim.world().mover(heli)->actions.empty());
    CHECK(sim.world().mover(heli)->actions.front().value == doctest::Approx(kPi / 2));
    REQUIRE(run_until_idle(sim, heli, 60));
    CHECK(pos(sim, heli).x == doctest::Approx(2000));
    CHECK_FALSE(sim.world().mover(heli)->airborne);
    CHECK(std::abs(wrap_angle(sim.world().mover(heli)->heading - std::atan2(-3000.f, 2000.f))) < 0.05f);
    CHECK(call_int(*host, *sid, "Away") == 1);
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    CHECK_FALSE(sim.world().exists(rtw));
    CHECK_FALSE(sim.world().exists(doctor));
    CHECK(sim.world().exists(medic));

    host->set_simulation(nullptr);
}

TEST_CASE("script: PlaceObjectInRightHand and LShiftPressed") {
    Simulation sim(SimSetup{});
    const ObjectId p = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "ff.e4p", "ff", {0, 0, 0}, 0, PlayerId{1}});
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/hand_test.script", R"(
void Place(GameObject *Obj, const char *model) { Person p(Obj); p.PlaceObjectInRightHand(model); }
void Clear(GameObject *Obj) { Person p(Obj); p.RemoveObjectInRightHand(); }
bool Shift() { return Input::LShiftPressed(); }
)");
    REQUIRE(sid);
    const std::vector<Value> place{game_object_ref(p), std::string("Equipment/Besen.v3o")};
    REQUIRE(host.call_function(*sid, "Place", place));
    const Mover* m = sim.world().mover(p);
    REQUIRE(m);
    CHECK(sim.animation_name(m->hand_model) == "Equipment/Besen.v3o");
    const std::vector<Value> clear{game_object_ref(p)};
    REQUIRE(host.call_function(*sid, "Clear", clear));
    CHECK(sim.world().mover(p)->hand_model == 0);

    auto shift = host.call_function(*sid, "Shift");
    REQUIRE(shift);
    CHECK(std::get<bool>(*shift) == false);
    set_left_shift(true);
    shift = host.call_function(*sid, "Shift");
    CHECK(std::get<bool>(*shift) == true);
    set_left_shift(false);
    host.set_simulation(nullptr);
}

TEST_CASE("script: PushActionMove targets virtual object and spawn point actors") {
    model::Map map;
    model::MapEntity area;
    area.kind = model::MapEntityKind::VirtualObject;
    area.name = "staging";
    area.area.emplace();
    area.area->points = {{400, 100, 0}, {600, 100, 0}, {600, 300, 0}, {400, 300, 0}};
    map.entities.push_back(area);

    model::MapEntity sp;
    sp.kind = model::MapEntityKind::SpawnPoint;
    sp.name = "entry";
    sp.points = {{900, 200, 0}};
    map.entities.push_back(sp);

    Simulation sim(map, unit_setup());
    const ObjectId medic = spawn(sim, ObjectKind::Person, "ff.e4p", "medic", {0, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/move_actor_test.script", R"(
int MoveToActors()
{
    GameObjectList objs = Game::GetGameObjects("medic");
    GameObject *medic = objs.GetObject(0);
    ActorList areas = Game::GetActors("staging");
    ActorList spawns = Game::GetActors("entry");
    if (!medic || areas.GetNumActors() != 1 || spawns.GetNumActors() != 1) return -1;
    medic->PushActionMove(ACTION_NEWLIST, areas.GetActor(0), TARGET_ANY);
    if (medic->GetNumActions() != 1) return -2;
    medic->PushActionMove(ACTION_APPEND, spawns.GetActor(0), TARGET_ANY);
    if (medic->GetNumActions() != 2) return -3;
    return 1;
}
)");
    REQUIRE(sid);
    CHECK(call_int(host, *sid, "MoveToActors") == 1);
    REQUIRE(run_until_idle(sim, medic, 60));
    CHECK(distance_xy(pos(sim, medic), {900, 200, 0}) < 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: moving to or interacting with a unit inside an OpenHouse routes through the entrance") {
    Simulation sim(unit_setup());
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house", {0, 0, 0});
    const auto patient = spawn(sim, ObjectKind::Person, "ff.e4p", "patient", {0, -350, 0});
    const auto medic = spawn(sim, ObjectKind::Person, "ff.e4p", "medic", {0, -450, 0});
    sim.execute(cmd::EnterHouse{patient, house});
    REQUIRE(run_until_idle(sim, patient, 30));
    REQUIRE(sim.world().mover(patient)->house == house);

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/move_into_house_test.script", R"(
int CheckPatientMove()
{
    GameObject *medic = Game::GetGameObjects("medic").GetObject(0);
    GameObject *patient = Game::GetGameObjects("patient").GetObject(0);
    if (!medic || !patient) return -1;
    MoveResult mr = Commands::CheckMoveConditions(medic, patient, 0);
    if (mr.Mode != MOVE_INTO_HOUSE) return -2;
    if (!mr.EnterHouse.IsValid()) return -3;
    return 1;
}
int MoveToPatient()
{
    GameObject *medic = Game::GetGameObjects("medic").GetObject(0);
    GameObject *patient = Game::GetGameObjects("patient").GetObject(0);
    medic->PushActionMove(ACTION_NEWLIST, patient, TARGET_TREATMENT);
    if (medic->GetNumActions() != 3) return -1;
    return 1;
}
)");
    REQUIRE(sid);
    CHECK(call_int(host, *sid, "CheckPatientMove") == 1);
    CHECK(call_int(host, *sid, "MoveToPatient") == 1);
    REQUIRE(run_until_idle(sim, medic, 30));
    CHECK(sim.world().mover(medic)->house == house);
    CHECK(distance_xy(pos(sim, medic), pos(sim, patient)) < 80);
    host.set_simulation(nullptr);
}

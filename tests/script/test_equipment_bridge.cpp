// Equipment and hoses through the legacy script API against a bound oe::sim::Simulation:
// small command scripts (written for this test, in the style of the base game's
// GetFirehose, AttachFireHose, Extinguish, Cool and RemoveFirehose) take a hose from a
// vehicle, connect it to a hydrant, put a fire out and take the hose off again.
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output, float res = 0) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ignition;
    m.heat_output = output;
    m.burn_time = 120;
    m.growth_time = 20;
    m.cooling = 100;
    m.heat_resistance = res;
    return m;
}

const model::FireMaterials& materials() {
    static const model::FireMaterials m{{
        material("Wood", 2000, 1500),
        material("Car", 50000, 2000, 150),
        material("Person", 1, 1, 50),
    }};
    return m;
}

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype gtf;
    gtf.type = 200; // VT_FIREFIGHTERS_GTF
    gtf.passengers = 2;
    gtf.carries = model::kEquipFireHose | model::kEquipFireExtinguisher;
    gtf.object_flags = (1u << 19) | (1u << 16); // OF_HAS_HOSE, OF_HAS_FIRE_EXTINGUISHER
    gtf.connectors = {{-140, 45, 30}, {-140, -45, 30}};
    gtf.doors = {{{-60, -60, 60}, model::DoorUse::Equipment, false}};
    s.units["gtf.e4p"] = gtf;
    s.vehicle_sizes["gtf.e4p"] = {600, 120};
    model::UnitPrototype hydrant;
    hydrant.hydrant = true;
    s.units["hydrant.e4p"] = hydrant;
    s.fire.materials = &materials();
    s.fire.prototypes["gtf.e4p"].material = "Car";
    s.fire.prototypes["crate.e4p"].material = "Wood";
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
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

const char* kScript = R"(
object TGetHose : CommandScript
{
    TGetHose() {}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID)
    {
        if (Caller->GetType() != ACTOR_PERSON || Caller->GetEquipment() == EQUIP_FIREHOSE)
            return false;
        GameObject t(Target);
        return t.IsFlagSet(OF_HAS_HOSE) && Caller->GetFirehoseID() == 0;
    }
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionMove(ACTION_NEWLIST, Target, TARGET_EQUIPMENTDOOR);
        Caller->PushActionTurnTo(ACTION_APPEND, Target);
        Caller->PushActionGetEquipment(ACTION_APPEND, Target, EQUIP_FIREHOSE);
    }
};

object TConnect : CommandScript
{
    TConnect() {}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID)
    {
        if (Caller->GetFirehoseID() || Caller->GetEquipment() != EQUIP_FIREHOSE)
            return false;
        if (Target->GetType() == ACTOR_OBJECT)
        {
            GameObject o(Target);
            return o.IsHydrant() && !o.IsHydrantInUse();
        }
        if (Target->GetType() == ACTOR_VEHICLE)
        {
            Vehicle v(Target);
            return v.GetVehicleType() == VT_FIREFIGHTERS_GTF && v.GetEnergy() > 0.1f * v.GetMaxEnergy() &&
                   v.IsConnectorFree();
        }
        return false;
    }
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionMove(ACTION_NEWLIST, Target, TARGET_FREE_CONNECTOR);
        if (Target->GetType() == ACTOR_VEHICLE)
            Caller->PushActionCheckFreeConnector(ACTION_APPEND, Target);
        Caller->PushActionUseEquipment(ACTION_APPEND, Target, childID, 1.0f);
    }
};

object TExtinguish : CommandScript
{
    TExtinguish() {}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID)
    {
        GameObject o(Target);
        if (!o.IsBurning())
            return false;
        if (Caller->GetEquipment() == EQUIP_FIREHOSE)
            return Caller->GetFirehoseID() != 0;
        return Caller->GetEquipment() == EQUIP_FIRE_EXTINGUISHER;
    }
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionMove(ACTION_NEWLIST, Target, TARGET_EXTINGUISH_PERSON);
        Caller->PushActionTurnTo(ACTION_APPEND, Target);
        Caller->PushActionExtinguish(ACTION_APPEND, Target, 20.f);
    }
};

object TRemove : CommandScript
{
    TRemove() {}
    bool CheckTarget(GameObject *Caller, Actor *Target, int childID)
    {
        if (Caller->GetEquipment() != EQUIP_FIREHOSE || Caller->GetFirehoseID() == 0)
            return false;
        if (Caller->GetID() == Target->GetID())
            return true;
        GameObject o(Target);
        if (o.IsHydrant() && o.IsHydrantInUse() && o.GetFirehoseID() == Caller->GetFirehoseID())
            return true;
        Vehicle v(Target);
        return v.IsUsingConnector(Caller);
    }
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        GameObject hydrant = Caller->GetHydrant();
        if (!hydrant.IsValid())
            return;
        Vector pos;
        if (hydrant.GetType() == ACTOR_OBJECT)
            pos = hydrant.GetTargetPoint(Caller, TARGET_FIREHOSE_HOOKUP);
        else
        {
            Vehicle v(&hydrant);
            if (!v.GetUsedConnectorPosition(Caller, pos))
                return;
        }
        Caller->PushActionMoveWithHose(ACTION_NEWLIST, pos);
        Caller->PushActionUseEquipment(ACTION_APPEND, &hydrant, childID, 2.0f);
    }
};

object TPutDown : CommandScript
{
    TPutDown() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionRemoveEquipment(ACTION_NEWLIST);
    }
};

object TCool : CommandScript
{
    TCool() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionMove(ACTION_NEWLIST, Target, TARGET_EXTINGUISH);
        Caller->PushActionTurnTo(ACTION_APPEND, Target);
        Caller->PushActionCool(ACTION_APPEND, Target);
    }
};

// A wait permits replacement, even within the same PushActions callback.
object TTwoLists : CommandScript
{
    TTwoLists() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->PushActionWait(ACTION_NEWLIST, 1.0f);
        Caller->PushActionWait(ACTION_APPEND, 2.0f);
        Caller->PushActionWait(ACTION_NEWLIST, 3.0f);
    }
};

object TEmptyHands : CommandScript
{
    TEmptyHands() {}
    void PushActions(GameObject *Caller, Actor *Target, int childID)
    {
        Caller->RemoveEquipment();
    }
};

GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int HoseMoves()
{
    GameObject *ff = Find("ff");
    GameObject *crate = Find("crate");
    ff->PushActionMove(ACTION_NEWLIST, Vector(100.f, 200.f, 0.f), true);
    if (!ff->IsCurrentAction("EActionMoveWithHose")) return -1;
    ff->PushActionMove(ACTION_APPEND, crate, TARGET_EXTINGUISH_PERSON);
    ff->PushActionMove(ACTION_INSERT, crate->GetID(), TARGET_EXTINGUISH_PERSON, true);
    return ff->GetNumActions();
}

int EngineInstalled()
{
    Vehicle gtf(Find("gtf"));
    return gtf.IsInstalled() ? 1 : 0;
}

int Queries()
{
    GameObject *ff = Find("ff");
    GameObject *hydrant = Find("hydrant");
    Vehicle gtf(Find("gtf"));
    if (!ff->IsEquipped() || ff->GetEquipment() != EQUIP_FIREHOSE) return -1;
    if (ff->GetFirehoseID() == 0 || hydrant->GetFirehoseID() != ff->GetFirehoseID()) return -2;
    GameObject h = ff->GetHydrant();
    if (!h.IsValid() || h.GetID() != hydrant->GetID()) return -3;
    if (!hydrant->IsHydrant() || !hydrant->IsHydrantInUse() || gtf.IsHydrant()) return -4;
    if (gtf.GetNumUsedConnectors() != 0 || !gtf.IsConnectorFree() || gtf.IsUsingConnector(ff)) return -5;
    if (!gtf.IsFlagSet(OF_HAS_HOSE) || gtf.IsFlagSet(OF_HAS_FIREAXE) || hydrant->IsFlagSet(OF_HAS_HOSE)) return -6;
    if (!Game::ExistsFreeHoseConnection()) return -7;
    if (!ff->IsCurrentAction("EActionExtinguish") && ff->HasAnyAction()) return -8;
    Person p(ff);
    if (p.CanUseDLKCannon()) return -9;
    return 1;
}

int Flags()
{
    GameObject *crate = Find("crate");
    if (crate->IsFlagSet(OF_COOLABLE)) return -1;
    crate->SetFlag(OF_COOLABLE);
    crate->SetFlag(OF_USABLE);
    if (!crate->IsFlagSet(OF_COOLABLE) || !crate->IsFlagSet(OF_USABLE)) return -2;
    crate->ClearFlag(OF_USABLE);
    if (crate->IsFlagSet(OF_USABLE) || !crate->IsFlagSet(OF_COOLABLE)) return -3;
    crate->ToggleFlag(OF_USABLE | OF_COOLABLE);
    if ((crate->GetFlags() & (OF_USABLE | OF_COOLABLE)) != OF_USABLE) return -5;
    crate->ToggleFlag(OF_HIDDEN);
    if (!crate->IsFlagSet(OF_HIDDEN)) return -6;
    crate->ToggleFlag(OF_HIDDEN);
    if (crate->IsFlagSet(OF_HIDDEN)) return -7;
    crate->ClearFlags();
    if (crate->IsFlagSet(OF_COOLABLE)) return -4;
    return 1;
}

int ExtinguishDistance()
{
    Vehicle gtf(Find("gtf"));
    GameObject *crate = Find("crate");
    GameObject *hydrant = Find("hydrant");
    return (gtf.CheckExtinguishDistance(*crate) ? 2 : 0) + (gtf.CheckExtinguishDistance(*hydrant) ? 1 : 0);
}
)";

bool check(LegacyScriptHost& host, ScriptId sid, const char* command, ObjectId caller, ObjectId target) {
    const std::vector<Value> a{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    auto ok = host.call_method(sid, command, "CheckTarget", a);
    REQUIRE_MESSAGE(ok, command);
    return std::get<bool>(*ok);
}

void order(LegacyScriptHost& host, ScriptId sid, const char* command, ObjectId caller, ObjectId target) {
    const std::vector<Value> a{game_object_ref(caller), game_object_ref(target), std::int64_t{0}};
    REQUIRE_MESSAGE(host.call_method(sid, command, "PushActions", a), command);
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: a hose from a vehicle to a hydrant puts a fire out") {
    Simulation sim(setup());
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", "gtf", {0, 0, 0});
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", "hydrant", {900, 600, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", "crate", {2200, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", "ff", {300, -400, 0});
    const ObjectId ff2 = spawn(sim, ObjectKind::Person, "", "ff2", {300, -500, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/equipment_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    // Take a hose from the tender's lockers: walk to its equipment door, take it.
    CHECK_FALSE(check(host, sid, "TGetHose", ff, hydrant)); // a hydrant carries no hose
    REQUIRE(check(host, sid, "TGetHose", ff, gtf));
    order(host, sid, "TGetHose", ff, gtf);
    REQUIRE(run_until_idle(sim, ff, 30));
    CHECK(sim.equipment(ff) == model::kEquipFireHose);
    CHECK_FALSE(check(host, sid, "TGetHose", ff, gtf)); // already holds one

    // No water yet: the hose is not connected.
    sim.execute(cmd::Ignite{crate, {}, 0});
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    REQUIRE(sim.fire().is_burning(crate));
    CHECK_FALSE(check(host, sid, "TExtinguish", ff, crate));

    // Connect it to the hydrant.
    REQUIRE(check(host, sid, "TConnect", ff, hydrant));
    order(host, sid, "TConnect", ff, hydrant);
    REQUIRE_FALSE(sim.world().mover(ff)->actions.empty());
    CHECK(sim.world().mover(ff)->actions.front().type == Action::Type::Move);
    REQUIRE(run_until_idle(sim, ff, 30));
    REQUIRE(sim.hose_of(ff));
    CHECK(sim.hydrant_in_use(hydrant));
    CHECK(call_int(host, sid, "Queries") == 1);
    CHECK(call_int(host, sid, "EngineInstalled") == 0);
    REQUIRE(call_int(host, sid, "HoseMoves") == 3);
    {
        const auto& moves = sim.world().mover(ff)->actions;
        REQUIRE(moves.size() == 3);
        for (const auto& action : moves) CHECK(action.type == Action::Type::MoveWithHose);
        CHECK(moves[1].target.x == 100);
        CHECK(moves[1].target.y == 200);
        CHECK(distance_xy(moves[0].target, moves[2].target) < 1);
    }
    sim.execute(cmd::ClearActions{ff});

    // A second firefighter cannot use the same hydrant, but a connector of the tender.
    sim.execute(cmd::SetEquipment{ff2, model::kEquipFireHose});
    CHECK_FALSE(check(host, sid, "TConnect", ff2, hydrant));
    REQUIRE(check(host, sid, "TConnect", ff2, gtf));
    order(host, sid, "TConnect", ff2, gtf);
    REQUIRE(run_until_idle(sim, ff2, 30));
    REQUIRE(sim.hose_of(ff2));
    CHECK(sim.hose_of(ff2)->source == gtf);
    CHECK(sim.used_connectors(gtf) == 1);
    CHECK(call_int(host, sid, "EngineInstalled") == 1);

    // Extinguish: walk into reach dragging the hose, spray until the fire is out.
    REQUIRE(check(host, sid, "TExtinguish", ff, crate));
    order(host, sid, "TExtinguish", ff, crate);
    const auto& approach = sim.world().mover(ff)->actions;
    REQUIRE_FALSE(approach.empty());
    REQUIRE(approach.front().type == Action::Type::MoveWithHose);
    // 70% of hose throw plus the object radius.
    CHECK(distance_xy(approach.front().target, {2200, 0, 0}) == doctest::Approx(890));
    REQUIRE(run_until_idle(sim, ff, 300));
    CHECK_FALSE(sim.fire().is_burning(crate));
    CHECK(sim.hose_of(ff)); // still connected

    // Cool the crate afterwards; it goes on until another order.
    order(host, sid, "TCool", ff2, crate);
    for (int i = 0; i < 800; ++i) { // the walk there takes about 20 s
        sim.tick();
    }
    REQUIRE_FALSE(sim.world().mover(ff2)->actions.empty());
    CHECK(sim.world().mover(ff2)->actions.front().type == Action::Type::Cool);

    // Take the hose off: walk back to the hydrant (on self, and on the hydrant).
    CHECK(check(host, sid, "TRemove", ff, ff));
    CHECK(check(host, sid, "TRemove", ff, hydrant));
    CHECK_FALSE(check(host, sid, "TRemove", ff, gtf));
    CHECK(check(host, sid, "TRemove", ff2, gtf));
    order(host, sid, "TRemove", ff, ff);
    REQUIRE(run_until_idle(sim, ff, 60));
    CHECK_FALSE(sim.hose_of(ff));
    CHECK_FALSE(sim.hydrant_in_use(hydrant));
    CHECK(distance_xy(sim.world().position(sim.world().slot(ff)), {900, 600, 0}) < 200);
    CHECK(sim.equipment(ff) == model::kEquipFireHose);
    // And off the tender's connector.
    order(host, sid, "TRemove", ff2, ff2);
    REQUIRE(run_until_idle(sim, ff2, 60));
    CHECK(sim.used_connectors(gtf) == 0);
    CHECK(call_int(host, sid, "EngineInstalled") == 0);

    // Put the hose away.
    order(host, sid, "TPutDown", ff, ff);
    sim.tick();
    CHECK(sim.equipment(ff) == 0);

    CHECK(call_int(host, sid, "Flags") == 1);
    CHECK(call_int(host, sid, "ExtinguishDistance") == 3); // both within monitor range
    sim.execute(cmd::SetFireParam{"cannon_range", 1500.0f});
    CHECK(call_int(host, sid, "ExtinguishDistance") == 1); // only the hydrant
    order(host, sid, "TCool", gtf, crate);
    const auto& actions = sim.world().mover(gtf)->actions;
    REQUIRE_FALSE(actions.empty());
    REQUIRE(actions.front().type == Action::Type::Move);
    const float gap = distance_xy(actions.front().target, {2200, 0, 0});
    CHECK(gap > sim.fire().params().hand_range);
    CHECK(gap <= sim.fire().params().cannon_range);
    host.set_simulation(nullptr);
}

TEST_CASE("script: a second new action list in one PushActions replaces the first wait") {
    Simulation sim(setup());
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", "ff", {0, 0, 0});
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/equipment_test.script", kScript);
    REQUIRE(sid);

    for (int i = 0; i < 2; ++i) {
        order(host, *sid, "TTwoLists", ff, ff);
        REQUIRE(sim.world().mover(ff));
        REQUIRE(sim.world().mover(ff)->actions.size() == 1);
        CHECK(sim.world().mover(ff)->actions.front().value == 3.0f);
    }

    sim.execute(cmd::SetEquipment{ff, model::kEquipFireHose});
    order(host, *sid, "TEmptyHands", ff, ff);
    CHECK(sim.equipment(ff) == 0);
}

TEST_CASE("script: SetFlags and ClearFlags sync kFlagHidden") {
    Simulation sim(setup());
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", "crate", {0, 0, 0});
    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/flags_sync.script", R"(
int Check()
{
    GameObject *c = Game::GetGameObjects("crate").GetObject(0);
    c->SetFlags(8192 | 1);
    if (!c->IsFlagSet(8192)) return -1;
    return 1;
}
int UnsetHidden()
{
    GameObject *c = Game::GetGameObjects("crate").GetObject(0);
    c->SetFlags(1);
    if (c->IsFlagSet(8192)) return -1;
    return 1;
}
int ClearAll()
{
    GameObject *c = Game::GetGameObjects("crate").GetObject(0);
    c->SetFlags(8192);
    c->ClearFlags();
    if (c->GetFlags() != 0) return -1;
    return 1;
}
)");
    REQUIRE(sid);
    CHECK(call_int(host, *sid, "Check") == 1);
    CHECK((sim.world().flags(sim.world().slot(crate)) & kHidden) != 0);
    CHECK(call_int(host, *sid, "UnsetHidden") == 1);
    CHECK((sim.world().flags(sim.world().slot(crate)) & kHidden) == 0);
    CHECK(call_int(host, *sid, "ClearAll") == 1);
    CHECK((sim.world().flags(sim.world().slot(crate)) & kHidden) == 0);
    host.set_simulation(nullptr);
}

TEST_CASE("script: clearing a wreck occupant's hidden flag preserves a delayed reveal") {
    Simulation sim(setup());
    const auto person = spawn(sim, ObjectKind::Person, "patient", "swimmer", {});
    vfs::Vfs empty;
    auto host = LegacyScriptHost::create(empty);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto script = (*host)->load_source("Scripts/Game/Command/delayed_reveal.script", R"(
int Prepare()
{
    Person p(Game::GetGameObjects("swimmer").GetObject(0));
    if (p.CanDive()) return -1;
    p.AssignCommand("Dive");
    if (!p.CanDive()) return -2;
    p.SetFlag(OF_HIDDEN);
    if (!p.IsHidden()) return -3;
    p.Hide();
    p.ClearFlag(OF_HIDDEN);
    if (p.IsFlagSet(OF_HIDDEN) || !p.IsHidden()) return -4;
    p.PushActionWait(ACTION_NEWLIST, 1.0f);
    p.PushActionShowHide(ACTION_APPEND, false);
    return 1;
}
)");
    REQUIRE(script);
    REQUIRE(call_int(**host, *script, "Prepare") == 1);
    const auto hidden = [&] { return (sim.world().flags(sim.world().slot(person)) & kHidden) != 0; };
    REQUIRE(hidden());
    for (int tick = 0; tick < static_cast<int>(0.5f / sim.dt()); ++tick) sim.tick();
    CHECK(hidden());
    REQUIRE(run_until_idle(sim, person, 2));
    CHECK_FALSE(hidden());
    (*host)->set_simulation(nullptr);
}

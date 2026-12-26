// Selection, visibility, commandability, SetPosition and GameObjectList squad checks
// through the legacy script API against a bound oe::sim::Simulation.
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>
#include <vector>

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

const char* kScript = R"(
int WalkList(GameObject *Caller, GameObject *Target)
{
    int a = Caller->GetID();
    int b = Target->GetID();
    GameObjectList all = Game::GetGameObjects();
    for (int i = 0; i < 2048; ++i) all.GetObject(1);
    return Caller->GetID() == a && Target->GetID() == b;
}

int TestSelection(GameObject *A, GameObject *B)
{
    int mask = 0;
    B->Select();
    A->Select();
    if (A->IsSelected()) mask |= 1;
    if (B->IsSelected()) mask |= 2;
    if (Game::GetNumSelectedGameObjects() == 2) mask |= 4;
    GameObjectList sel = Game::GetSelectedGameObjects();
    if (sel.GetNumObjects() == 2 && sel.GetObject(0)->GetID() == A->GetID()) mask |= 8;

    B->Deselect();
    if (!B->IsSelected() && Game::GetNumSelectedGameObjects() == 1) mask |= 16;

    // SetSelectable(false) deselects and blocks Select().
    A->SetSelectable(false);
    if (!A->IsSelected() && Game::GetNumSelectedGameObjects() == 0) mask |= 32;
    A->Select();
    if (!A->IsSelected()) mask |= 64;
    A->SetSelectable(true);
    A->Select();
    if (A->IsSelected()) mask |= 128;

    Game::SetObjectsSelectable(false);
    Game::SetObjectsSelectable(true);
    return mask;
}

int CheckCommandable(GameObject *Obj)
{
    return Obj->IsCommandable() ? 1 : 0;
}

int TestVisibilityAndCommandable(GameObject *Obj)
{
    int mask = 0;
    if (!Obj->IsCommandable()) mask |= 1;
    Obj->SetCommandable(true);
    if (Obj->IsCommandable()) mask |= 2;
    Obj->SetCommandable(false);
    if (!Obj->IsCommandable()) mask |= 4;

    Obj->Select();
    if (!Obj->IsHidden()) mask |= 8;
    Obj->Hide();
    if (Obj->IsHidden() && !Obj->IsSelected()) mask |= 16;
    Obj->Select();
    if (!Obj->IsSelected()) mask |= 32;
    Obj->Show();
    if (!Obj->IsHidden()) mask |= 64;
    return mask;
}

void MoveObjects(GameObject *A, GameObject *B, const char *fireName)
{
    Vector p1(120.0f, 240.0f, 5.0f);
    A->SetPosition(p1);
    B->SetPosition(A);

    ActorList al(A->GetName());
    if (al.GetNumActors() > 0) {
        Actor *act = al.GetActor(0);
        Vector p2(300.0f, 400.0f, 10.0f);
        act->SetPosition(p2);
    }

    FireObjectList fl(fireName);
    if (fl.GetNumFireObjects() > 0) {
        FireObject *fo = fl.GetFireObject(0);
        Vector fp(50.0f, 60.0f, 2.0f);
        fo->SetPosition(fp);
    }
}

int CheckSquadLists()
{
    int mask = 0;
    GameObjectList all = Game::GetGameObjects();
    if (all.ContainsSquad()) mask |= 1;
    if (all.ContainsPoliceSquad()) mask |= 2;
    if (all.ContainsNonSquad()) mask |= 4;

    GameObjectList civ("civ");
    if (!civ.ContainsSquad() && !civ.ContainsPoliceSquad() && civ.ContainsNonSquad()) mask |= 8;

    GameObjectList pol("pol_car");
    if (pol.ContainsSquad() && pol.ContainsPoliceSquad() && !pol.ContainsNonSquad()) mask |= 16;

    GameObjectList ff("ff");
    if (ff.ContainsSquad() && !ff.ContainsPoliceSquad() && !ff.ContainsNonSquad()) mask |= 32;

    GameObjectList pol_person("pol_person");
    if (pol_person.ContainsSquad() && pol_person.ContainsPoliceSquad() && !pol_person.ContainsNonSquad()) mask |= 64;

    pol_person.GetObject(0)->RemoveCommand("Aim");
    if (pol_person.ContainsPoliceSquad() || !pol_person.ContainsSquad()) return -1;
    ff.GetObject(0)->AssignCommand("Negotiate");
    if (!ff.ContainsPoliceSquad()) return -2;

    GameObjectList empty("does_not_exist");
    if (!empty.ContainsSquad() && !empty.ContainsPoliceSquad() && !empty.ContainsNonSquad()) mask |= 128;
    return mask;
}
)";

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn, const std::vector<Value>& args) {
    auto r = host.call_function(sid, fn, args);
    REQUIRE(r);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return static_cast<int>(std::get<std::int64_t>(*r));
}

} // namespace

TEST_CASE("script: selection, visibility, commandable, SetPosition and squad lists") {
    SimSetup setup;
    {
        model::UnitPrototype ff;
        ff.person = model::PersonPrototype{.role = 2, .squad_type = 1};
        setup.units.emplace("ff.e4p", ff);

        model::UnitPrototype pol_p;
        pol_p.commands = {"AiM"};
        pol_p.person = model::PersonPrototype{.role = 2, .squad_type = 2};
        setup.units.emplace("pol_p.e4p", pol_p);

        model::UnitPrototype civ;
        civ.person = model::PersonPrototype{.role = 1, .squad_type = 0};
        setup.units.emplace("civ.e4p", civ);

        model::UnitPrototype pol_v;
        pol_v.type = 17; // VT_POLICE_STW
        setup.units.emplace("pol_v.e4p", pol_v);
    }
    model::MapFireObject fire;
    fire.name = "map_fire";
    fire.position = {1, 2, 3};
    setup.fire.map_fires.push_back(fire);

    Simulation sim(setup);
    const ObjectId ff = spawn(sim, ObjectKind::Person, "ff.e4p", "ff", {0, 0, 0});
    const ObjectId pol_p = spawn(sim, ObjectKind::Person, "pol_p.e4p", "pol_person", {10, 0, 0});
    const ObjectId civ = spawn(sim, ObjectKind::Person, "civ.e4p", "civ", {20, 0, 0}, kNoPlayer);
    const ObjectId pol_v = spawn(sim, ObjectKind::Vehicle, "pol_v.e4p", "pol_car", {30, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/selection_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "WalkList", {game_object_ref(ff), game_object_ref(pol_v)}) == 1);
    CHECK(call_int(host, sid, "TestSelection", {game_object_ref(ff), game_object_ref(pol_v)}) == 255);
    // Squad defaults are for the mission's selection callback. Raw player commands
    // still require an explicit grant and scripts can disable a squad unit.
    for (const auto id : {ff, pol_v}) {
        CHECK(call_int(host, sid, "CheckCommandable", {game_object_ref(id)}) == 1);
        CHECK((sim.world().flags(sim.world().slot(id)) & kCommandable) == 0);
        sim.execute(cmd::SetCommandable{id, false});
        CHECK(call_int(host, sid, "CheckCommandable", {game_object_ref(id)}) == 0);
        sim.execute(cmd::SetCommandable{id, true});
        CHECK(call_int(host, sid, "CheckCommandable", {game_object_ref(id)}) == 1);
    }
    CHECK(call_int(host, sid, "TestVisibilityAndCommandable", {game_object_ref(civ)}) == 127);

    const std::vector<Value> move_args{game_object_ref(ff), game_object_ref(pol_p), std::string("map_fire")};
    auto r = host.call_function(sid, "MoveObjects", move_args);
    REQUIRE(r);
    const Vec3 ff_pos = sim.world().position(sim.world().slot(ff));
    const Vec3 pol_pos = sim.world().position(sim.world().slot(pol_p));
    CHECK(ff_pos.x == doctest::Approx(300.0f));
    CHECK(ff_pos.y == doctest::Approx(400.0f));
    CHECK(ff_pos.z == doctest::Approx(10.0f));
    CHECK(pol_pos.x == doctest::Approx(120.0f));
    CHECK(pol_pos.y == doctest::Approx(240.0f));
    CHECK(pol_pos.z == doctest::Approx(5.0f));

    const FireId fid = sim.fire().map_fire("map_fire");
    REQUIRE(fid);
    const auto finfo = sim.fire().fire(fid);
    REQUIRE(finfo);
    CHECK(finfo->position.x == doctest::Approx(50.0f));
    CHECK(finfo->position.y == doctest::Approx(60.0f));
    CHECK(finfo->position.z == doctest::Approx(2.0f));

    CHECK(call_int(host, sid, "CheckSquadLists", {}) == 255);
}

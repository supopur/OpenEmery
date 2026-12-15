// Legacy behaviour functions against a bound oe::sim::Simulation: behaviours, fleeing,
// escape and standard paths, stopping, squads in range.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"
#include "../sim/sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup behaviour_script_setup() {
    SimSetup s;
    s.start_placed_paths = false;
    model::UnitPrototype cop;
    cop.person = model::PersonPrototype{};
    cop.person->role = 2;
    cop.person->squad_type = 2;
    s.units["cop.e4p"] = cop;
    model::UnitPrototype medic;
    medic.person = model::PersonPrototype{};
    medic.person->role = 2;
    medic.person->squad_type = 3;
    s.units["medic.e4p"] = medic;
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               PlayerId owner = kNoPlayer) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, owner});
    return id;
}

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Basics()
{
    Person c(Find("civ"));
    Person cop(Find("cop"));
    if (c.GetBehaviour() != BEHAVIOUR_CIVILIAN_NORMAL) return -1;
    if (cop.GetBehaviour() != BEHAVIOUR_SQUAD_POLICE) return -2;
    if (!c.SetBehaviour(BEHAVIOUR_CIVILIAN_PANIC)) return -3;
    if (c.GetBehaviour() != BEHAVIOUR_CIVILIAN_PANIC) return -4;
    if (c.SetBehaviour(BEHAVIOUR_GANGSTER_THROWMOLOTOV)) return -5;
    if (c.GetBehaviour() != BEHAVIOUR_CIVILIAN_PANIC) return -6;
    if (c.GetNeverResort()) return -7;
    c.SetNeverResort(true);
    if (!c.GetNeverResort()) return -8;
    c.SetNeverResort(false);
    if (c.IsFleeing() || c.IsResorting()) return -9;
    if (c.SetEnteredHouseID(99999)) return -10;
    return 1;
}

int Range()
{
    Person c(Find("civ"));
    if (!c.IsSquadInRange(600.0f) || c.IsSquadInRange(300.0f)) return -1;
    if (!c.IsPoliceSquadInRange(600.0f) || c.IsPoliceSquadInRange(300.0f)) return -2;
    if (!c.IsSquadCarInRange(1100.0f) || c.IsSquadCarInRange(800.0f)) return -3;
    Person far(Find("far"));
    if (far.IsSquadInRange(100.0f) || far.IsSquadCarInRange(100.0f)) return -4;
    return 1;
}

int Flee()
{
    Person c(Find("civ"));
    c.SetFleeing(true, false);
    if (!c.IsFleeing()) return -1;
    return 1;
}

int Fleeing()
{
    Person c(Find("civ"));
    return c.IsFleeing() ? 1 : 0;
}

int Resorting()
{
    Person c(Find("civ"));
    return c.IsResorting() ? 1 : 0;
}

int Stop()
{
    Person c(Find("civ"));
    c.SetFleeing(true, true);
    c.StopMovement();
    if (c.IsFleeing()) return -1;
    GameObject *o = Find("civ");
    if (o->GetNumActions() != 0) return -2;
    c.SetIdleAnimation();
    c.SetInjuredAnimation();
    return 1;
}
)";

} // namespace

TEST_CASE("script: behaviour, fleeing and squads in range") {
    model::Map map = test::flat_map();
    model::MapEntity home;
    home.kind = model::MapEntityKind::Path;
    home.name = "Home";
    home.points = {{300, 0, 0}, {600, 0, 0}};
    map.entities.push_back(home);
    Simulation sim(map, behaviour_script_setup());
    const ObjectId civ = spawn(sim, ObjectKind::Person, "civil.e4p", "civ", {0, 0, 0});
    spawn(sim, ObjectKind::Person, "cop.e4p", "cop", {-500, 0, 0}, PlayerId{1});
    const ObjectId truck = spawn(sim, ObjectKind::Vehicle, "truck.e4p", "truck", {0, 1000, 0}, PlayerId{1});
    sim.execute(cmd::SetCommandable{truck, true});
    spawn(sim, ObjectKind::Person, "civil.e4p", "far", {1800, -1800, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/behaviour_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Basics") == 1);
    CHECK(call_int(*host, *sid, "Range") == 1);
    CHECK(call_int(*host, *sid, "Flee") == 1);
    for (int i = 0; i < 20 * 40; ++i) {
        sim.tick();
    }
    CHECK(call_int(*host, *sid, "Fleeing") == 0);
    CHECK(distance_xy(sim.world().position(sim.world().slot(civ)), {-500, 0, 0}) >= 1500);
    CHECK(call_int(*host, *sid, "Stop") == 1);
}

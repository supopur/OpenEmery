// OpenEmery's OEQuery (spatial and route queries) from a script against a bound
// oe::sim::Simulation. Calls every function of api/openemery/query.json.
#include "../sim/sim_test_maps.hpp"

#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               PlayerId owner) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, owner});
    return id;
}

const char* kScript = R"(
int TestQueries()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList lm("man"); GameObject *Man = lm.GetObject(0);
    Vector O(0.0, 0.0, 0.0);
    int mask = 0;

    GameObjectList all = OEQuery::InRadius(O, 500.0);
    if (all.GetNumObjects() == 2 && all.GetObject(0)->GetID() == Car->GetID()) mask |= 1;
    GameObjectList persons = OEQuery::InRadius(O, 500.0, OEQuery::PERSONS);
    if (persons.GetNumObjects() == 1 && persons.GetObject(0)->GetID() == Man->GetID()) mask |= 2;
    if (OEQuery::Count(O, 500.0) == 2 && OEQuery::Count(O, 500.0, OEQuery::PERSONS | OEQuery::VEHICLES, NULL, 1) == 1) mask |= 4;

    GameObject *Near = OEQuery::Nearest(O, 1000.0);
    GameObject *Other = OEQuery::Nearest(O, 1000.0, OEQuery::ALL, NULL, Car);
    if (Near->GetID() == Car->GetID() && Other->GetID() == Man->GetID()) mask |= 8;
    GameObject *Nothing = OEQuery::Nearest(O, 1000.0, OEQuery::HOUSES);
    if (!Nothing->IsValid()) mask |= 16;

    Vector Lo(-500.0, -500.0, 0.0);
    Vector Hi(500.0, 500.0, 0.0);
    GameObjectList box = OEQuery::InBox(Hi, Lo);
    if (box.GetNumObjects() == 2) mask |= 32;

    GameObjectList named = OEQuery::InVirtualObject("zone");
    ActorList areas("zone");
    GameObjectList there = OEQuery::InVirtualObject(areas.GetActor(0), OEQuery::VEHICLES);
    GameObjectList none = OEQuery::InVirtualObject("nowhere");
    if (named.GetNumObjects() == 2 && there.GetNumObjects() == 1 && none.GetNumObjects() == 0) mask |= 64;
    GameObjectList notArea = OEQuery::InVirtualObject(Car);
    if (notArea.GetNumObjects() == 0) mask |= 128;

    if (OEQuery::LineOfSight(O, Hi)) mask |= 256;

    Vector To(0.0, 1200.0, 0.0);
    float d = OEQuery::DrivingDistance(Car, To);
    float t = OEQuery::DrivingTime(Car, To);
    if (d > 1000.0 && t > 0.0 && t < d) mask |= 512;
    GameObject *None = NULL;
    if (OEQuery::DrivingDistance(None, To) < 0.0 && OEQuery::DrivingTime(None, To) < 0.0) mask |= 1024;

    GameObject *Road = OEQuery::NearestByRoad(To, OEQuery::VEHICLES);
    GameObject *NoRoad = OEQuery::NearestByRoad(To, OEQuery::VEHICLES, NULL, 8, 2);
    if (Road->GetID() == Car->GetID() && !NoRoad->IsValid()) mask |= 2048;
    return mask;
}

int TestTag()
{
    Vector O(0.0, 0.0, 0.0);
    int mask = 0;
    if (OEQuery::Count(O, 500.0, OEQuery::ALL, "medic") == 0) mask |= 1;
    GameObjectList lm("man"); GameObject *Man = lm.GetObject(0);
    OETags::Add(Man, "medic");
    GameObject *Near = OEQuery::Nearest(O, 1000.0, OEQuery::ALL, "medic");
    if (OEQuery::Count(O, 500.0, OEQuery::ALL, "medic") == 1 && Near->GetID() == Man->GetID()) mask |= 2;
    if (OEQuery::Count(O, 500.0, OEQuery::ALL, "") == 2) mask |= 4;
    return mask;
}

int TestHidden()
{
    Vector O(0.0, 0.0, 0.0);
    return 10 * OEQuery::Count(O, 500.0) + OEQuery::Count(O, 500.0, OEQuery::ALL | OEQuery::HIDDEN);
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OEQuery finds objects by place and by road") {
    auto map = test::cross_map();
    model::MapEntity zone;
    zone.kind = model::MapEntityKind::VirtualObject;
    zone.name = "zone";
    zone.area = model::MapPolygon{{{-400, -400, 0}, {400, -400, 0}, {400, 400, 0}, {-400, 400, 0}}, {}, {}};
    map.entities.push_back(zone);
    Simulation sim(map, SimSetup{});
    spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0}, PlayerId{1});
    const ObjectId man = spawn(sim, ObjectKind::Person, "p.e4p", "man", {200, 0, 0}, PlayerId{2});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("query_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestQueries") == 4095);

    CHECK(call_int(host, *sid, "TestTag") == 7);

    sim.execute(cmd::SetHidden{man, true});
    CHECK(call_int(host, *sid, "TestHidden") == 12);
    host.set_simulation(nullptr);
}

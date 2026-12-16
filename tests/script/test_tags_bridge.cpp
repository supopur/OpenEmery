// OpenEmery's OETags (tags on objects) from a script against a bound oe::sim::Simulation.
// Calls every function of api/openemery/tags.json.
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

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "x.e4p", name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
int TestTags()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList lv("van"); GameObject *Van = lv.GetObject(0);
    int mask = 0;
    if (!OETags::Has(Car, "medic") && OETags::Count("medic") == 0) mask |= 1;
    GameObject *Nothing = OETags::FindFirst("medic");
    GameObjectList empty = OETags::Find("medic");
    if (!Nothing->IsValid() && empty.GetNumObjects() == 0) mask |= 2;

    OETags::Add(Van, "medic");
    OETags::Add(Car, "medic");
    OETags::Add(Car, "medic");
    OETags::Add(Car, "station 3");
    if (OETags::Has(Car, "medic") && OETags::Count("medic") == 2) mask |= 4;
    GameObjectList medics = OETags::Find("medic");
    if (medics.GetNumObjects() == 2 && medics.GetObject(0)->GetID() == Car->GetID()) mask |= 8;
    GameObject *First = OETags::FindFirst("medic");
    if (First->GetID() == Car->GetID()) mask |= 16;

    GameObjectList both = OETags::FindAll(" medic , station 3,");
    GameObjectList one = OETags::FindAll("medic");
    if (both.GetNumObjects() == 1 && both.GetObject(0)->GetID() == Car->GetID() && one.GetNumObjects() == 2) mask |= 32;
    GameObjectList none = OETags::FindAll("medic,nobody");
    GameObjectList blank = OETags::FindAll(" , ");
    if (none.GetNumObjects() == 0 && blank.GetNumObjects() == 0) mask |= 64;

    OETags::Remove(Car, "medic");
    OETags::Remove(Car, "never");
    if (!OETags::Has(Car, "medic") && OETags::Has(Car, "station 3") && OETags::Count("medic") == 1) mask |= 128;

    GameObject *None = NULL;
    OETags::Add(None, "medic");
    OETags::Remove(None, "medic");
    OETags::Add(Car, NULL);
    GameObjectList nulls = OETags::Find(NULL);
    GameObjectList nullsCsv = OETags::FindAll(NULL);
    if (!OETags::Has(None, "medic") && !OETags::Has(Car, NULL) && OETags::Count(NULL) == 0 && nulls.GetNumObjects() == 0
        && nullsCsv.GetNumObjects() == 0) mask |= 256;
    return mask;
}

int TestBad()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    for (int i = 0; i < 5; i++) {
        OETags::Add(Car, "bad,tag");
    }
    return OETags::Has(Car, "bad,tag") ? 0 : 1;
}

int TestGone()
{
    return OETags::Count("medic");
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OETags tags objects and finds them again") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car", {0, 0, 0});
    const ObjectId van = spawn(sim, ObjectKind::Vehicle, "van", {500, 0, 0});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("tags_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestTags") == 511);
    CHECK(sim.world().has_tag(car, "station 3"));
    CHECK(sim.world().has_tag(van, "medic"));

    // A tag that cannot be is reported once.
    CHECK(call_int(host, *sid, "TestBad") == 1);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("bad,tag") != std::string::npos;
          }) == 1);

    sim.execute(cmd::Remove{van});
    CHECK(call_int(host, *sid, "TestGone") == 0);
    host.set_simulation(nullptr);
}

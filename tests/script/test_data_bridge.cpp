// OpenEmery's OEData (values on objects) from a script against a bound oe::sim::Simulation.
// Calls every function of api/openemery/data.json.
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

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
int TestValues()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObjectList lm("man"); GameObject *Man = lm.GetObject(0);
    int mask = 0;
    if (!OEData::Has(Car, "t.int") && OEData::GetInt(Car, "t.int", 7) == 7 && OEData::GetInt(Car, "t.int") == 0) mask |= 1;
    OEData::SetInt(Car, "t.int", 5);
    if (OEData::Has(Car, "t.int") && OEData::GetInt(Car, "t.int") == 5) mask |= 2;
    if (OEData::AddInt(Car, "t.int", 3) == 8 && OEData::AddInt(Car, "t.new", -2) == -2) mask |= 4;
    OEData::SetFloat(Car, "t.float", 1.5);
    if (OEData::GetFloat(Car, "t.float") == 1.5 && OEData::GetFloat(Car, "t.int", 2.5) == 2.5) mask |= 8;
    OEData::SetBool(Car, "t.bool", true);
    if (OEData::GetBool(Car, "t.bool") && OEData::GetBool(Car, "t.none", true)) mask |= 16;
    OEData::SetString(Car, "t.string", "one");
    const char* first = OEData::GetString(Car, "t.string");
    OEData::SetString(Car, "t.string", "two");
    if (StrCompare(first, "one") == 0 && StrCompare(OEData::GetString(Car, "t.string"), "two") == 0) mask |= 32;
    if (StrCompare(OEData::GetString(Car, "t.none"), "") == 0) mask |= 64;
    if (StrCompare(OEData::GetString(Car, "t.none", "def"), "def") == 0) mask |= 128;
    Vector V(1.0, 2.0, 3.0);
    OEData::SetVector(Car, "t.vector", V);
    Vector W = OEData::GetVector(Car, "t.vector");
    if (W.x == 1.0 && W.y == 2.0 && W.z == 3.0) mask |= 256;
    OEData::SetObject(Car, "t.object", Man);
    GameObject *Ref = OEData::GetObject(Car, "t.object");
    if (Ref != NULL && Ref->GetID() == Man->GetID()) mask |= 512;
    if (OEData::GetInt(Car, "t.string", 4) == 4 && OEData::AddInt(Car, "t.string", 1) == 0) mask |= 1024;
    return mask;
}

int TestKeys()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    int mask = 0;
    OEData::SetInt(Car, "u.other", 1);
    if (OEData::GetKeys(Car, "t.") == 7 && OEData::GetKeys(Car) == 8) mask |= 1;
    if (StrCompare(OEData::GetKey(Car, "t.", 0), "t.bool") == 0) mask |= 2;
    if (StrCompare(OEData::GetKey(Car, "t.", 7), "") == 0 && StrCompare(OEData::GetKey(Car, "t.", -1), "") == 0) mask |= 4;
    OEData::Remove(Car, "t.new");
    OEData::Remove(Car, "t.never");
    if (!OEData::Has(Car, "t.new") && OEData::GetKeys(Car, "t.") == 6) mask |= 8;
    OEData::SetPrivate("t.secret");
    OEData::SetString(Car, "t.secret", "arson");
    if (StrCompare(OEData::GetString(Car, "t.secret"), "arson") == 0) mask |= 16;
    return mask;
}

int TestNull()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    GameObject *None = NULL;
    int mask = 0;
    OEData::SetInt(None, "t.int", 1);
    OEData::Remove(None, "t.int");
    OEData::SetObject(None, "t.object", Car);
    if (!OEData::Has(None, "t.int") && OEData::GetInt(None, "t.int", 9) == 9) mask |= 1;
    if (OEData::AddInt(None, "t.int", 1) == 0 && OEData::GetKeys(None) == 0) mask |= 2;
    if (OEData::GetObject(None, "t.object") == NULL) mask |= 4;
    OEData::SetObject(Car, "t.nothing", None);
    if (OEData::Has(Car, "t.nothing") && OEData::GetObject(Car, "t.nothing") == NULL) mask |= 8;
    OEData::SetInt(Car, NULL, 1);
    if (!OEData::Has(Car, NULL)) mask |= 16;
    return mask;
}

int TestGone()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    int mask = 0;
    if (OEData::Has(Car, "t.object") && OEData::GetObject(Car, "t.object") == NULL) mask |= 1;
    return mask;
}

int TestLog()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    for (int i = 0; i < 5; i++) {
        OEData::GetInt(Car, "t.logged");
    }
    return 1;
}

int TestLogVerbose()
{
    GameObjectList lc("car"); GameObject *Car = lc.GetObject(0);
    for (int i = 0; i < 5; i++) {
        OEData::GetInt(Car, "t.verbose_missing");
    }
    return 1;
}
)";

const char* kScopesScript = R"(
int TestGlobal()
{
    GameObjectList lm("man"); GameObject *Man = lm.GetObject(0);
    int mask = 0;
    if (!OEData::HasGlobalKey("g.int") && OEData::GetGlobalInt("g.int", 7) == 7 && OEData::GetGlobalInt("g.int") == 0) mask |= 1;
    OEData::SetGlobalInt("g.int", 5);
    if (OEData::HasGlobalKey("g.int") && OEData::AddGlobalInt("g.int", 3) == 8) mask |= 2;
    OEData::SetGlobalFloat("g.float", 1.5);
    if (OEData::GetGlobalFloat("g.float") == 1.5) mask |= 4;
    OEData::SetGlobalBool("g.bool", true);
    if (OEData::GetGlobalBool("g.bool")) mask |= 8;
    OEData::SetGlobalString("g.string", "one");
    if (StrCompare(OEData::GetGlobalString("g.string"), "one") == 0 && StrCompare(OEData::GetGlobalString("g.none", "def"), "def") == 0) mask |= 16;
    Vector V(1.0, 2.0, 3.0);
    OEData::SetGlobalVector("g.vector", V);
    Vector W = OEData::GetGlobalVector("g.vector");
    if (W.x == 1.0 && W.y == 2.0 && W.z == 3.0) mask |= 32;
    OEData::SetGlobalObject("g.object", Man);
    GameObject *Ref = OEData::GetGlobalObject("g.object");
    if (Ref != NULL && Ref->GetID() == Man->GetID()) mask |= 64;
    if (OEData::GetGlobalKeys("g.") == 6 && StrCompare(OEData::GetGlobalKey("g.", 0), "g.bool") == 0) mask |= 128;
    OEData::RemoveGlobalKey("g.float");
    if (!OEData::HasGlobalKey("g.float") && OEData::GetGlobalKeys() == 5) mask |= 256;
    return mask;
}

int TestPlayer()
{
    GameObjectList lm("man"); GameObject *Man = lm.GetObject(0);
    int p = OEData::GetLocalPlayer();
    int mask = 0;
    if (p == 1 && !OEData::HasPlayerKey(p, "p.int") && OEData::GetPlayerInt(p, "p.int", 7) == 7) mask |= 1;
    OEData::SetPlayerInt(p, "p.int", 5);
    if (OEData::HasPlayerKey(p, "p.int") && OEData::AddPlayerInt(p, "p.int", 3) == 8) mask |= 2;
    OEData::SetPlayerFloat(p, "p.float", 1.5);
    if (OEData::GetPlayerFloat(p, "p.float") == 1.5) mask |= 4;
    OEData::SetPlayerBool(p, "p.bool", true);
    if (OEData::GetPlayerBool(p, "p.bool")) mask |= 8;
    OEData::SetPlayerString(p, "p.string", "one");
    if (StrCompare(OEData::GetPlayerString(p, "p.string"), "one") == 0 && StrCompare(OEData::GetPlayerString(p, "p.none", "def"), "def") == 0) mask |= 16;
    Vector V(1.0, 2.0, 3.0);
    OEData::SetPlayerVector(p, "p.vector", V);
    Vector W = OEData::GetPlayerVector(p, "p.vector");
    if (W.x == 1.0 && W.y == 2.0 && W.z == 3.0) mask |= 32;
    OEData::SetPlayerObject(p, "p.object", Man);
    GameObject *Ref = OEData::GetPlayerObject(p, "p.object");
    if (Ref != NULL && Ref->GetID() == Man->GetID()) mask |= 64;
    if (OEData::GetPlayerKeys(p, "p.") == 6 && StrCompare(OEData::GetPlayerKey(p, "p.", 0), "p.bool") == 0) mask |= 128;
    OEData::RemovePlayerKey(p, "p.float");
    if (!OEData::HasPlayerKey(p, "p.float") && OEData::GetPlayerKeys(p) == 5) mask |= 256;
    OEData::SetPlayerInt(2, "p.int", 100);
    if (OEData::GetPlayerInt(2, "p.int") == 100 && OEData::GetPlayerInt(p, "p.int") == 8) mask |= 512;
    OEData::SetPlayerInt(0, "p.bad", 1);
    OEData::SetPlayerInt(64, "p.bad", 1);
    if (!OEData::HasPlayerKey(0, "p.bad") && OEData::GetPlayerInt(64, "p.bad", 9) == 9 && OEData::AddPlayerInt(-1, "p.bad", 1) == 0 && OEData::GetPlayerKeys(99) == 0) mask |= 1024;
    return mask;
}

int TestLocal()
{
    return OEData::GetLocalPlayer();
}

int TestGone()
{
    int mask = 0;
    if (OEData::HasGlobalKey("g.object") && OEData::GetGlobalObject("g.object") == NULL && OEData::GetPlayerObject(1, "p.object") == NULL) mask |= 1;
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

TEST_CASE("script: OEData keeps values on objects") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    const ObjectId man = spawn(sim, ObjectKind::Person, "p.e4p", "man", {100, 0, 0});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("data_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestValues") == 2047);
    CHECK(call_int(host, *sid, "TestKeys") == 31);
    CHECK(call_int(host, *sid, "TestNull") == 31);

    const DataStore& data = sim.world().data();
    const DataOwner owner = DataOwner::of(car);
    std::int32_t n = 0;
    CHECK(data.get_int(owner, "t.int", n));
    CHECK(n == 8);
    REQUIRE(data.get_string(owner, "t.secret"));
    CHECK(data.is_private("t.secret"));
    // The private key is not replicated; the others are.
    const auto view = data.view();
    const auto [first, last] = view->of(owner);
    CHECK(std::none_of(first, last, [&](const DataEntry& e) { return view->key_name(e.key) == "t.secret"; }));
    CHECK(std::any_of(first, last, [&](const DataEntry& e) { return view->key_name(e.key) == "t.int"; }));

    sim.execute(cmd::Remove{man});
    CHECK(call_int(host, *sid, "TestGone") == 1);

    // A key that was never set is a normal first read (a timer's handle, a flag): it is not
    // reported unless the host was asked to.
    CHECK(call_int(host, *sid, "TestLog") == 1);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("t.logged") != std::string::npos;
          }) == 0);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEData notes a missing key once when the host is asked to") {
    Simulation sim(SimSetup{});
    spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    vfs::Vfs vfs;
    LegacyScriptHost::Options options;
    options.log_missing_data_keys = true;
    auto host_res = LegacyScriptHost::create(vfs, options);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("data_verbose_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestLogVerbose") == 1);
    const auto messages = host.messages(*sid);
    CHECK(std::count_if(messages.begin(), messages.end(), [](const ScriptMessage& m) {
              return m.text.find("t.verbose_missing") != std::string::npos;
          }) == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: OEData keeps values for the game and for each player") {
    Simulation sim(SimSetup{});
    const ObjectId man = spawn(sim, ObjectKind::Person, "p.e4p", "man", {100, 0, 0});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("data_scopes_test.script", kScopesScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    CHECK(call_int(host, *sid, "TestGlobal") == 511);
    CHECK(call_int(host, *sid, "TestPlayer") == 2047);

    const DataStore& data = sim.world().data();
    std::int32_t n = 0;
    CHECK(data.get_int(DataOwner::global(), "g.int", n));
    CHECK(n == 8);
    CHECK(data.get_int(DataOwner::player(PlayerId{2}), "p.int", n));
    CHECK(n == 100);
    CHECK(data.size(DataOwner::player(PlayerId{1})) == 5);

    // The player whose order or question the script answers.
    sim.set_script_player(PlayerId{3});
    CHECK(call_int(host, *sid, "TestLocal") == 3);
    sim.set_script_player(kNoPlayer);
    CHECK(call_int(host, *sid, "TestLocal") == 1);

    sim.execute(cmd::Remove{man});
    CHECK(call_int(host, *sid, "TestGone") == 1);
    host.set_simulation(nullptr);
}

// Scripted animation, children and door animations of the legacy API against a bound
// oe::sim::Simulation (Stage S5).
#include "oe/model/map.hpp"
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

SimSetup anim_setup() {
    SimSetup s;
    model::UnitPrototype plane;
    plane.animations = {"open", "rotation"};
    plane.children.push_back({"Smoke", 0, {100, 0, 20}, false});
    plane.children.push_back({"Light", 1, {0, 50, 0}, true});
    plane.doors.push_back({{0, -40, 0}, model::DoorUse::Person, false});
    plane.children.push_back({"DoorRight", 2, {0, -40, 0}, true});
    s.units["plane.e4p"] = plane;
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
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

int Anim()
{
    GameObject *o = Find("plane");
    if (!o->HasAnimation("OPEN")) return -1;
    if (o->HasAnimation("walk")) return -2;
    if (o->IsCurrentAnimation("open")) return -3;
    o->SetAnimation("Open");
    if (!o->IsCurrentAnimation("open")) return -4;
    o->SetAnimationTime(1.5f, false);
    o->StopAnimation();
    if (o->IsCurrentAnimation("open")) return -5;
    return 1;
}

int Children()
{
    GameObject *o = Find("plane");
    if (!o->HasChild("smoke") || o->HasChild("nothing")) return -1;
    // A script-created vehicle starts with every child, including non-instantiated ones.
    if (!o->IsChildEnabled("Smoke") || !o->IsChildEnabled("Light")) return -2;
    o->SetChildEnabled("Smoke", false);
    if (o->IsChildEnabled(0)) return -7;
    o->SetChildEnabled("SMOKE", true);
    if (!o->IsChildEnabled("Smoke") || !o->IsChildEnabled(0)) return -3;
    o->SetChildEnabled("Light", false);
    if (o->IsChildEnabled(1)) return -4;
    Vector p = o->GetChildPosition("Smoke");
    Vector q = o->GetChildPosition(0);
    if (p.x != 1100.0f || p.z != 20.0f || q.x != p.x) return -5;
    Vector none = o->GetChildPosition("nothing");
    if (none.x != 0.0f || o->IsChildEnabled("nothing")) return -6;
    return 1;
}

int Doors()
{
    Vehicle v(Find("plane"));
    v.PlayAnimOpenDoor(DAT_PERSON, 0.5f);
    v.PlayAnimCloseDoor("DoorRight", 0.25f);
    v.PlayAnimOpenDoor(DAT_SPECIAL, 0.5f);
    return 1;
}
)";

} // namespace

TEST_CASE("script: optional child placements distinguish scenery with the same prototype") {
    model::Map map;
    model::MapObject prop;
    prop.prototype = "plane.e4p";
    prop.name = "plain";
    prop.id = 1;
    map.objects.push_back(prop);
    prop.name = "marked";
    prop.id = 2;
    prop.children.push_back(0);
    map.objects.push_back(prop);
    Simulation sim(map, anim_setup());
    vfs::Vfs fs;
    auto host = LegacyScriptHost::create(fs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("placements.script", R"(
int Check() {
    GameObjectList plain = Game::GetGameObjects("plain");
    GameObjectList marked = Game::GetGameObjects("marked");
    if (plain.GetObject(0)->HasChild("Smoke")) return -1;
    if (!plain.GetObject(0)->HasChild("Light")) return -2;
    if (!marked.GetObject(0)->HasChild("smoke")) return -3;
    if (!marked.GetObject(0)->IsChildEnabled("Smoke")) return -4;
    return 1;
}
)");
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "Check") == 1);
}

TEST_CASE("script: object animation, children and door animations") {
    Simulation sim(anim_setup());
    const ObjectId plane = spawn(sim, ObjectKind::Vehicle, "plane.e4p", "plane", {1000, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);
    auto sid = host->load_source("Scripts/Game/Command/object_animation_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(*host, *sid, "Anim") == 1);
    CHECK(sim.world().anim_state(plane).animation.empty());
    CHECK(call_int(*host, *sid, "Children") == 1);
    CHECK(sim.world().anim_state(plane).children.at("smoke"));
    CHECK_FALSE(sim.world().anim_state(plane).children.at("light"));
    CHECK(call_int(*host, *sid, "Doors") == 1);
    const AnimState& st = sim.world().anim_state(plane);
    REQUIRE(st.doors.contains("type:2"));
    CHECK(st.doors.at("type:2").open);
    CHECK(st.doors.at("type:2").duration == 0.5f);
    REQUIRE(st.doors.contains("doorright"));
    CHECK_FALSE(st.doors.at("doorright").open);
    CHECK_FALSE(st.doors.contains("type:3")); // no special door
}

TEST_CASE("script: an animation on a moving object shows as its current animation") {
    Simulation sim(anim_setup());
    const ObjectId plane = spawn(sim, ObjectKind::Vehicle, "plane.e4p", "plane", {0, 0, 0});
    sim.execute(cmd::SwitchAnim{plane, "wave", ActionInsert::Append});
    sim.tick();
    sim.execute(cmd::SetObjectAnimation{plane, cmd::AnimOp::Play, "rotation", 0, true});
    const Mover* m = sim.world().mover(plane);
    REQUIRE(m);
    CHECK(sim.animation_name(m->animation) == "rotation");
    sim.execute(cmd::SetObjectAnimation{plane, cmd::AnimOp::SetTime, "", 2.0f, false});
    CHECK(sim.world().anim_state(plane).time == 2.0f);
    CHECK_FALSE(sim.world().anim_state(plane).playing);
    Snapshot frozen;
    sim.write_snapshot(frozen);
    REQUIRE(frozen.child_states.size() == 1);
    CHECK(frozen.child_states[0].animation == "rotation");
    CHECK(frozen.child_states[0].offset == 2);
    CHECK_FALSE(frozen.child_states[0].playing);
    sim.execute(cmd::SetObjectAnimation{plane, cmd::AnimOp::Stop, "", 0, false});
    CHECK(m->animation == 0);
    // Unknown objects change nothing.
    sim.execute(cmd::SetChildEnabled{ObjectId{999}, "smoke", true});
    sim.execute(cmd::SetChildEnabled{plane, "nothing", true});
    CHECK(sim.world().anim_state(plane).children.empty());

    // Switched children reach the snapshot by their ID (BFERF's signs on an ambulance).
    sim.execute(cmd::SetChildEnabled{plane, "SMOKE", true});
    sim.execute(cmd::SetChildEnabled{plane, "light", false});
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.child_states.size() == 1);
    CHECK(snap.child_states[0].id == plane);
    CHECK(snap.child_states[0].on == std::vector<std::int32_t>{0});
    CHECK(snap.child_states[0].off == std::vector<std::int32_t>{1});
}

TEST_CASE("script: IsAnimationFinished, UnitsToMeters, ExistsAccessibleHouse and ExistsCutableObject") {
    SimSetup setup = anim_setup();
    model::UnitPrototype house;
    house.object_flags = 64; // accessible
    house.doors.push_back({{0, -40, 0}, model::DoorUse::Person, false});
    setup.units["house.e4p"] = house;
    Simulation sim(setup);
    spawn(sim, ObjectKind::Vehicle, "plane.e4p", "plane", {0, 0, 0});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    auto host = std::move(*host_res);
    host->set_simulation(&sim);

    const char* script = R"(
int CheckAnimFinished()
{
    GameObject invalid;
    if (!invalid.IsAnimationFinished()) return -1;
    GameObjectList l = Game::GetGameObjects("plane");
    GameObject *o = l.GetObject(0);
    if (!o || !o->IsAnimationFinished()) return -2;
    o->SetAnimation("open");
    if (o->IsAnimationFinished()) return -3;
    o->StopAnimation();
    if (!o->IsAnimationFinished()) return -4;
    o->PushActionSwitchAnim(ACTION_NEWLIST, "open");
    if (o->IsAnimationFinished()) return -5;
    return 1;
}

int CheckUnitsAndQueries()
{
    float m = Game::UnitsToMeters(50.0f);
    float u = Game::MetersToUnits(2.0f);
    if (m < 0.999f || m > 1.001f) return -1;
    if (u < 99.9f || u > 100.1f) return -2;
    if (Game::ExistsCutableObject()) return -3;
    if (Game::ExistsAccessibleHouse()) return -4;
    return 1;
}

int CheckCutableAndHide()
{
    GameObjectList l = Game::GetGameObjects("plane");
    GameObject *o = l.GetObject(0);
    o->SetFlags(OF_CUTABLE);
    if (!Game::ExistsCutableObject()) return -1;
    o->Hide();
    if (Game::ExistsCutableObject()) return -2;
    return 1;
}

int CheckHouseAndHide()
{
    if (!Game::ExistsAccessibleHouse()) return -1;
    GameObjectList l = Game::GetGameObjects("house1");
    GameObject *h = l.GetObject(0);
    h->Hide();
    if (Game::ExistsAccessibleHouse()) return -2;
    return 1;
}
)";

    auto sid = host->load_source("anim_queries.script", script);
    REQUIRE(sid);
    CHECK(call_int(*host, *sid, "CheckAnimFinished") == 1);
    sim.tick(); // completes instant SwitchAnim
    CHECK(call_int(*host, *sid, "CheckUnitsAndQueries") == 1);
    CHECK(call_int(*host, *sid, "CheckCutableAndHide") == 1);

    spawn(sim, ObjectKind::OpenHouse, "house.e4p", "house1", {200, 0, 0});
    CHECK(call_int(*host, *sid, "CheckHouseAndHide") == 1);
}

TEST_CASE("script: a person has the clips of the shared person animation set") {
    SimSetup setup = anim_setup();
    setup.person_actions.clip_seconds["slide"] = 1.0f;
    Simulation sim(setup);
    spawn(sim, ObjectKind::Person, "", "ff", {});
    spawn(sim, ObjectKind::Vehicle, "plane.e4p", "plane", {1000, 0, 0});
    vfs::Vfs fs;
    auto host = LegacyScriptHost::create(fs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    const auto sid = (*host)->load_source("shared_clips.script", R"(
int Check() {
    GameObjectList ff = Game::GetGameObjects("ff");
    GameObjectList plane = Game::GetGameObjects("plane");
    if (!ff.GetObject(0)->HasAnimation("Slide")) return -1;
    if (ff.GetObject(0)->HasAnimation("bark")) return -2;
    if (plane.GetObject(0)->HasAnimation("slide")) return -3;
    return 1;
}
)");
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "Check") == 1);
}

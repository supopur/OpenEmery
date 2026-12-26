// OpenHouse, OpenHouseList and Person house queries/actions through the legacy script API
// against a bound oe::sim::Simulation.
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup house_setup() {
    SimSetup s;
    model::UnitPrototype house;
    house.doors = {{{0, -300, 0}, model::DoorUse::None, true, {}, {}, 7700, 0, {0, -1, 0}},
                   {{200, 0, 0}, model::DoorUse::None, false, {}, {}, 91, 4}};
    house.jumppad_target = Vec3{100, -500, 35};
    s.units["house_ground.e4p"] = house;

    model::UnitPrototype roof_only;
    roof_only.doors = {{{0, -200, 300}, model::DoorUse::None, true, {}, {}, 42}};
    s.units["house_noground.e4p"] = roof_only;

    s.units["house_bare.e4p"] = model::UnitPrototype{};

    model::UnitPrototype ff;
    model::PersonPrototype ffp;
    ffp.role = static_cast<std::int32_t>(PersonRole::Squad);
    ffp.squad_type = 1;
    ff.person = ffp;
    s.units["firefighter.e4p"] = ff;

    model::UnitPrototype civ;
    model::PersonPrototype civp;
    civp.role = static_cast<std::int32_t>(PersonRole::Civilian);
    civ.person = civp;
    s.units["civilian.e4p"] = civ;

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
int TestHouseListAndDoors()
{
    int mask = 0;
    OpenHouseList list("TestHouse");
    if (list.GetNumOpenHouses() == 1) mask |= 1;
    OpenHouse *h = list.GetOpenHouse(0);
    if (h->IsValid()) mask |= 2;
    OpenHouse *bad = list.GetOpenHouse(5);
    if (!bad->IsValid()) mask |= 4;

    if (h->HasGroundEntrance()) mask |= 8;
    int eid = h->GetEntranceDoorID();
    if (eid == 7700 && h->IsDoor(eid) && h->IsDoor(91) && !h->IsDoor(1)
        && h->IsEntranceDoor(eid) && !h->IsEntranceDoor(91) && h->GetChildID(4) == 91) mask |= 16;

    Vector front = h->GetEntrancePosition(true);
    Vector back = h->GetEntrancePosition(false);
    Vector backFar = h->GetEntrancePosition(false, 200.f);
    Vector frontFar = h->GetEntrancePosition(true, 200.f);
    // Door is at (0, -300, 0) on house at (1000, 1000, 0), so front is < 700 and back is > 700.
    if (front.y < 650.f && back.y > 750.f && backFar.y > back.y && frontFar.y < front.y) mask |= 32;

    OpenHouseList bareList("BareHouse");
    OpenHouse *bare = bareList.GetOpenHouse(0);
    Vector barePos = bare->GetEntrancePosition(true, 200.f);
    if (barePos.x > 2999.f && barePos.x < 3001.f) mask |= 8192;

    Vector jump = h->GetJumppadTarget();
    float jx = 0, jy = 0, jz = 0;
    h->GetJumppadTarget(jx, jy, jz);
    if (Game::ExistsHouseForJumpad() && h->HasJumppadTarget() && !bare->HasJumppadTarget()
        && jump.x == 1100.f && jump.y == 500.f && jump.z == 35.f
        && jx == jump.x && jy == jump.y && jz == jump.z) mask |= 16384;

    float fx = 0, fy = 0, fz = 0;
    h->GetDoorPosition(eid, true, fx, fy, fz);
    if (fx == front.x && fy == front.y && fz == front.z) mask |= 64;

    if (!h->IsOpen() && !h->IsLocked() && !h->IsDoorLocked(eid)) mask |= 128;
    h->OpenDoor(eid);
    if (!h->IsOpen()) mask |= 256;
    h->CloseDoor(eid);

    if (!h->IsCeilingOpen()) mask |= 512;
    h->ShowCeiling(false, false, false);
    h->Close();
    h->ShowCeiling(true, false, false);
    if (h->IsCeilingOpen() && h->IsOpen()) mask |= 1024;
    h->UpdateOpenCloseState();
    if (!h->IsCeilingOpen()) mask |= 2048;

    OpenHouseList noGroundList("RoofHouse");
    if (noGroundList.GetNumOpenHouses() == 1) {
        OpenHouse *rh = noGroundList.GetOpenHouse(0);
        if (rh->IsValid() && !rh->HasGroundEntrance() && rh->GetEntranceDoorID() == 42) mask |= 4096;
    }
    return mask;
}

int TestOpenLockedDoor()
{
    OpenHouseList list("TestHouse");
    OpenHouse *h = list.GetOpenHouse(0);
    int mask = 0;
    if (h->IsDoorLocked(91)) mask |= 1;
    h->OpenDoor(91);
    if (!h->IsDoorLocked(91)) mask |= 2;
    return mask;
}

int LeaveWithInvalidHouse()
{
    OpenHouseList list("TestHouse");
    OpenHouse *bad = list.GetOpenHouse(5);
    if (bad->IsValid()) return 0;
    PersonList squad = list.GetOpenHouse(0)->GetSquadPersonsInside();
    Person *p = squad.GetPerson(0);
    p->PushActionLeaveHouse(ACTION_NEWLIST, bad);
    return 1;
}

int TestPersonsInside()
{
    int mask = 0;
    OpenHouseList list("TestHouse");
    OpenHouse *h = list.GetOpenHouse(0);

    if (h->NumSquadPersonsInside() == 1 && h->NumNonSquadPersonsInside() == 1) mask |= 1;
    PersonList sq = h->GetSquadPersonsInside();
    PersonList nsq = h->GetNonSquadPersonsInside();
    if (sq.GetNumPersons() == 1 && nsq.GetNumPersons() == 1) mask |= 2;

    Person *p = sq.GetPerson(0);
    if (p->IsInHouseWithGroundEntrance()) mask |= 4;
    Vector pFront = p->GetEnteredHouseEntrancePosition(true);
    Vector hFront = h->GetEntrancePosition(true);
    if (pFront.x == hFront.x && pFront.y == hFront.y) mask |= 8;

    float bx = 0, by = 0, bz = 0;
    p->GetEnteredHouseEntrancePosition(false, bx, by, bz);
    Vector hBack = h->GetEntrancePosition(false);
    if (bx == hBack.x && by == hBack.y && bz == hBack.z) mask |= 16;

    Person *civ = nsq.GetPerson(0);
    if (civ->IsInHouseWithGroundEntrance()) mask |= 32;

    GameObjectList roofCivs = Game::GetGameObjects("RoofCiv");
    if (roofCivs.GetNumObjects() == 1) {
        Person rc(roofCivs.GetObject(0));
        if (!rc.IsInHouseWithGroundEntrance()) mask |= 64;
    }
    return mask;
}
)";

} // namespace

TEST_CASE("OpenHouse list, doors, ceiling and persons inside bridge") {
    Simulation sim(house_setup());
    const ObjectId house = spawn(sim, ObjectKind::OpenHouse, "house_ground.e4p", "TestHouse", {1000, 1000, 0});
    const ObjectId roof_house =
        spawn(sim, ObjectKind::OpenHouse, "house_noground.e4p", "RoofHouse", {2000, 1000, 0});
    spawn(sim, ObjectKind::OpenHouse, "house_bare.e4p", "BareHouse", {3000, 1000, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "firefighter.e4p", "FF", {1000, 640, 0});
    const ObjectId civ = spawn(sim, ObjectKind::Person, "civilian.e4p", "Civ", {1000, 640, 0});
    const ObjectId roof_civ = spawn(sim, ObjectKind::Person, "civilian.e4p", "RoofCiv", {2000, 800, 0});

    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/open_houses_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(host, *sid, "TestHouseListAndDoors") == 32767);
    sim.execute(cmd::SetHouseState{house, 91, false, true});
    CHECK(call_int(host, *sid, "TestOpenLockedDoor") == 3);
    CHECK(sim.world().house_state(house).doors.at(91).first);

    // Put persons inside the houses via sim commands.
    sim.execute(cmd::EnterHouse{ff, house, ActionInsert::NewList});
    sim.execute(cmd::EnterHouse{civ, house, ActionInsert::NewList});
    sim.execute(cmd::SetPersonBehaviour{roof_civ, cmd::BehaviourSetting::EnteredHouse,
                                        0, false, {}, roof_house});
    for (int i = 0; i < 60; ++i) sim.tick();
    CHECK((sim.world().flags(sim.world().slot(house)) & kRoofOff) != 0);
    CHECK_FALSE((sim.world().flags(sim.world().slot(roof_house)) & kRoofOff) != 0);

    CHECK(call_int(host, *sid, "TestPersonsInside") == 127);

    REQUIRE(call_int(host, *sid, "LeaveWithInvalidHouse") == 1);
    sim.tick();
    CHECK(sim.world().mover(ff)->house == house);
    CHECK(sim.world().mover(ff)->actions.empty());
    sim.execute(cmd::LeaveHouse{ff, house, ActionInsert::NewList});
    for (int i = 0; i < 60; ++i) sim.tick();
    CHECK_FALSE((sim.world().flags(sim.world().slot(house)) & kRoofOff) != 0);
    CHECK(sim.world().mover(ff)->house == kNoObject);
}

TEST_CASE("OpenHouse jump pad queries follow the deployed object through pickup") {
    auto options = house_setup();
    options.compat.deployed_jumppad = "cushion";
    Simulation sim(options);
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house_ground.e4p", "House", {});
    const auto target = sim.jumppad_target(house);
    REQUIRE(target);
    const auto ff = spawn(sim, ObjectKind::Person, "firefighter.e4p", "FF", *target);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/pad_test.script", R"(
int PadState()
{
    OpenHouseList houses("House");
    OpenHouse *h = houses.GetOpenHouse(0);
    if (!Game::ExistsHouseForJumpad()) return -1;
    if (!h->HasJumppad()) {
        if (h->GetJumppadID() != 0 || Game::ExistsInstalledJumppad() || h->IsJumppadInstalling()
            || h->IsJumppadInstalled() || h->IsJumppadDeinstalling()) return -2;
        return 0;
    }
    if (!Game::ExistsInstalledJumppad()) return -3;
    GameObjectList objects = Game::GetGameObjects();
    for (int i = 0; i < objects.GetNumObjects(); i++) {
        GameObject *obj = objects.GetObject(i);
        if (!obj->IsJumppad()) continue;
        if (obj->GetID() != h->GetJumppadID()) return -4;
        if (obj->HasAnyAction() != h->IsJumppadInstalling()) return -5;
        if (obj->IsCurrentAction("EActionJumppadBlowup") != h->IsJumppadInstalling()) return -6;
        if (obj->IsIdle() == obj->HasAnyAction()) return -8;
        int state = 0;
        if (h->IsJumppadInstalling()) state += 1;
        if (h->IsJumppadInstalled()) state += 2;
        if (h->IsJumppadDeinstalling()) state += 4;
        return state;
    }
    return -7;
}
)");
    REQUIRE(sid);
    const auto state = [&] { return call_int(**host, *sid, "PadState"); };
    CHECK(state() == 0);
    sim.execute(cmd::SetMissionCounter{"Houses for jumppad", 0});
    CHECK(state() == -1);
    sim.execute(cmd::SetMissionCounter{"Houses for jumppad", 1});
    sim.execute(cmd::SetEquipment{ff, model::kEquipJumppad});
    sim.execute(cmd::UseEquipment{ff, house, 0, {}});
    for (int i = 0; i < 24; ++i) sim.tick();
    REQUIRE(state() == 1);
    REQUIRE(sim.house_jumppad(house));
    const auto id = sim.house_jumppad(house)->object;
    for (int i = 0; i < 80; ++i) sim.tick();
    CHECK(state() == 2);
    sim.execute(cmd::SetHidden{id, true});
    CHECK(state() == -3);
    sim.execute(cmd::SetHidden{id, false});
    cmd::PushOrder pickup;
    pickup.object = ff;
    pickup.kind = OrderKind::PickUp;
    pickup.target = id;
    sim.execute(pickup);
    sim.tick();
    CHECK(state() == 4);
    for (int i = 0; i < 80; ++i) sim.tick();
    CHECK(state() == 0);
}

namespace {
std::filesystem::path montana_command_dir() {
    const auto* game = std::getenv("OE_GAME_DIR");
    if (!game) return {};
    const auto* mods = std::getenv("OE_MODS_DIR");
    const auto root = mods ? std::filesystem::path(mods)
                           : std::filesystem::path(game).parent_path().parent_path() / "mods";
    for (const char* name : {"Montana", "Montana Mod 2.5 Public"}) {
        const auto dir = root / name;
        if (std::filesystem::exists(dir / "Scripts/Game/Command/EnterHouse.script")) return dir;
    }
    return {};
}
} // namespace

TEST_CASE("Montana: police search script stages suspects in a synthetic closed house" *
          doctest::skip(montana_command_dir().empty())) {
    vfs::Vfs files;
    auto mod = vfs::DirectoryMount::open(montana_command_dir());
    REQUIRE(mod);
    files.add_mount("mod", std::move(*mod));
    Simulation sim(house_setup());
    const Vec3 at{720, 340, 0};
    const auto house_id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "home", "DummyHouse", at, 0, kNoPlayer});
    sim.execute(cmd::AssignCommand{house_id, "DummyBuildingSearchPolice"});
    sim.execute(cmd::Spawn{ObjectKind::Person, "civilian.e4p", "walker", {}, 0, kNoPlayer});
    auto host = LegacyScriptHost::create(files);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load("Scripts/Game/Command/EnterHouse.script");
    REQUIRE(sid);
    const Value args[] = {game_object_ref(house_id), game_object_ref(house_id), std::int64_t{99}};
    REQUIRE((*host)->call_method(*sid, "DummyBuildingSearchPolice", "PushActions", args));
    sim.tick();
    Snapshot view;
    sim.write_snapshot(view);
    int count = 0;
    for (const auto& p : sim.persons().all()) {
        if (p.role != PersonRole::Gangster) continue;
        ++count;
        const auto slot = sim.world().slot(p.id);
        CHECK(sim.world().user_data(slot) == static_cast<int>(house_id.value));
        CHECK(sim.world().position(slot) == at);
        REQUIRE(view.find(p.id));
        CHECK((view.find(p.id)->flags & kHidden) != 0);
        CHECK((sim.world().flags(slot) & kUnplaced) != 0);
        sim.execute(cmd::SetPosition{p.id, {720, 540, 0}});
        CHECK((sim.world().flags(slot) & kUnplaced) == 0);
    }
    CHECK(count >= 1);
    CHECK(count <= 3);
    sim.write_snapshot(view);
    for (const auto& p : sim.persons().all()) {
        if (p.role == PersonRole::Gangster) CHECK((view.find(p.id)->flags & kHidden) == 0);
    }
}

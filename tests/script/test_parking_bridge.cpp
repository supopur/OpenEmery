// The legacy API calls of KH's Ctrl+right-click parking (move.script, command_frei) against
// oe::sim::Simulation: GetSpeed while standing, PushActionMoveToPoint to the marker,
// SetRotation from the marker, FindFreePosition for a vehicle, SetPosition.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int OpenDoor()
{
    GameObject *door = Find("door");
    if (!door->IsValid()) return -1;
    door->PushActionRotateTarget(ACTION_NEWLIST, door, 0.f, -110.f, 0.f, 1.f);
    door->PushActionRotateTarget(ACTION_APPEND, door, 0.f, 110.f, 0.f, 1.f);
    return 1;
}

int CheckPlacement()
{
    Vehicle wreck(Find("wreck"));
    Vehicle other(Find("other"));
    if (!wreck.IsParking() || other.IsParking()) return -1;
    wreck.SetParking(false);
    return wreck.IsParking() ? -2 : 1;
}

int Parked(const char *name)
{
    Vehicle v(Find(name));
    return v.IsParking() ? 1 : 0;
}
int WreckParked() { return Parked("wreck"); }
int OwnParked() { return Parked("own"); }
int Unpark()
{
    Vehicle v(Find("wreck"));
    v.SetParking(false);
    return 1;
}

int Speeds()
{
    GameObject *car = Find("car");
    if (!car->IsValid())
        return -1;
    Vehicle vehicle(car);
    if (vehicle.IsParking()) return -21;
    vehicle.SetParking(true);
    if (!vehicle.IsParking()) return -22;
    vehicle.SetParking(false);
    if (vehicle.IsParking()) return -23;
    // Standing, GetSpeed is the top speed: KH keeps it in a childID and gives it back to SetSpeed.
    float s = car->GetSpeed();
    if (Math::fabs(s - 10.0f) > 0.05f)
        return -2;
    car->SetSpeed(0.3f);
    if (Math::fabs(car->GetSpeed() - 0.3f) > 0.01f)
        return -3;
    car->SetSpeed(s);
    return 1;
}

int Glide()
{
    GameObject *car = Find("car");
    GameObject *maker = Find("maker_1");
    if (!car->IsValid() || !maker->IsValid())
        return -1;
    car->PushActionMoveToPoint(ACTION_NEWLIST, maker, 8.0f);
    return 1;
}

int Park()
{
    GameObject *car = Find("car");
    GameObject *maker = Find("maker_1");
    car->SetRotation(maker);
    Vector p = maker->GetPosition();
    if (!Game::FindFreePosition(car, p, 500.0f))
        return -1;
    car->SetPosition(p);
    return 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

model::UnitPrototype unit_of(bool collision) {
    model::UnitPrototype u;
    u.mover_class = model::MoverClass::Car;
    u.collision = collision;
    return u;
}

ObjectId spawn(Simulation& sim, const char* proto, const char* name, Vec3 at, float heading) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, proto, name, at, heading, PlayerId{1}});
    return id;
}

} // namespace

TEST_CASE("script: parking starts from the vehicle placement and allows a false override") {
    model::Map map;
    model::MapObject car;
    car.kind = model::MapObjectKind::Vehicle;
    car.prototype = "car.e4p";
    car.id = 1;
    car.name = "wreck";
    car.parked = true;
    map.objects.push_back(car);
    car.id = 2;
    car.name = "other";
    car.parked = false;
    map.objects.push_back(car);
    Simulation sim(map, {});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/parking_test.script", kScript);
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "CheckPlacement") == 1);
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: a wreck made at run time counts as parked once it stands abandoned") {
    SimSetup setup;
    setup.units["car.e4p"] = unit_of(true);
    setup.vehicle_sizes["car.e4p"] = {300, 120};
    Simulation sim(setup);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/parking_test.script", kScript);
    REQUIRE(sid);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "wreck", {0, 0, 0}, 0, kNoPlayer});
    spawn(sim, "car.e4p", "own", {2000, 0, 0}, 0);
    sim.tick();
    CHECK(call_int(**host, *sid, "WreckParked") == 0); // a new vehicle is not
    for (int i = 0; i < static_cast<int>(2 / sim.dt()); ++i) sim.tick();
    CHECK(call_int(**host, *sid, "WreckParked") == 1);
    CHECK(call_int(**host, *sid, "OwnParked") == 0); // a player's vehicle
    CHECK(call_int(**host, *sid, "Unpark") == 1);
    CHECK(call_int(**host, *sid, "WreckParked") == 0); // the script's word counts
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: parking stops short of an occupied marker and finds a free place") {
    SimSetup setup;
    setup.units["car.e4p"] = unit_of(true);
    setup.units["truck.e4p"] = unit_of(true);
    setup.units["maker.e4p"] = unit_of(false);
    for (const char* p : {"car.e4p", "truck.e4p", "maker.e4p"}) {
        setup.vehicle_sizes[p] = {300, 120};
    }
    Simulation sim(setup);
    const ObjectId car = spawn(sim, "car.e4p", "car", {0, 0, 0}, 0);
    const Vec3 spot{600, 200, 0};
    const float marked = 1.0f;
    spawn(sim, "maker.e4p", "maker_1", spot, marked);
    spawn(sim, "truck.e4p", "truck", spot, 0); // someone parked on the marked spot

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid_res = host.load_source("Scripts/Game/Command/parking_test.script", kScript);
    REQUIRE(sid_res);
    const ScriptId sid = *sid_res;

    CHECK(call_int(host, sid, "Speeds") == 1);

    // A solid truck stops the glide even though the marker has no collision shape.
    CHECK(call_int(host, sid, "Glide") == 1);
    const int ticks = static_cast<int>(10 / sim.dt());
    for (int i = 0; i < ticks && !sim.world().mover(car)->actions.empty(); ++i) {
        sim.tick();
    }
    const std::uint32_t slot = sim.world().slot(car);
    CHECK(sim.world().mover(car)->actions.empty());
    CHECK(distance_xy(sim.world().position(slot), spot) > 250);
    CHECK(sim.place_free(car, sim.world().position(slot), sim.world().mover(car)->heading));

    // The check: the truck is in the way, so the car moves to the nearest free place, still
    // facing the marked way (218 units across the truck's side is the least that clears it).
    CHECK(call_int(host, sid, "Park") == 1);
    const Vec3 parked = sim.world().position(slot);
    CHECK(std::abs(wrap_angle(sim.world().mover(car)->heading - marked)) < 0.01f);
    CHECK(sim.place_free(car, parked, marked));
    CHECK(distance_xy(parked, spot) > 200);
    CHECK(distance_xy(parked, spot) < 300);

    host.set_simulation(nullptr);
}

TEST_CASE("script: a stationary door swings relative to its placed pose and closes again") {
    model::Map map;
    model::MapObject door;
    door.id = 42;
    door.name = "door";
    door.kind = model::MapObjectKind::Object;
    door.rotation = rotation_z(0.7f);
    map.objects.push_back(door);
    Simulation sim(map, SimSetup{});
    const ObjectId id{door.id};
    REQUIRE_FALSE(sim.world().mover(id));
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("Scripts/Game/Command/door_test.script", kScript);
    REQUIRE(sid);
    REQUIRE(call_int(**host, *sid, "OpenDoor") == 1);
    REQUIRE(sim.world().mover(id));
    REQUIRE(sim.world().mover(id)->actions.size() == 2);
    Snapshot frame;
    for (int i = 0; i < 10; ++i) sim.tick();
    sim.write_snapshot(frame);
    REQUIRE(frame.find(id));
    CHECK(frame.find(id)->heading == doctest::Approx(0.7f - 55.f * kPi / 180.f).epsilon(0.001));
    for (int i = 0; i < 40; ++i) sim.tick();
    sim.write_snapshot(frame);
    CHECK(heading_of(frame.find(id)->rotation) == doctest::Approx(0.7f).epsilon(0.001));
    CHECK(sim.world().mover(id)->actions.empty());
    (*host)->set_simulation(nullptr);
}

TEST_CASE("script: airport mission gets glide speed and can intercept an untargeted evacuation") {
    SimSetup setup;
    setup.units["plane"] = unit_of(false);
    Simulation sim(setup);
    spawn(sim, "plane", "aircraft", {}, 0);
    spawn(sim, "plane", "frame", {100, 0, 0}, 0);
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("airport_test.script", R"(
int observed = 0;
object Airport : MissionScript
{
    ActionCallbackResult OnPreAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionEvacuate" && data->Parameters[0].iValue == -1) {
            observed |= 2;
            return ACTION_SKIP;
        }
        return ACTION_CONTINUE;
    }
    void OnPostAction(const char *action, ActionCallback *data)
    {
        if (action == "EActionMoveToPoint" && Math::fabs(data->Parameters[0].fValue - 65.0f) < 0.01f)
            observed |= 1;
    }
};
int Start()
{
    GameObjectList plane("aircraft");
    GameObjectList frames("frame");
    plane.GetObject(0)->PushActionMoveToPoint(ACTION_NEWLIST, frames.GetObject(0), 65.0f);
    plane.GetObject(0)->PushActionEvacuate(ACTION_APPEND, NULL);
    return 1;
}
int Seen() { return observed; }
)");
    REQUIRE(sid);
    sim.execute(cmd::SetMissionActive{true});
    CHECK(call_int(**host, *sid, "Start") == 1);
    for (int i = 0; i < 10; ++i) sim.tick();
    CHECK(call_int(**host, *sid, "Seen") == 3);
    (*host)->set_simulation(nullptr);
}

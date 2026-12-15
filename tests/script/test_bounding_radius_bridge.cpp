// Actor::GetBoundingRadius, GetBoundingRadiusXY and GetBoundingRadiusDistXYToObject
// through the legacy script API against a bound oe::sim::Simulation.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

SimSetup setup() {
    SimSetup s;
    s.vehicle_sizes["car.e4p"] = {300, 400}; // half-diagonal = 250
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, PlayerId{1}});
    return id;
}

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

bool Near(float a, float b)
{
    float d = a - b;
    return d > -0.1f && d < 0.1f;
}

int CheckRadii()
{
    GameObject *car = Find("car");
    GameObject *ff = Find("ff");
    GameObject *near_ff = Find("near");
    if (!car->IsValid() || !ff->IsValid() || !near_ff->IsValid())
        return -1;

    if (!Near(car->GetBoundingRadius(), 250.0f))
        return -2;
    if (!Near(car->GetBoundingRadiusXY(), 250.0f))
        return -3;
    if (!Near(ff->GetBoundingRadius(), 20.0f))
        return -4;
    if (!Near(ff->GetBoundingRadiusXY(), 20.0f))
        return -5;

    // Distance between (0, 0) and (300, 0) minus 250 and 20 = 30.
    if (!Near(car->GetBoundingRadiusDistXYToObject(ff), 30.0f))
        return -6;
    if (!Near(ff->GetBoundingRadiusDistXYToObject(car), 30.0f))
        return -7;

    // Overlapping: (0, 0) and (100, 0) -> 100 - 250 - 20 = -170, clamped to 0.
    if (!Near(car->GetBoundingRadiusDistXYToObject(near_ff), 0.0f))
        return -8;

    // Invalid actor and null target return 0.
    Actor invalid;
    if (!Near(invalid.GetBoundingRadius(), 0.0f))
        return -9;
    if (!Near(invalid.GetBoundingRadiusXY(), 0.0f))
        return -10;
    if (!Near(invalid.GetBoundingRadiusDistXYToObject(ff), 0.0f))
        return -11;
    if (!Near(car->GetBoundingRadiusDistXYToObject(NULL), 0.0f))
        return -12;
    if (!Near(car->GetBoundingRadiusDistXYToObject(&invalid), 0.0f))
        return -13;

    return 1;
}
)";

} // namespace

TEST_CASE("script: Actor bounding radius and XY distance") {
    Simulation sim(setup());
    spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0});
    spawn(sim, ObjectKind::Person, "", "ff", {300, 0, 0});
    spawn(sim, ObjectKind::Person, "", "near", {100, 0, 0});

    vfs::Vfs empty_vfs;
    auto host_res = LegacyScriptHost::create(empty_vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);

    auto sid_res = host.load_source("Scripts/Game/Command/bounding_radius_test.script", kScript);
    REQUIRE(sid_res);

    auto r = host.call_function(*sid_res, "CheckRadii");
    REQUIRE(r);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    CHECK(std::get<std::int64_t>(*r) == 1);

    host.set_simulation(nullptr);
}

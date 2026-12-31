// Rigid bodies: switching physics on, falling, resting on the ground, forces, freezing, collision
// modes, events, removal, and the cost of a few hundred bodies (docs/sim.md, "Physics").
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

ObjectId spawn_crate(Simulation& sim, Vec3 at, const char* name = "") {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", name, at, 0, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

void set(Simulation& sim, ObjectId id, PhysicsValue what, float value = 1, Vec3 vec = {}) {
    sim.execute(cmd::SetPhysics{id, what, value, vec});
}

void run(Simulation& sim, float seconds) {
    const auto n = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < n; ++i) {
        sim.tick();
    }
}

// A map with sloped ground: z = x / 10, 40 x 40 samples of 100 units.
model::Map sloped_map() {
    model::Map m;
    m.terrain.width = m.terrain.height = 40;
    m.terrain.spacing = 100;
    m.terrain.origin = {0, 0};
    m.terrain.heights.resize(40 * 40);
    for (std::uint32_t r = 0; r < 40; ++r) {
        for (std::uint32_t c = 0; c < 40; ++c) {
            m.terrain.heights[r * 40 + c] = static_cast<float>(c) * 10;
        }
    }
    return m;
}

} // namespace

TEST_CASE("physics: nothing happens without physics, a switched-on object falls and rests on the ground") {
    Simulation sim{SimSetup{}};
    const ObjectId a = spawn_crate(sim, {500, 500, 400});
    run(sim, 1);
    CHECK(pos(sim, a).z == doctest::Approx(400)); // no physics: it hangs in the air
    CHECK(sim.physics().body_count() == 0);

    set(sim, a, PhysicsValue::Simulating);
    CHECK(sim.physics().find(a)->enabled);
    CHECK(sim.physics().mass(a) > 0);
    bool touched = false;
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    CHECK(pos(sim, a).z < 400);
    Vec3 v;
    REQUIRE(sim.physics().linear_velocity(a, v));
    CHECK(v.z < 0);
    for (int i = 0; i < 100; ++i) { // it lands, then goes to sleep (no more contacts)
        sim.tick();
        touched = touched || sim.physics().find(a)->touched;
    }
    CHECK(std::abs(pos(sim, a).z) < 5); // on the ground
    CHECK(std::abs(pos(sim, a).x - 500) < 10);
    CHECK(touched);
}

TEST_CASE("physics: the ground follows the terrain") {
    Simulation sim(sloped_map(), SimSetup{});
    const ObjectId a = spawn_crate(sim, {2000, 2000, 1000});
    set(sim, a, PhysicsValue::Simulating);
    set(sim, a, PhysicsValue::Friction, 5);
    run(sim, 3);
    // The terrain there is 200 high; the crate rests on it (allowing for sliding down a slope).
    const Vec3 p = pos(sim, a);
    CHECK(std::abs(p.z - p.x / 10) < 15);
    CHECK(p.z > 100);
    // Rows are not mirrored: a crate dropped at a different y lands at the same height.
    const ObjectId b = spawn_crate(sim, {2000, 600, 1000});
    set(sim, b, PhysicsValue::Simulating);
    set(sim, b, PhysicsValue::Friction, 5);
    run(sim, 3);
    CHECK(std::abs(pos(sim, b).z - pos(sim, b).x / 10) < 15);
    CHECK(std::abs(pos(sim, b).y - 600) < 100);
}

TEST_CASE("physics: velocity, forces, freezing, static and disabling") {
    Simulation sim{SimSetup{}};
    const ObjectId a = spawn_crate(sim, {0, 0, 200});
    set(sim, a, PhysicsValue::Simulating);
    set(sim, a, PhysicsValue::Velocity, 0, {500, 0, 0});
    Vec3 v;
    REQUIRE(sim.physics().linear_velocity(a, v));
    CHECK(v.x == doctest::Approx(500));
    run(sim, 0.5f);
    CHECK(pos(sim, a).x > 100);

    // An impulse changes the speed by impulse / mass.
    const ObjectId b = spawn_crate(sim, {5000, 0, 5000});
    set(sim, b, PhysicsValue::Simulating);
    const float m = sim.physics().mass(b);
    sim.execute(cmd::ApplyForce{b, {m * 100, 0, 0}, {}, true}); // units: 100 per metre
    REQUIRE(sim.physics().linear_velocity(b, v));
    CHECK(v.x == doctest::Approx(100).epsilon(0.02));

    // Frozen: held in the air; let go: falls.
    const ObjectId c = spawn_crate(sim, {0, 5000, 3000});
    set(sim, c, PhysicsValue::Simulating);
    set(sim, c, PhysicsValue::Frozen);
    run(sim, 1);
    CHECK(pos(sim, c).z == doctest::Approx(3000));
    set(sim, c, PhysicsValue::Frozen, 0);
    run(sim, 0.5f);
    CHECK(pos(sim, c).z < 3000);

    // Static likewise; disabling simulation keeps the body in place.
    const ObjectId d = spawn_crate(sim, {0, 8000, 3000});
    set(sim, d, PhysicsValue::Static);
    set(sim, d, PhysicsValue::Simulating);
    run(sim, 0.5f);
    CHECK(pos(sim, d).z == doctest::Approx(3000));
    set(sim, c, PhysicsValue::Simulating, 0);
    const float z = pos(sim, c).z;
    run(sim, 0.5f);
    CHECK(pos(sim, c).z == doctest::Approx(z));
    set(sim, c, PhysicsValue::Enabled, 0);
    CHECK(sim.physics().mass(c) == 0);
}

TEST_CASE("physics: collision modes, contacts and events") {
    Simulation sim{SimSetup{}};
    // Two bodies stacked; the upper rests on the lower.
    const ObjectId low = spawn_crate(sim, {0, 0, 0});
    const ObjectId high = spawn_crate(sim, {0, 0, 600});
    set(sim, low, PhysicsValue::Simulating);
    set(sim, high, PhysicsValue::Simulating);
    set(sim, high, PhysicsValue::ContactCallback);
    set(sim, high, PhysicsValue::StartEvent, 4.0f);
    int contacts = 0, physics_events = 0;
    for (int i = 0; i < 100; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            contacts += std::holds_alternative<event::Contact>(e) ? 1 : 0;
            if (std::holds_alternative<event::PhysicsEvent>(e)) {
                CHECK(i == 1); // Three physics steps per tick at the default tick rate.
                ++physics_events;
            }
        }
    }
    CHECK(contacts > 0);
    CHECK(physics_events == 1);
    CHECK(pos(sim, high).z > pos(sim, low).z + 10);

    // Ignoring the world: it falls through the ground.
    const ObjectId ghost = spawn_crate(sim, {5000, 0, 300});
    set(sim, ghost, PhysicsValue::Simulating);
    set(sim, ghost, PhysicsValue::CollisionMode, -9);
    run(sim, 3);
    CHECK(pos(sim, ghost).z < -100);

    // Would the crate collide there?
    CHECK(sim.physics().would_collide(sim.world(), low, {0, 0, -30}));        // into the ground
    CHECK(sim.physics().would_collide(sim.world(), low, {0, 0, 300}) == false);
}

TEST_CASE("physics: explosions throw bodies, removed objects lose their bodies, players cannot command") {
    Simulation sim{SimSetup{}};
    const ObjectId bomb = spawn_crate(sim, {0, 0, 0});
    const ObjectId near_crate = spawn_crate(sim, {300, 0, 0});
    const ObjectId far_crate = spawn_crate(sim, {5000, 0, 0});
    set(sim, near_crate, PhysicsValue::Simulating);
    set(sim, far_crate, PhysicsValue::Simulating);
    run(sim, 2);
    sim.execute(cmd::ExplosionForce{bomb, 1500, 1500});
    Vec3 v, w;
    REQUIRE(sim.physics().linear_velocity(near_crate, v));
    REQUIRE(sim.physics().linear_velocity(far_crate, w));
    CHECK(v.x > 500);
    CHECK(v.z > 0);
    CHECK(std::abs(w.x) < 1);

    const auto before = sim.physics().body_count();
    sim.execute(cmd::Remove{near_crate});
    sim.tick();
    CHECK(sim.physics().body_count() == before - 1);
    CHECK(sim.physics().find(near_crate) == nullptr);

    sim.submit({PlayerId{3}, cmd::SetPhysics{far_crate, PhysicsValue::Static, 1, {}}});
    sim.tick();
    CHECK_FALSE(sim.physics().find(far_crate)->is_static);
}

TEST_CASE("physics: cost of 300 bodies per tick") {
    Simulation sim{SimSetup{}};
    std::vector<ObjectId> ids;
    for (int i = 0; i < 300; ++i) {
        const ObjectId id = spawn_crate(sim, {static_cast<float>(i % 20) * 120, static_cast<float>(i / 20) * 120,
                                              200 + static_cast<float>(i % 7) * 150});
        set(sim, id, PhysicsValue::Simulating);
        ids.push_back(id);
    }
    using Clock = std::chrono::steady_clock;
    double first = 0, worst = 0, total = 0;
    int ticks = 0;
    for (int i = 0; i < 100; ++i) { // 5 seconds: the fall, the pile, the settling
        const auto t0 = Clock::now();
        sim.tick();
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        first = i == 0 ? ms : first;
        worst = std::max(worst, ms);
        total += ms;
        ++ticks;
    }
    MESSAGE("300 bodies: mean " << total / ticks << " ms/tick, worst " << worst << " ms, physics last tick "
                                << sim.stats().physics_ms << " ms");
    CHECK(sim.physics().body_count() == 301);
    for (const ObjectId id : ids) {
        CHECK(std::isfinite(pos(sim, id).z));
    }
}

namespace {

// A world and its physics without a Simulation (set_shape and static boxes change the system).
struct ShapedRig {
    World world;
    PhysicsSystem physics;
    model::Heightfield ground; // empty: flat at z = 0
    PhysicsEvents events;
    std::vector<Impact> impacts;

    ObjectId add(ObjectKind kind, Vec3 at) {
        World::ObjectSpec spec;
        spec.kind = kind;
        spec.position = at;
        return world.create(spec);
    }
    ObjectId car(Vec3 at, Vec3 half, float mass) {
        const ObjectId id = add(ObjectKind::Vehicle, at);
        REQUIRE(physics.set_shape(world, ground, id, BodyShape{half, mass, half.z * 0.7f}));
        REQUIRE(physics.set(world, ground, id, PhysicsValue::Simulating, 1, {}));
        return id;
    }
    void send(ObjectId id, Vec3 velocity) {
        REQUIRE(physics.set(world, ground, id, PhysicsValue::Velocity, 0, velocity));
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            events.clear();
            physics.update(world, ground, 0.05f, events);
            impacts.insert(impacts.end(), events.impacts.begin(), events.impacts.end());
        }
    }
    Vec3 at(ObjectId id) const { return world.position(world.slot(id)); }
};

} // namespace

TEST_CASE("physics: a shaped body rests level with its origin on the ground") {
    ShapedRig rig;
    const ObjectId a = rig.car({500, 500, 80}, {200, 90, 70}, 1400);
    CHECK(rig.physics.mass(a) == doctest::Approx(1400));
    rig.run(60);
    CHECK(std::abs(rig.at(a).z) < 5);
    CHECK(std::abs(rig.at(a).x - 500) < 5);
    CHECK(rig.world.rotation(rig.world.slot(a)).m[2][2] > 0.999f);
}

TEST_CASE("physics: two shaped bodies driven into each other report one impact") {
    ShapedRig rig;
    const ObjectId a = rig.car({0, 0, 0}, {200, 90, 70}, 1500);
    const ObjectId b = rig.car({1000, 0, 0}, {200, 90, 70}, 1500);
    rig.send(a, {1000, 0, 0});
    rig.send(b, {-1000, 0, 0});
    rig.run(10);
    int between = 0;
    for (const Impact& hit : rig.impacts) {
        if (hit.a == a && hit.b == b) {
            ++between;
            CHECK(hit.closing_speed > 1000);
            CHECK(hit.closing_speed < 2100);
            CHECK(hit.normal.x > 0.9f);
            CHECK(std::abs(hit.point.x - 500) < 100);
        }
    }
    CHECK(between == 1);
    Vec3 va, vb;
    REQUIRE(rig.physics.linear_velocity(a, va));
    REQUIRE(rig.physics.linear_velocity(b, vb));
    CHECK(std::abs(va.x) < 500);
    CHECK(std::abs(vb.x) < 500);
}

TEST_CASE("physics: a fast shaped body is stopped by a thin static box until it is removed") {
    ShapedRig rig;
    const StaticBox wall{{1000, 0, 100}, {5, 300, 100}, 0};
    const std::uint32_t handle = rig.physics.add_static_boxes(std::span(&wall, 1));
    REQUIRE(handle != 0);
    const ObjectId a = rig.car({0, 0, 0}, {100, 50, 50}, 1000);
    rig.send(a, {20000, 0, 0}); // further per step than the body and the wall are long
    rig.run(10);
    CHECK(rig.at(a).x < 920);
    CHECK_FALSE(rig.impacts.empty());
    for (const Impact& hit : rig.impacts) {
        CHECK(hit.a == ObjectId{});
    }

    rig.physics.remove_static_boxes(handle);
    const ObjectId b = rig.car({0, -220, 0}, {100, 50, 50}, 1000);
    rig.send(b, {20000, 0, 0});
    rig.run(3);
    CHECK(rig.at(b).x > 1500);
}

TEST_CASE("physics: bodies without a shape report no impacts") {
    ShapedRig rig;
    const ObjectId a = rig.add(ObjectKind::Object, {0, 0, 100});
    const ObjectId b = rig.add(ObjectKind::Object, {300, 0, 100});
    REQUIRE(rig.physics.set(rig.world, rig.ground, a, PhysicsValue::Simulating, 1, {}));
    REQUIRE(rig.physics.set(rig.world, rig.ground, b, PhysicsValue::Simulating, 1, {}));
    rig.send(a, {800, 0, 0});
    rig.send(b, {-800, 0, 0});
    rig.run(20);
    CHECK(rig.impacts.empty());
}

TEST_CASE("water physics: floating requires actual immersion and repeated floatage factors compose") {
    model::Map map;
    auto& liquid = map.entities.emplace_back();
    liquid.name = "reservoir";
    liquid.kind = model::MapEntityKind::Liquid;
    liquid.area.emplace().points = {{-1000, -1000, 500}, {1000, -1000, 500},
                                   {1000, 1000, 500}, {-1000, 1000, 500}};
    Simulation sim(map, SimSetup{});
    const auto high = spawn_crate(sim, {0, 0, 900});
    const auto light = spawn_crate(sim, {-300, 0, 300});
    const auto heavy = spawn_crate(sim, {300, 0, 300});
    for (const auto id : {high, light, heavy}) set(sim, id, PhysicsValue::Simulating);
    sim.execute(cmd::SetWaterAir{heavy, WaterAirValue::Floatage, 0.5f});
    sim.execute(cmd::SetWaterAir{heavy, WaterAirValue::Floatage, 0.5f});
    CHECK(sim.world().water_air(heavy).floatage == doctest::Approx(0.25f));
    sim.tick();
    CHECK_FALSE(sim.physics().find(high)->floating);
    CHECK(sim.physics().find(light)->floating);
    CHECK(sim.physics().find(heavy)->floating);
    CHECK(pos(sim, light).z > 300);
    CHECK(pos(sim, heavy).z < 300);
    sim.execute(cmd::SetLiquidActive{"RESERVOIR", false});
    sim.tick();
    CHECK_FALSE(sim.physics().find(light)->floating);
    CHECK_FALSE(sim.physics().find(heavy)->floating);
}

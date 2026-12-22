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

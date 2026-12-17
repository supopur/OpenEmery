// Simulation level of detail: tiers by distance to the players' cameras and units, and that an
// object keeps its state, its route and its way to the goal when it changes tier
// (docs/sim.md "Simulation LOD", D-115).
#include "sim_test_maps.hpp"

#include "oe/sim/lod.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

// A long street along the x axis in a 4,096 square map; small LOD radii so that the street is
// long enough to cross all three tiers.
model::Map street_map() {
    model::Map m = test::flat_map();
    test::add_street(m, {{-1900, 0, 0}, {1900, 0, 0}}, 150, "main");
    return m;
}

SimSetup lod_setup(bool enabled = true) {
    SimSetup s;
    s.lod.enabled = enabled;
    s.lod.unit_full = 500;
    s.lod.unit_reduced = 1300;
    s.lod.view_full = 500;
    s.lod.view_reduced = 1300;
    s.lod.refresh_ticks = 2;
    s.vehicle_sizes["car.e4p"] = {300, 120};
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at, PlayerId owner = kNoPlayer) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, owner});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

LodTier tier(const Simulation& sim, ObjectId id) {
    const Mover* m = sim.world().mover(id);
    REQUIRE(m);
    return m->lod;
}

bool finished(const Simulation& sim, ObjectId id, bool& success) {
    for (const Event& e : sim.events()) {
        if (const auto* f = std::get_if<event::ActionFinished>(&e); f && f->object == id) {
            success = f->success;
            return true;
        }
    }
    return false;
}

// Drives a car from x = from to x = to; returns the seconds it took (-1: it did not arrive).
struct Trip {
    float seconds = -1;
    std::vector<Vec3> path; // every tick
    std::vector<LodTier> tiers;
    Vec3 end;
};

Trip drive(SimSetup setup, float from, float to, bool watcher, float max_seconds = 40) {
    Simulation sim(street_map(), setup);
    if (watcher) {
        spawn(sim, ObjectKind::Person, "watcher.e4p", {from, 120, 0}, PlayerId{1});
    }
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {from, 0, 0});
    sim.tick();
    sim.submit(cmd::MoveTo{car, {to, 0, 0}});
    Trip t;
    const int ticks = static_cast<int>(max_seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        t.path.push_back(pos(sim, car));
        t.tiers.push_back(tier(sim, car));
        bool ok = false;
        if (finished(sim, car, ok)) {
            t.seconds = static_cast<float>(i + 1) * sim.dt();
            break;
        }
    }
    t.end = pos(sim, car);
    return t;
}

} // namespace

TEST_CASE("lod: tiers by distance, with a margin against flapping") {
    LodMap map;
    map.add({{0, 0, 0}, 1000, 3000});
    CHECK(map.tier_at({500, 0, 0}) == LodTier::Full);
    CHECK(map.tier_at({2000, 0, 0}) == LodTier::Reduced);
    CHECK(map.tier_at({5000, 0, 0}) == LodTier::Coarse);
    // Height does not count.
    CHECK(map.tier_at({500, 0, 9000}) == LodTier::Full);
    // A tier is kept up to 15 % beyond its edge, and entered only inside it.
    CHECK(map.tier_at({1100, 0, 0}, LodTier::Full, 0.15f) == LodTier::Full);
    CHECK(map.tier_at({1100, 0, 0}, LodTier::Reduced, 0.15f) == LodTier::Reduced);
    CHECK(map.tier_at({3300, 0, 0}, LodTier::Reduced, 0.15f) == LodTier::Reduced);
    CHECK(map.tier_at({3300, 0, 0}, LodTier::Coarse, 0.15f) == LodTier::Coarse);
    CHECK(map.tier_at({1200, 0, 0}, LodTier::Full, 0.15f) == LodTier::Reduced);
    // The nearest of several interests decides.
    map.add({{9000, 0, 0}, 1000, 3000});
    CHECK(map.tier_at({8500, 0, 0}) == LodTier::Full);
    CHECK(map.tier_at({4500, 0, 0}) == LodTier::Coarse);
}

TEST_CASE("lod: units in one cell are one interest") {
    LodMap map;
    for (int i = 0; i < 50; ++i) {
        map.add_unit({100.0f + static_cast<float>(i), 100, 0}, 500, 1300);
    }
    CHECK(map.size() == 1);
    map.add_unit({5000, 100, 0}, 500, 1300);
    CHECK(map.size() == 2);
}

TEST_CASE("lod: without any camera or player unit everything is exact") {
    Simulation sim(street_map(), lod_setup());
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {-1500, 0, 0});
    sim.tick();
    sim.submit(cmd::MoveTo{car, {1500, 0, 0}});
    for (int i = 0; i < 100; ++i) {
        sim.tick();
        CHECK(tier(sim, car) == LodTier::Full);
    }
    CHECK(sim.stats().lod.interests == 0);
}

TEST_CASE("lod: a camera and a player's unit are interests") {
    Simulation sim(street_map(), lod_setup());
    const ObjectId near_car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {-1500, 0, 0});
    const ObjectId mid_car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {-700, 0, 0});
    const ObjectId far_car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {1500, 0, 0});
    sim.tick();
    sim.submit({PlayerId{1}, cmd::ReportCamera{{-1500, 0, 400}, {0, 0, -1}}});
    sim.tick();
    sim.tick();
    CHECK(tier(sim, near_car) == LodTier::Full);
    CHECK(tier(sim, mid_car) == LodTier::Reduced);
    CHECK(tier(sim, far_car) == LodTier::Coarse);
    CHECK(sim.stats().lod.interests == 1);

    // A unit a player owns far from the camera is an interest of its own.
    spawn(sim, ObjectKind::Person, "watcher.e4p", {1500, 120, 0}, PlayerId{1});
    sim.tick();
    sim.tick();
    sim.tick();
    CHECK(tier(sim, far_car) == LodTier::Full);
    CHECK(tier(sim, mid_car) == LodTier::Reduced);
    CHECK(sim.stats().lod.interests == 2);
}

TEST_CASE("lod: a car driving away changes tier without a jump and arrives as it would") {
    const Trip exact = drive(lod_setup(false), -1800, 1800, true);
    const Trip lod = drive(lod_setup(true), -1800, 1800, true);
    REQUIRE(exact.seconds > 0);
    REQUIRE(lod.seconds > 0);
    // It went through every tier on the way.
    CHECK(std::count(lod.tiers.begin(), lod.tiers.end(), LodTier::Full) > 5);
    CHECK(std::count(lod.tiers.begin(), lod.tiers.end(), LodTier::Reduced) > 5);
    CHECK(std::count(lod.tiers.begin(), lod.tiers.end(), LodTier::Coarse) > 20);
    // Arrived at the same place, in about the same time (the flow is a share of the top speed).
    CHECK(distance_xy(lod.end, exact.end) < 120);
    CHECK(lod.seconds == doctest::Approx(exact.seconds).epsilon(0.35));
    // No jump: over any second it covers about what the car can drive (500 units/s at most),
    // and it never goes backwards along the street.
    for (std::size_t i = 20; i < lod.path.size(); ++i) {
        CHECK(distance_xy(lod.path[i], lod.path[i - 20]) < 560);
        CHECK(lod.path[i].x >= lod.path[i - 1].x - 5);
    }
    // And it stays in its lane (the right-hand one: south of the middle going east; the street is
    // 600 wide, so the lane is 150 off the middle).
    for (std::size_t i = 40; i < lod.path.size(); ++i) {
        CHECK(std::abs(lod.path[i].y + 150) < 45);
    }
}

TEST_CASE("lod: the flow keeps the state, so an object that comes back to Full goes on") {
    Simulation sim(street_map(), lod_setup());
    const ObjectId watcher = spawn(sim, ObjectKind::Person, "watcher.e4p", {-1800, 120, 0}, PlayerId{1});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {-1800, 0, 0});
    sim.tick();
    sim.submit(cmd::MoveTo{car, {1800, 0, 0}});
    // Until it is coarse.
    for (int i = 0; i < 20 * 20 && tier(sim, car) != LodTier::Coarse; ++i) {
        sim.tick();
    }
    REQUIRE(tier(sim, car) == LodTier::Coarse);
    for (int i = 0; i < 10; ++i) {
        sim.tick();
    }
    const Mover before = *sim.world().mover(car);
    REQUIRE(before.actions.size() == 1);
    REQUIRE(before.route.size() >= 2);

    // The watcher comes to the car: the car is exact again, with the same route and goal.
    sim.submit(cmd::SetPosition{watcher, pos(sim, car) + Vec3{0, 120, 0}});
    Vec3 last = pos(sim, car);
    bool ok = false, done = false, was_full = false;
    std::size_t route_size = 0;
    for (int i = 0; i < 20 * 30 && !done; ++i) {
        sim.tick();
        const Vec3 now = pos(sim, car);
        if (tier(sim, car) == LodTier::Full) {
            // Exact from here on: never more than a car drives in a tick, and no jump at the change.
            if (!was_full) {
                route_size = sim.world().mover(car)->route.size();
                CHECK(sim.world().mover(car)->actions.size() == 1);
            }
            CHECK(distance_xy(now, last) < 60);
            was_full = true;
        }
        last = now;
        done = finished(sim, car, ok);
    }
    CHECK(was_full);
    CHECK(route_size == before.route.size());
    CHECK(done);
    CHECK(ok);
    CHECK(distance_xy(pos(sim, car), {1800, 0, 0}) < 200); // the lane is 150 off the middle
}

TEST_CASE("lod: a far car arrives, and with the same result run after run") {
    const Trip a = drive(lod_setup(), 1700, -1700, false);
    // A watcher at the other end: the car is coarse from the start.
    const auto far = [&] {
        Simulation sim(street_map(), lod_setup());
        spawn(sim, ObjectKind::Person, "watcher.e4p", {-1800, 120, 0}, PlayerId{1});
        const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {1800, 0, 0});
        sim.tick();
        sim.submit(cmd::MoveTo{car, {900, 0, 0}});
        std::vector<Vec3> path;
        bool ok = false, done = false;
        for (int i = 0; i < 20 * 30 && !done; ++i) {
            sim.tick();
            path.push_back(pos(sim, car));
            done = finished(sim, car, ok);
        }
        CHECK(done);
        CHECK(ok);
        CHECK(tier(sim, car) == LodTier::Coarse);
        CHECK(distance_xy(pos(sim, car), {900, 0, 0}) < 200); // its lane is 150 off the middle
        return path;
    };
    const auto p1 = far(), p2 = far();
    CHECK(a.seconds > 0);
    REQUIRE(p1.size() == p2.size());
    for (std::size_t i = 0; i < p1.size(); ++i) {
        CHECK(p1[i].x == p2[i].x);
        CHECK(p1[i].y == p2[i].y);
    }
}

TEST_CASE("lod: a person far away walks to the same place in the same time") {
    const auto walk = [&](bool lod) {
        Simulation sim(street_map(), lod_setup(lod));
        spawn(sim, ObjectKind::Person, "watcher.e4p", {-1800, 120, 0}, PlayerId{1});
        const ObjectId p = spawn(sim, ObjectKind::Person, "civil.e4p", {1000, 500, 0});
        sim.tick();
        sim.submit(cmd::MoveTo{p, {1000, 1300, 0}});
        float seconds = -1;
        bool ok = false;
        for (int i = 0; i < 20 * 30; ++i) {
            sim.tick();
            if (finished(sim, p, ok)) {
                seconds = static_cast<float>(i + 1) * sim.dt();
                break;
            }
        }
        CHECK(ok);
        if (lod) {
            CHECK(tier(sim, p) == LodTier::Coarse);
        }
        return std::pair{seconds, pos(sim, p)};
    };
    const auto exact = walk(false), lod = walk(true);
    CHECK(lod.first == doctest::Approx(exact.first).epsilon(0.1));
    CHECK(distance_xy(lod.second, exact.second) < 60);
}

TEST_CASE("lod: an injured person far away loses life at the same rate") {
    const auto life_after = [&](bool lod, float seconds) {
        Simulation sim(street_map(), lod_setup(lod));
        spawn(sim, ObjectKind::Person, "watcher.e4p", {-1800, 120, 0}, PlayerId{1});
        const ObjectId p = spawn(sim, ObjectKind::Person, "civil.e4p", {1500, 500, 0});
        sim.tick();
        sim.execute(cmd::InjurePerson{p, InjuryReason::Shot});
        for (int i = 0; i < static_cast<int>(seconds / sim.dt()); ++i) {
            sim.tick();
        }
        const PersonState* s = sim.persons().find(p);
        REQUIRE(s);
        if (lod) {
            CHECK(tier(sim, p) == LodTier::Coarse);
            CHECK(s->lod_period == 10);
        }
        return s->life;
    };
    const float exact = life_after(false, 20), lod = life_after(true, 20);
    CHECK(exact < 1000);
    CHECK(lod == doctest::Approx(exact).epsilon(0.02));
}

namespace {

// A house that can set its neighbour alight in the wind (the setup of test_fire's "detached house"
// test), a watcher where the caller says.
struct HouseWorld {
    Simulation sim;
    ObjectId a, b;
    static const model::FireMaterials& materials() {
        static const model::FireMaterials m = [] {
            model::FireMaterial house;
            house.name = "HouseVerySmall";
            house.ignition_heat = 10000;
            house.heat_output = 2000;
            house.burn_time = 100;
            house.growth_time = 15;
            house.cooling = 100;
            house.heat_resistance = 30;
            return model::FireMaterials{{house}};
        }();
        return m;
    }
    static SimSetup setup(bool lod) {
        SimSetup s = lod_setup(lod);
        s.fire.materials = &materials();
        model::FirePrototype p;
        model::FireChildSpec c;
        c.name = "FireObject";
        c.inner_radius = 196;
        c.outer_radius = 350;
        c.material = "HouseVerySmall";
        p.children.push_back(c);
        s.fire.prototypes["smallhouse.e4p"] = p;
        return s;
    }
    HouseWorld(bool lod, float watcher_x) : sim(setup(lod)) {
        spawn(sim, ObjectKind::Person, "watcher.e4p", {watcher_x, 120, 0}, PlayerId{1});
        a = spawn(sim, ObjectKind::House, "smallhouse.e4p", {1500, 0, 0});
        b = spawn(sim, ObjectKind::House, "smallhouse.e4p", {1875, 0, 0});
        sim.tick();
        sim.execute(cmd::SetWind{{1, 0, 0}, 5.0f}); // towards b
        sim.execute(cmd::Ignite{a, {}, 0});
        sim.execute(cmd::SetFireValue{a, {}, FireValue::HeatRelease, 10.0f});
    }
    float fuel(ObjectId id) const {
        std::vector<FireSystem::FireInfo> fires;
        sim.fire().write_object_fires(id, fires);
        REQUIRE_FALSE(fires.empty());
        return fires.front().fuel;
    }
};

} // namespace

TEST_CASE("lod: a fire far away burns down at the pace of one near") {
    const auto burn = [&](bool lod, float watcher_x) {
        HouseWorld w(lod, watcher_x);
        std::vector<float> fuel;
        for (int i = 0; i < 20 * 120; ++i) {
            w.sim.tick();
            if (i % 200 == 199) {
                fuel.push_back(w.fuel(w.a));
            }
        }
        if (lod && watcher_x < 0) {
            CHECK(w.sim.stats().lod.fire_tier_count[2] > 0); // it was a coarse fire
        }
        return fuel;
    };
    const auto near = burn(true, 1500), far = burn(true, -1800), off = burn(false, -1800);
    REQUIRE(near.size() == far.size());
    CHECK(near.back() < 0.9f); // it did burn
    for (std::size_t i = 0; i < near.size(); ++i) {
        // The far fire steps every 10 ticks with a step that long: the same burn down.
        CHECK(far[i] == doctest::Approx(near[i]).epsilon(0.05).scale(1.0));
        CHECK(off[i] == doctest::Approx(near[i]).epsilon(0.001).scale(1.0));
    }
}

TEST_CASE("lod: a far fire sets its neighbour alight about when a near one does") {
    const auto ignition_time = [&](bool lod, float watcher_x) {
        HouseWorld w(lod, watcher_x);
        for (int i = 0; i < 20 * 300; ++i) {
            w.sim.tick();
            if (w.sim.fire().is_burning(w.b)) {
                return static_cast<float>(i) * w.sim.dt();
            }
        }
        return -1.0f;
    };
    const float near = ignition_time(true, 1500), far = ignition_time(true, -1800);
    REQUIRE(near > 0);
    REQUIRE(far > 0);
    // The far one passes its heat on once a second instead of four times a second, with what it last
    // sent kept between: about as fast.
    CHECK(far == doctest::Approx(near).epsilon(0.25).scale(1.0));
}

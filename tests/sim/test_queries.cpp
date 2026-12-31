// Spatial and route queries (oe/sim/spatial_index.hpp, oe/sim/queries.hpp): every query
// against a brute-force reference over the world, while objects move, hide, come and go.
#include "sim_test_maps.hpp"

#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, const char* name, Vec3 at,
               PlayerId owner = kNoPlayer) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, name, at, 0, owner});
    return id;
}

std::uint32_t bit_of(ObjectKind kind) {
    switch (kind) {
    case ObjectKind::Person:
        return kQueryPersons;
    case ObjectKind::Vehicle:
        return kQueryVehicles;
    case ObjectKind::House:
    case ObjectKind::OpenHouse:
        return kQueryHouses;
    case ObjectKind::Object:
        break;
    }
    return kQueryObjects;
}

bool matches(const World& w, std::uint32_t s, const QueryFilter& f) {
    return (f.kinds & bit_of(w.kind(s))) != 0 &&
           ((f.kinds & kQueryHidden) != 0 || (w.flags(s) & kHidden) == 0) &&
           (f.owner < 0 || w.owner(s).value == static_cast<std::uint32_t>(f.owner)) &&
           !(f.exclude && w.id(s) == f.exclude) && (!f.movers_only || w.mover_index(s) != World::kNoSlot);
}

float flat_distance_sq(const World& w, std::uint32_t s, Vec3 p) {
    const float dx = w.position(s).x - p.x, dy = w.position(s).y - p.y;
    return dx * dx + dy * dy;
}

std::vector<std::uint32_t> ids(const std::vector<QueryHit>& hits) {
    std::vector<std::uint32_t> out;
    for (const QueryHit& h : hits) {
        out.push_back(h.id.value);
    }
    return out;
}

template <class Keep>
std::vector<std::uint32_t> brute(const World& w, Vec3 from, const QueryFilter& f, Keep&& keep) {
    std::vector<QueryHit> hits;
    for (std::uint32_t s = 0; s < w.size(); ++s) {
        const float d = flat_distance_sq(w, s, from);
        if (matches(w, s, f) && keep(s, d)) {
            hits.push_back({d, w.id(s)});
        }
    }
    std::sort(hits.begin(), hits.end(), [](const QueryHit& a, const QueryHit& b) {
        return a.distance_sq < b.distance_sq || (a.distance_sq == b.distance_sq && a.id.value < b.id.value);
    });
    return ids(hits);
}

// The same numbers on every standard library.
struct Random {
    std::mt19937 engine{1234};
    float operator()(float low, float high) {
        return low + (high - low) * (static_cast<float>(engine() % 100000) / 100000.0f);
    }
    std::uint32_t below(std::uint32_t n) { return static_cast<std::uint32_t>(engine() % n); }
    Vec3 point(float half) {
        const float x = (*this)(-half, half), y = (*this)(-half, half);
        return {x, y, 0};
    }
};

ObjectId spawn_random(Simulation& sim, Random& random) {
    constexpr ObjectKind kKinds[] = {ObjectKind::Person, ObjectKind::Vehicle, ObjectKind::House,
                                     ObjectKind::OpenHouse, ObjectKind::Object};
    const ObjectKind kind = kKinds[random.below(5)];
    // Most on the map, a few far off it.
    const Vec3 at = random.point(random.below(20) == 0 ? 60000.0f : 2000.0f);
    return spawn(sim, kind, "x.e4p", "x", at, PlayerId{random.below(3)});
}

QueryFilter random_filter(const Simulation& sim, Random& random) {
    QueryFilter f;
    f.kinds = random.below(32);
    f.owner = static_cast<std::int32_t>(random.below(5)) - 2;
    f.owner = f.owner < -1 ? -1 : f.owner;
    if (random.below(3) == 0 && sim.world().size() > 0) {
        f.exclude = sim.world().id(random.below(static_cast<std::uint32_t>(sim.world().size())));
    }
    f.movers_only = random.below(8) == 0;
    return f;
}

void check_queries(const Simulation& sim, Random& random) {
    const World& w = sim.world();
    const QueryFilter f = random_filter(sim, random);
    const Vec3 at = random.point(2500);
    const float radius = random.below(10) == 0 ? 1e6f : random(0, 1500);
    const float r2 = radius * radius;
    std::vector<QueryHit> out;
    const auto within = [&](std::uint32_t, float d) { return d <= r2; };

    query_radius(w, at, radius, f, out);
    const auto expected = brute(w, at, f, within);
    CHECK(ids(out) == expected);
    CHECK(query_count(w, at, radius, f) == expected.size());

    const std::size_t count = random.below(2) == 0 ? 1 : 1 + random.below(10);
    query_nearest(w, at, radius, f, count, out);
    auto nearest = expected;
    nearest.resize(std::min(nearest.size(), count));
    CHECK(ids(out) == nearest);

    const Vec3 a = random.point(2500), b = random.point(2500);
    query_box(w, a, b, f, out);
    const Vec3 centre{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, 0};
    CHECK(ids(out) == brute(w, centre, f, [&](std::uint32_t s, float) {
              const Vec3 p = w.position(s);
              return p.x >= std::min(a.x, b.x) && p.x <= std::max(a.x, b.x) && p.y >= std::min(a.y, b.y) &&
                     p.y <= std::max(a.y, b.y);
          }));
}

model::MapEntity area(const char* name, std::vector<Vec3> points) {
    model::MapEntity e;
    e.kind = model::MapEntityKind::VirtualObject;
    e.name = name;
    e.area = model::MapPolygon{std::move(points), {}, {}};
    return e;
}

// Water across the middle of a flat map without streets: nothing on the ground gets over.
model::Map split_map() {
    model::Map map = test::flat_map();
    test::set_area(map, 0, 120, 255, 135, 253); // y from -128 to +128
    return map;
}

} // namespace

TEST_CASE("sim queries: the index matches the world as objects move, hide, come and go") {
    Simulation sim(SimSetup{});
    Random random;
    std::vector<ObjectId> all;
    for (int i = 0; i < 500; ++i) {
        all.push_back(spawn_random(sim, random));
    }
    REQUIRE(sim.world().spatial().size() == sim.world().size());
    for (int step = 0; step < 300; ++step) {
        CAPTURE(step);
        for (int i = 0; i < 5; ++i) {
            const auto pick = random.below(static_cast<std::uint32_t>(all.size()));
            const ObjectId id = all[pick];
            switch (random.below(5)) {
            case 0:
                sim.execute(cmd::SetPosition{id, random.point(2000)});
                break;
            case 1:
                sim.execute(cmd::SetHidden{id, random.below(2) == 0});
                break;
            case 2:
                sim.execute(cmd::Remove{id});
                all[pick] = spawn_random(sim, random);
                break;
            case 3:
                all.push_back(spawn_random(sim, random));
                break;
            default:
                sim.submit(cmd::MoveTo{id, random.point(2000)});
                break;
            }
        }
        sim.tick(); // movers drive and walk
        REQUIRE(sim.world().spatial().size() == sim.world().size());
        check_queries(sim, random);
    }
    // Another cell size changes nothing.
    sim.set_spatial_cell_size(300);
    CHECK(sim.world().spatial().cell_size() == 300);
    for (int i = 0; i < 50; ++i) {
        check_queries(sim, random);
    }
}

TEST_CASE("sim queries: hidden and excluded objects, and numbers that are none") {
    Simulation sim(SimSetup{});
    const ObjectId a = spawn(sim, ObjectKind::Vehicle, "a.e4p", "a", {0, 0, 0}, PlayerId{1});
    const ObjectId b = spawn(sim, ObjectKind::Person, "b.e4p", "b", {100, 0, 0});
    sim.execute(cmd::SetHidden{b, true});
    std::vector<QueryHit> out;
    QueryFilter f;
    query_radius(sim.world(), {0, 0, 0}, 500, f, out);
    CHECK(ids(out) == std::vector<std::uint32_t>{a.value});
    f.kinds = kQueryAllKinds | kQueryHidden;
    query_radius(sim.world(), {0, 0, 0}, 500, f, out);
    CHECK(ids(out) == std::vector<std::uint32_t>{a.value, b.value});
    f.exclude = a;
    query_nearest(sim.world(), {0, 0, 0}, 500, f, 1, out);
    CHECK(ids(out) == std::vector<std::uint32_t>{b.value});
    f = {};
    f.owner = 0;
    CHECK(query_count(sim.world(), {0, 0, 0}, 500, f) == 0);
    f.owner = 1;
    CHECK(query_count(sim.world(), {0, 0, 0}, 500, f) == 1);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    f = {};
    CHECK(query_count(sim.world(), {0, 0, 0}, -1, f) == 0);
    CHECK(query_count(sim.world(), {0, 0, 0}, nan, f) == 0);
    CHECK(query_count(sim.world(), {nan, 0, 0}, 500, f) == 0);
    CHECK(query_count(sim.world(), {0, 0, 0}, inf, f) == 1);
    query_nearest(sim.world(), {nan, nan, 0}, 500, f, 1, out);
    CHECK(out.empty());
    query_nearest(sim.world(), {1e30f, 0, 0}, inf, f, 1, out);
    CHECK(out.size() == 1);
    // An object put nowhere is kept, and found again once it is back.
    sim.execute(cmd::SetPosition{a, {1e30f, -1e30f, 0}});
    CHECK(query_count(sim.world(), {0, 0, 0}, 500, f) == 0);
    sim.execute(cmd::SetPosition{a, {0, 0, 0}});
    CHECK(query_count(sim.world(), {0, 0, 0}, 500, f) == 1);
}

TEST_CASE("sim queries: virtual objects") {
    auto map = test::flat_map();
    map.entities.push_back(area("zone", {{-600, -600, 0}, {0, -600, 0}, {0, 0, 0}, {-600, 0, 0}}));
    map.entities.push_back(area("Zone", {{-200, -200, 0}, {700, -200, 0}, {700, 700, 0}}));
    map.entities.push_back(area("elsewhere", {{1200, 1200, 0}, {1600, 1200, 0}, {1600, 1600, 0}}));
    Simulation sim(map, SimSetup{});
    Random random;
    for (int i = 0; i < 300; ++i) {
        const ObjectId id = spawn_random(sim, random);
        if (random.below(10) == 0) {
            sim.execute(cmd::SetHidden{id, true});
        }
    }
    std::vector<QueryHit> out;
    for (const char* name : {"zone", "elsewhere", "nowhere"}) {
        CAPTURE(name);
        sim.query_virtual_objects(name, std::nullopt, QueryFilter{}, out);
        auto found = ids(out);
        std::sort(found.begin(), found.end());
        std::vector<std::uint32_t> expected;
        for (std::uint32_t s = 0; s < sim.world().size(); ++s) {
            if (sim.colliding_with_virtual_object(sim.world().id(s), name)) {
                expected.push_back(sim.world().id(s).value);
            }
        }
        std::sort(expected.begin(), expected.end());
        CHECK(found == expected);
    }
    // One area by its index is part of what its name gives.
    QueryFilter f;
    f.kinds = kQueryVehicles;
    std::vector<QueryHit> one;
    sim.query_virtual_objects({}, std::size_t{0}, f, one);
    sim.query_virtual_objects("zone", std::nullopt, f, out);
    CHECK(one.size() <= out.size());
    sim.query_virtual_objects({}, std::size_t{99}, f, one);
    CHECK(one.empty());
}

TEST_CASE("sim queries: line of sight") {
    World w;
    const auto put = [&](ObjectKind kind, Vec3 at, float across, float height) {
        World::ObjectSpec spec;
        spec.kind = kind;
        spec.position = at;
        spec.radius_xy = across;
        spec.radius = std::sqrt(across * across + height * height / 4);
        return w.create(spec);
    };
    CHECK(line_of_sight(w, {-1000, 0, 0}, {1000, 0, 0}));
    const ObjectId house = put(ObjectKind::House, {0, 0, 0}, 300, 500);
    CHECK_FALSE(line_of_sight(w, {-1000, 0, 0}, {1000, 0, 0}));
    CHECK_FALSE(line_of_sight(w, {1000, 0, 0}, {-1000, 0, 0}));
    CHECK(line_of_sight(w, {-1000, 400, 0}, {1000, 400, 0})); // past it
    CHECK(line_of_sight(w, {-1000, 0, 0}, {0, 0, 0}));        // to it
    CHECK(line_of_sight(w, {-1000, 0, 900}, {1000, 0, 900})); // over it
    CHECK(line_of_sight(w, {-1000, 0, 0}, {-600, 0, 0}));     // before it
    w.set_flags(w.slot(house), kHidden);
    CHECK(line_of_sight(w, {-1000, 0, 0}, {1000, 0, 0}));
    w.remove(house);
    put(ObjectKind::Object, {0, 0, 0}, 30, 500); // a post
    put(ObjectKind::Vehicle, {200, 0, 0}, 300, 500);
    put(ObjectKind::Object, {400, 0, 0}, 300, 50); // a kerb
    CHECK(line_of_sight(w, {-1000, 0, 0}, {1000, 0, 0}));
    put(ObjectKind::Object, {600, 0, 0}, 100, 300); // a wall
    CHECK_FALSE(line_of_sight(w, {-1000, 0, 0}, {1000, 0, 0}));
}

TEST_CASE("sim queries: driving distance and time on a road graph") {
    const auto map = test::cross_map();
    Simulation sim(map, SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", {-1200, 0, 0});
    const ObjectId man = spawn(sim, ObjectKind::Person, "p.e4p", "man", {-1200, 200, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "c.e4p", "crate", {0, 500, 0});
    // Round the corner: along the streets, so longer than straight.
    const Vec3 to{0, 1200, 0};
    const float driven = sim.driving_distance(car, to);
    CHECK(driven > distance_xy({-1200, 0, 0}, to));
    CHECK(driven < 3200);
    CHECK(sim.driving_distance(car, to) == driven); // remembered
    const Mover* m = sim.world().mover(car);
    REQUIRE(m);
    CHECK(sim.driving_time(car, to) == doctest::Approx(driven / m->params.max_speed));
    CHECK(sim.driving_distance(man, to) >= distance_xy({-1200, 200, 0}, to) - 1);
    // Another place for the unit is another answer, also within a tick.
    sim.execute(cmd::SetPosition{car, {0, 600, 0}});
    CHECK(sim.driving_distance(car, to) < driven);
    CHECK(sim.driving_distance(crate, to) < 0);
    CHECK(sim.driving_time(crate, to) < 0);
    CHECK(sim.driving_distance(ObjectId{9999}, to) < 0);
    CHECK(sim.driving_distance(car, {std::numeric_limits<float>::quiet_NaN(), 0, 0}) < 0);
    // Queries are reads: nothing has moved or got an order.
    sim.tick();
    CHECK(sim.world().position(sim.world().slot(car)).y == doctest::Approx(600));
}

TEST_CASE("sim queries: the nearest by road may not be the nearest in a straight line") {
    const auto map = split_map();
    Simulation sim(map, SimSetup{});
    const ObjectId over = spawn(sim, ObjectKind::Vehicle, "car.e4p", "over", {0, -300, 0}, PlayerId{1});
    const ObjectId far = spawn(sim, ObjectKind::Vehicle, "car.e4p", "far", {0, 1500, 0}, PlayerId{2});
    spawn(sim, ObjectKind::Object, "c.e4p", "crate", {0, 320, 0});
    const Vec3 to{0, 300, 0};
    CHECK(sim.driving_distance(over, to) < 0);
    CHECK(sim.driving_distance(far, to) > 0);
    QueryFilter f;
    CHECK(sim.nearest_by_road(to, f, 8) == far);
    CHECK(sim.nearest_by_road(to, f, 1) == kNoObject); // only the one across the water
    f.owner = 1;
    CHECK(sim.nearest_by_road(to, f, 8) == kNoObject);
    f.owner = -1;
    f.kinds = kQueryPersons;
    CHECK(sim.nearest_by_road(to, f, 8) == kNoObject);
}

TEST_CASE("sim queries: turning a car can put a nearby target within reversing reach") {
    Simulation sim(test::cross_map(), {});
    const Vec3 from{-700, 0, 0}, to{0, 700, 0};
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", "car", from);
    const float forward = sim.driving_distance(car, to);
    CHECK(forward > distance_xy(from, to) + 100);
    sim.execute(cmd::SetHeading{car, kPi});
    CHECK(sim.driving_distance(car, to) == doctest::Approx(distance_xy(from, to)));
    sim.execute(cmd::SetHeading{car, 0});
    CHECK(sim.driving_distance(car, to) == forward);
}

TEST_CASE("sim queries: a newly created unit enters spatial searches on placement") {
    Simulation sim(SimSetup{});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "offmap", {}, 0, kNoPlayer, true});
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryHidden;
    CHECK(query_count(sim.world(), {}, 200, filter) == 0);
    sim.execute(cmd::SetPosition{id, {100, 0, 0}});
    CHECK(query_count(sim.world(), {}, 200, filter) == 1);
}

TEST_CASE("Exact names preserve slot order across duplicate names and swap removals") {
    World world;
    World::ObjectSpec spec;
    auto add = [&](const char* name) {
        spec.name = name;
        return world.create(spec);
    };
    const auto empty = add("");
    const auto first = add("Unit");
    const auto other = add("Unit_2");
    const auto second = add("UNIT");
    const auto third = add("unit");
    CHECK(world.find_by_name("uNit") == first);
    CHECK(world.find_by_name("") == empty);
    CHECK(world.named_slots("uni").empty());
    REQUIRE(world.remove(empty));
    CHECK(world.named_slots("").empty());
    CHECK(world.find_by_name("unit") == third);
    REQUIRE(world.remove(third));
    CHECK(world.find_by_name("unit") == second);
    REQUIRE(world.remove(other));
    const auto matches = world.named_slots("Unit");
    REQUIRE(matches.size() == 2);
    CHECK(world.id(matches[0]) == second);
    CHECK(world.id(matches[1]) == first);
    REQUIRE(world.remove(first));
    REQUIRE(world.remove(second));
    CHECK(world.named_slots("unit").empty());
}

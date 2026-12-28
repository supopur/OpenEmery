// Vehicle bodies (vehicle_body.cpp, docs/sim.md "Vehicle bodies"): refusals, launching, the hand
// over to rigid bodies, pile-ups, walls, settling and letting go.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

constexpr float kHalfTurn = std::numbers::pi_v<float>;

SimSetup body_setup() {
    SimSetup s;
    s.vehicle_sizes["car.e4p"] = {180, 83};
    return s;
}

ObjectId spawn_car(Simulation& sim, Vec3 at, float heading) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", at, heading, kNoPlayer});
    return id;
}

ObjectId spawn_person(Simulation& sim, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "", at, 0, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

float ground_distance(Vec3 a, Vec3 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

// One tick; what it reported of vehicles and refusals.
struct Seen {
    std::vector<event::VehicleImpact> impacts;
    std::vector<event::VehicleAtRest> rests;
    int rejected = 0;
    bool dent = false; // dent each blow as it is reported
    void tick(Simulation& sim) {
        sim.tick();
        std::vector<event::VehicleImpact> now;
        for (const Event& e : sim.events()) {
            if (const auto* hit = std::get_if<event::VehicleImpact>(&e)) {
                now.push_back(*hit);
            } else if (const auto* rest = std::get_if<event::VehicleAtRest>(&e)) {
                rests.push_back(*rest);
            } else if (std::holds_alternative<event::CommandRejected>(e)) {
                ++rejected;
            }
        }
        for (const auto& hit : now) {
            impacts.push_back(hit);
            if (dent) {
                sim.execute(cmd::DentVehicle{hit.vehicle, hit.point, hit.direction, 20});
            }
        }
    }
    void run(Simulation& sim, float seconds) {
        const auto n = static_cast<int>(std::lround(seconds / sim.dt()));
        for (int i = 0; i < n; ++i) {
            tick(sim);
        }
    }
    bool struck(ObjectId id) const {
        return std::ranges::any_of(impacts, [&](const auto& i) { return i.vehicle == id; });
    }
    bool settled(ObjectId id) const {
        return std::ranges::any_of(rests, [&](const auto& r) { return r.vehicle == id && r.settled; });
    }
};

struct HeadOn {
    Simulation sim{body_setup()};
    ObjectId a, b;
    explicit HeadOn(float speed) {
        a = spawn_car(sim, {-1000, 0, 0}, 0);
        b = spawn_car(sim, {1000, 0, 0}, kHalfTurn);
        sim.execute(cmd::LaunchVehicle{a, speed});
        sim.execute(cmd::LaunchVehicle{b, speed});
    }
};

// How far a standing car gets when another drives into its side, with these tyres.
float shoved(float along, float across) {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-1200, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, kHalfTurn / 2);
    sim.execute(cmd::SetVehicleGrip{a, along, across});
    sim.execute(cmd::SetVehicleGrip{b, along, across});
    sim.execute(cmd::LaunchVehicle{a, 868});
    Seen seen;
    seen.run(sim, 20);
    CHECK(seen.struck(b));
    return ground_distance(pos(sim, b), {0, 0, 0});
}

} // namespace

TEST_CASE("vehicle body: commands that cannot be done are refused") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {0, 0, 0}, 0);
    const ObjectId hidden = spawn_car(sim, {0, 600, 0}, 0);
    const ObjectId person = spawn_person(sim, {0, -600, 0});
    sim.execute(cmd::SetHidden{hidden, true});
    Seen seen;
    seen.tick(sim);
    const auto refused = [&](const Command& command) {
        const int before = seen.rejected;
        sim.execute(command);
        seen.tick(sim);
        return seen.rejected == before + 1;
    };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(refused(cmd::LaunchVehicle{ObjectId{9999}, 500}));
    CHECK(refused(cmd::LaunchVehicle{person, 500}));
    CHECK(refused(cmd::LaunchVehicle{hidden, 500}));
    CHECK(refused(cmd::LaunchVehicle{a, -1}));
    CHECK(refused(cmd::LaunchVehicle{a, 100000}));
    CHECK(refused(cmd::LaunchVehicle{a, nan}));
    CHECK(refused(cmd::SetVehicleBody{a, nan}));
    CHECK(refused(cmd::SetVehicleGrip{a, -1, 100}));
    CHECK(refused(cmd::ReleaseVehicleBody{a})); // it has none
    CHECK_FALSE(sim.has_vehicle_body(a));

    sim.submit(CommandMessage{PlayerId{1}, cmd::LaunchVehicle{a, 500}}); // not a player's order
    seen.tick(sim);
    CHECK_FALSE(sim.has_vehicle_body(a));
}

TEST_CASE("vehicle body: a registered body has the size asked for and ordinary orders") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {0, 0, 0}, 0);
    CHECK(sim.vehicle_size(a).x == doctest::Approx(180));
    CHECK(sim.vehicle_size(a).y == doctest::Approx(83));
    CHECK(sim.vehicle_size(a).z == doctest::Approx(62));
    sim.execute(cmd::SetVehicleBody{a, 200, 0, 100});
    CHECK(sim.has_vehicle_body(a));
    CHECK_FALSE(sim.vehicle_body_moving(a));
    CHECK(sim.vehicle_size(a).x == doctest::Approx(200));
    CHECK(sim.vehicle_size(a).y == doctest::Approx(83));
    CHECK(sim.vehicle_size(a).z == doctest::Approx(100));
    sim.execute(cmd::ReleaseVehicleBody{a});
    CHECK_FALSE(sim.has_vehicle_body(a));
}

TEST_CASE("vehicle body: two launched cars meet, are reported and settle") {
    HeadOn scene(1400);
    Simulation& sim = scene.sim;
    CHECK(sim.vehicle_body_moving(scene.a));
    Seen seen;
    bool passed = false;
    for (int i = 0; i < static_cast<int>(20 / sim.dt()); ++i) {
        seen.tick(sim);
        passed = passed || pos(sim, scene.a).x >= pos(sim, scene.b).x;
    }
    CHECK_FALSE(passed);
    CHECK(seen.struck(scene.a));
    CHECK(seen.struck(scene.b));
    for (const auto& hit : seen.impacts) {
        CHECK(hit.delta_v >= 60);
        CHECK(hit.delta_v < 3500);
        CHECK(std::abs(hit.point.x) < 200);
    }
    REQUIRE(seen.rests.size() == 2);
    CHECK(seen.settled(scene.a));
    CHECK(seen.settled(scene.b));
    CHECK_FALSE(sim.has_vehicle_body(scene.a));
    CHECK(sim.world().mover(scene.a)->speed == 0);
    CHECK(sim.physics().body_count() == 1); // the ground
    const Vec3 at = pos(sim, scene.a);
    seen.run(sim, 1);
    CHECK(pos(sim, scene.a) == at);
}

TEST_CASE("vehicle body: a car struck from the side is pushed sideways") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-1200, 50, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, kHalfTurn / 2);
    sim.execute(cmd::SetVehicleBody{b});
    sim.execute(cmd::LaunchVehicle{a, 1400});
    Seen seen;
    seen.run(sim, 20);
    CHECK(seen.struck(a));
    CHECK(seen.struck(b));
    const float turned = std::abs(sim.world().mover(b)->heading - kHalfTurn / 2);
    CHECK((pos(sim, b).x > 50 || turned > 0.2f));
}

TEST_CASE("vehicle body: ends that give way let the cars come closer, and still meet") {
    const auto apart = [](float give) {
        Simulation sim{body_setup()};
        const ObjectId a = spawn_car(sim, {-900, 10, 0}, 0);
        const ObjectId b = spawn_car(sim, {900, -10, 0}, kHalfTurn);
        for (const ObjectId id : {a, b}) {
            cmd::SetVehicleBody body{id};
            body.crumple_ends = give;
            sim.execute(body);
            sim.execute(cmd::LaunchVehicle{id, 868});
        }
        Seen seen;
        seen.run(sim, 20);
        CHECK(seen.struck(a));
        CHECK(seen.struck(b));
        return pos(sim, b).x - pos(sim, a).x;
    };
    const float stiff = apart(0), soft = apart(31);
    MESSAGE("apart: stiff " << stiff << ", soft " << soft);
    CHECK(soft < stiff - 40);
    CHECK(soft > 0);
}

TEST_CASE("vehicle body: tyres stop a struck car much sooner than none") {
    const float with = shoved(640, 1000);
    const float without = shoved(0, 0);
    MESSAGE("with grip " << with << ", without " << without);
    CHECK(with > 40);
    CHECK(with < without * 0.6f);
}

TEST_CASE("vehicle body: a launched car shoves a parked one nobody registered") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-600, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, 0);
    sim.execute(cmd::LaunchVehicle{a, 868});
    CHECK_FALSE(sim.has_vehicle_body(b));
    Seen seen;
    seen.run(sim, 20);
    CHECK(seen.struck(a));
    CHECK(seen.struck(b));
    CHECK(seen.settled(b));
    CHECK(pos(sim, b).x > 40);
    CHECK(pos(sim, a).x < pos(sim, b).x); // not through it
    CHECK_FALSE(sim.has_vehicle_body(b));
}

TEST_CASE("vehicle body: driving traffic is struck and loses its orders") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-600, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, 0);
    sim.execute(cmd::MoveTo{b, {1800, 0, 0}});
    sim.execute(cmd::LaunchVehicle{a, 1400});
    Seen seen;
    seen.run(sim, 20);
    REQUIRE(seen.struck(a));
    REQUIRE(seen.struck(b));
    CHECK(std::ranges::all_of(seen.impacts, [&](const auto& i) { return i.driving == (i.vehicle == b); }));
    CHECK(std::ranges::any_of(seen.rests, [&](const auto& r) { return r.vehicle == b && r.settled && r.driving; }));
    CHECK(sim.world().mover(b)->actions.empty());
    CHECK(pos(sim, a).x < pos(sim, b).x);
    CHECK(pos(sim, b).x < 1700); // it did not drive on
}

TEST_CASE("vehicle body: traffic met gently drives on") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-200, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, 0);
    sim.execute(cmd::MoveTo{b, {1800, 0, 0}});
    sim.execute(cmd::LaunchVehicle{a, 60});
    Seen seen;
    seen.run(sim, 3);
    CHECK_FALSE(sim.has_vehicle_body(b));
    CHECK(seen.impacts.empty());
    CHECK_FALSE(sim.world().mover(b)->actions.empty());
}

TEST_CASE("vehicle body: a struck car gives way where it is struck") {
    const auto apart = [](float give) {
        Simulation sim{body_setup()};
        const ObjectId a = spawn_car(sim, {-600, 0, 0}, 0);
        const ObjectId b = spawn_car(sim, {0, 0, 0}, 0);
        cmd::SetVehicleBody size{a};
        size.crumple_ends = give;
        sim.execute(size);
        sim.execute(cmd::LaunchVehicle{a, 1400});
        Seen seen;
        float nearest = 1e9f;
        for (int i = 0; i < 40; ++i) {
            seen.tick(sim);
            nearest = std::min(nearest, ground_distance(pos(sim, a), pos(sim, b)));
        }
        CHECK(seen.struck(b));
        return nearest;
    };
    // Both ends give way, not only that of the launched car.
    CHECK(apart(40) < apart(0) - 60);
}

namespace {
// A street that climbs to a bridge 300 units above flat ground, along X.
model::Map bridge_map() {
    model::Map map = test::flat_map();
    test::add_street(map, {{-1900, 0, 0}, {-1100, 0, 300}, {1100, 0, 300}, {1900, 0, 0}}, 150, "bridge");
    return map;
}
} // namespace

TEST_CASE("vehicle body: cars slide on a bridge deck, not through it") {
    Simulation sim{bridge_map(), body_setup()};
    REQUIRE(sim.ground_height(0, 0) == doctest::Approx(300));
    const ObjectId a = spawn_car(sim, {-900, 0, 300}, 0);
    const ObjectId b = spawn_car(sim, {-200, 20, 300}, 0);
    sim.execute(cmd::LaunchVehicle{a, 1200});
    Seen seen;
    float lowest = 1e9f;
    for (int i = 0; i < 200; ++i) {
        seen.tick(sim);
        lowest = std::min({lowest, pos(sim, a).z, pos(sim, b).z});
    }
    CHECK(seen.struck(b));
    CHECK(seen.settled(a));
    CHECK(seen.settled(b));
    CHECK(lowest > 290);
}

TEST_CASE("vehicle body: a crash under a bridge stays under it") {
    Simulation sim{bridge_map(), body_setup()};
    const ObjectId a = spawn_car(sim, {0, -700, 0}, kHalfTurn / 2);
    const ObjectId b = spawn_car(sim, {0, 20, 0}, kHalfTurn / 2);
    sim.execute(cmd::SetPosition{b, {0, 20, 0}});
    REQUIRE(pos(sim, b).z < 10);
    sim.execute(cmd::LaunchVehicle{a, 1200});
    Seen seen;
    float highest = 0;
    for (int i = 0; i < 200; ++i) {
        seen.tick(sim);
        highest = std::max({highest, pos(sim, a).z, pos(sim, b).z});
    }
    CHECK(seen.struck(b));
    CHECK(highest < 60);
}

TEST_CASE("vehicle body: a bridge deck is as high as the traffic's path on it") {
    model::Map map = bridge_map();
    auto& path = map.entities.emplace_back();
    path.kind = model::MapEntityKind::Path;
    path.name = "over";
    path.points = {{-1000, 0, 318}, {1000, 0, 318}};
    Simulation sim{map, body_setup()};
    const ObjectId a = spawn_car(sim, {-700, 0, 318}, 0);
    const ObjectId b = spawn_car(sim, {-100, 0, 318}, 0);
    sim.execute(cmd::LaunchVehicle{a, 1000});
    Seen seen;
    seen.run(sim, 10);
    CHECK(seen.struck(b));
    CHECK(pos(sim, a).z == doctest::Approx(318).epsilon(0.02));
    CHECK(pos(sim, b).z == doctest::Approx(318).epsilon(0.02));
}

TEST_CASE("vehicle body: a car slides off the end of a bridge onto the bank") {
    model::Map map = test::flat_map();
    for (std::size_t row = 0; row < 65; ++row) { // a ditch with steep banks, -400 to 400
        for (std::size_t col = 26; col <= 38; ++col) {
            map.terrain.heights[row * 65 + col] = -300;
        }
    }
    SUBCASE("one street") { test::add_street(map, {{-1900, 0, 0}, {1900, 0, 0}}, 150, "bridge"); }
    SUBCASE("a hole in the streets over the bank") {
        test::add_street(map, {{-1900, 0, 0}, {330, 0, 0}}, 150, "bridge");
        test::add_street(map, {{520, 0, 0}, {1900, 0, 0}}, 150, "bank");
    }
    Simulation sim{map, body_setup()};
    const ObjectId a = spawn_car(sim, {-1300, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {-900, 0, 0}, 0);
    sim.execute(cmd::SetVehicleGrip{b, 0, 0});
    sim.execute(cmd::LaunchVehicle{a, 2400});
    Seen seen;
    float lowest = 0, furthest = -1e9f;
    for (int i = 0; i < 120; ++i) {
        seen.tick(sim);
        const Vec3 at = pos(sim, b);
        lowest = std::min(lowest, at.z);
        furthest = std::max(furthest, at.x);
        if (furthest > 700) {
            break;
        }
    }
    CHECK(seen.struck(b));
    CHECK(furthest > 700); // over the ditch and past both banks
    CHECK(lowest > -20);
}

TEST_CASE("vehicle body: a bridge has a rail") {
    Simulation sim{bridge_map(), body_setup()};
    const ObjectId a = spawn_car(sim, {0, -110, 300}, kHalfTurn / 2);
    const ObjectId b = spawn_car(sim, {0, 60, 300}, 0);
    sim.execute(cmd::SetVehicleGrip{b, 0, 0}); // nothing but the rail stops it
    sim.execute(cmd::LaunchVehicle{a, 1400});
    Seen seen;
    float lowest = 1e9f;
    for (int i = 0; i < 260; ++i) {
        seen.tick(sim);
        lowest = std::min(lowest, pos(sim, b).z);
    }
    CHECK(seen.struck(b));
    CHECK(lowest > 280);
}

TEST_CASE("vehicle body: a second crash hits a released wreck") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-600, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, 0);
    sim.execute(cmd::LaunchVehicle{a, 600});
    Seen first;
    first.run(sim, 20);
    REQUIRE(first.settled(b));
    REQUIRE_FALSE(sim.has_vehicle_body(b));
    const Vec3 wreck = pos(sim, b);

    const ObjectId c = spawn_car(sim, wreck + Vec3{0, -900, 0}, kHalfTurn / 2);
    sim.execute(cmd::LaunchVehicle{c, 1200});
    Seen second;
    second.run(sim, 20);
    CHECK(second.struck(c));
    CHECK(second.struck(b));
    CHECK(second.settled(b));
    CHECK(ground_distance(pos(sim, b), wreck) > 30);
    CHECK(sim.physics().body_count() == 1);
}

TEST_CASE("vehicle body: three cars pile up") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-900, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, 0, 0}, 0);
    const ObjectId c = spawn_car(sim, {320, 0, 0}, 0);
    sim.execute(cmd::SetVehicleBody{b});
    sim.execute(cmd::SetVehicleBody{c});
    sim.execute(cmd::LaunchVehicle{a, 1400});
    Seen seen;
    seen.run(sim, 20);
    for (const ObjectId id : {a, b, c}) {
        CHECK(seen.struck(id));
        CHECK_FALSE(sim.has_vehicle_body(id));
    }
    CHECK(seen.rests.size() == 3);
    CHECK(pos(sim, c).x > 330);
    CHECK(sim.physics().body_count() == 1);
}

TEST_CASE("vehicle body: a launched car hits a wall") {
    model::Map map = test::flat_map();
    model::MapObject wall;
    wall.kind = model::MapObjectKind::Object;
    wall.id = 1;
    wall.prototype = "wall.e4p";
    wall.position = {600, 0, 0};
    map.objects.push_back(wall);
    SimSetup setup = body_setup();
    setup.collision["wall.e4p"].push_back({model::CollisionShape::Type::Box, {0, 0, 80}, {20, 400, 80}, {}});
    Simulation sim{map, setup};
    const ObjectId a = spawn_car(sim, {-600, 0, 0}, 0);
    sim.execute(cmd::LaunchVehicle{a, 868});
    Seen seen;
    seen.run(sim, 20);
    REQUIRE_FALSE(seen.impacts.empty());
    CHECK(seen.impacts[0].vehicle == a);
    CHECK(seen.impacts[0].other == ObjectId{});
    CHECK(seen.impacts[0].direction.x < -0.9f);
    CHECK(seen.settled(a));
    CHECK(pos(sim, a).x < 500);
    CHECK(sim.physics().body_count() == 1); // the ground: the box of the wall is gone
}

TEST_CASE("vehicle body: a launch that meets nothing is let go after ten seconds") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {0, 0, 0}, 0);
    sim.execute(cmd::LaunchVehicle{a, 100});
    Seen seen;
    seen.run(sim, 1);
    sim.execute(cmd::MoveTo{a, {0, 900, 0}}); // orders are dropped
    seen.run(sim, 10);
    CHECK_FALSE(sim.has_vehicle_body(a));
    REQUIRE(seen.rests.size() == 1);
    CHECK_FALSE(seen.rests[0].settled);
    CHECK(seen.impacts.empty());
    CHECK(sim.world().mover(a)->speed == 0);
    CHECK(pos(sim, a).x == doctest::Approx(1000).epsilon(0.03));
    CHECK(pos(sim, a).y == doctest::Approx(0));
}

TEST_CASE("vehicle body: removal, hiding and a new prototype in a crash leave nothing behind") {
    for (const int how : {0, 1, 2}) {
        CAPTURE(how);
        HeadOn scene(1400);
        Simulation& sim = scene.sim;
        Seen seen;
        while (seen.impacts.empty()) {
            seen.tick(sim);
        }
        if (how == 0) {
            sim.execute(cmd::Remove{scene.b});
        } else if (how == 1) {
            sim.execute(cmd::SetHidden{scene.b, true});
        } else {
            sim.execute(cmd::ChangePrototype{scene.b, "other.e4p"});
        }
        seen.run(sim, 0.2f);
        if (how != 2) { // with a new prototype it stands there, solid, and is shoved again
            CHECK_FALSE(sim.has_vehicle_body(scene.b));
        }
        seen.run(sim, 15);
        CHECK_FALSE(sim.has_vehicle_body(scene.a));
        CHECK(sim.physics().body_count() == 1); // the ground
    }
}

TEST_CASE("vehicle body: the same crash twice ends in the same places") {
    HeadOn first(1400), second(1400);
    Seen a, b;
    a.run(first.sim, 15);
    b.run(second.sim, 15);
    CHECK(pos(first.sim, first.a) == pos(second.sim, second.a));
    CHECK(pos(first.sim, first.b) == pos(second.sim, second.b));
    CHECK(a.impacts.size() == b.impacts.size());
}

TEST_CASE("vehicle body: the reported point and direction dent the struck side") {
    // B drives north into A's right side, 27 units in front of A's middle.
    Simulation sim{body_setup()};
    const float speed = 868; // 50 km/h
    const ObjectId a = spawn_car(sim, {-27 - speed * 2, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {0, -(83.0f + 180) / 2 - speed * 2, 0}, kHalfTurn / 2);
    sim.execute(cmd::LaunchVehicle{a, speed});
    sim.execute(cmd::LaunchVehicle{b, speed});
    Seen seen;
    seen.dent = true;
    seen.run(sim, 20);
    REQUIRE(sim.dents(a));
    REQUIRE(sim.dents(b));
    const Dent side = sim.dents(a)->at(0), nose = sim.dents(b)->at(0);
    CHECK(side.point.y == doctest::Approx(-41.5));
    CHECK(side.direction.y > 0.9f);
    CHECK(side.point.x > 0);
    CHECK(side.point.x < 60);
    CHECK(nose.point.x == doctest::Approx(90));
    CHECK(nose.direction.x < -0.9f);
    CHECK(std::abs(nose.point.y) < 25);
}

TEST_CASE("vehicle body: a bump is not reported") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {-200, 0, 0}, 0);
    const ObjectId b = spawn_car(sim, {200, 0, 0}, kHalfTurn);
    sim.execute(cmd::LaunchVehicle{a, 40});
    sim.execute(cmd::LaunchVehicle{b, 40});
    Seen seen;
    seen.run(sim, 15);
    CHECK(pos(sim, b).x - pos(sim, a).x < 200); // they did meet
    CHECK(seen.impacts.empty());
}

TEST_CASE("vehicle body: the trapped go where the vehicle goes") {
    Simulation sim{body_setup()};
    const ObjectId a = spawn_car(sim, {0, 0, 0}, 0);
    const ObjectId person = spawn_person(sim, {0, 600, 0});
    sim.execute(cmd::SetEnclosedPerson{a, person});
    sim.execute(cmd::LaunchVehicle{a, 500});
    Seen seen;
    seen.run(sim, 1);
    CHECK(pos(sim, a).x > 400);
    CHECK(pos(sim, person) == pos(sim, a));
}

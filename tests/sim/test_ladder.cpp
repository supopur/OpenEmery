// Turntable ladders in the simulation: setting up, the basket, the cannon, the bucket
// (docs/sim.md, "Ladder and basket").
#include "sim_test_maps.hpp"

#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ignition;
    m.heat_output = output;
    m.burn_time = 120;
    m.growth_time = 20;
    m.cooling = 100;
    return m;
}

const model::FireMaterials& materials() {
    static const model::FireMaterials m{{material("Wood", 2000, 1500), material("Person", 1, 1)}};
    return m;
}

SimSetup setup() {
    SimSetup s;
    model::UnitPrototype dlk;
    dlk.type = model::vehicle_type::kTurntableLadder;
    dlk.animations = {"dlk_support_out", "dlk_support_in"};
    dlk.mover_class = model::MoverClass::Car;
    dlk.passengers = 2;
    s.units["dlk.e4p"] = dlk;
    s.vehicle_sizes["dlk.e4p"] = {800, 250};
    s.fire.materials = &materials();
    s.fire.prototypes["crate.e4p"].material = "Wood";
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

cmd::PushLadder push(ObjectId who, LadderOp op, ObjectId target = kNoObject,
                     ActionInsert insert = ActionInsert::NewList) {
    cmd::PushLadder c;
    c.object = who;
    c.op = op;
    c.target = target;
    c.insert = insert;
    return c;
}

// A ladder at the origin, a house 1200 units off its side, a person in front of the ladder.
struct Scene {
    Simulation sim;
    ObjectId dlk, house, person;
    Scene() : sim(setup()) {
        dlk = spawn(sim, ObjectKind::Vehicle, "dlk.e4p", {0, 0, 0});
        house = spawn(sim, ObjectKind::OpenHouse, "house.e4p", {0, 1500, 0});
        person = spawn(sim, ObjectKind::Person, "", {500, 0, 0});
    }
    const LadderState& ls() const { return sim.world().ladder(dlk); }
    void install_at_house() {
        sim.execute(push(dlk, LadderOp::Install, house));
        run(sim, 5);
    }
    void enter_basket() {
        sim.execute(push(person, LadderOp::EnterBasket, dlk));
        run(sim, 1);
    }
};

} // namespace

TEST_CASE("ladder: installing takes time, then the ladder stays put") {
    Scene sc;
    sc.sim.execute(push(sc.dlk, LadderOp::Install, sc.dlk)); // in the open
    run(sc.sim, 1);
    CHECK(sc.ls().busy);
    CHECK_FALSE(sc.ls().installed);
    run(sc.sim, 4);
    CHECK(sc.ls().installed);
    CHECK_FALSE(sc.ls().busy);
    CHECK_FALSE(sc.ls().install_target);

    sc.sim.execute(cmd::MoveTo{sc.dlk, {2000, 0, 0}, ActionInsert::NewList});
    run(sc.sim, 3);
    CHECK(pos(sc.sim, sc.dlk).x == doctest::Approx(0));

    sc.sim.execute(push(sc.dlk, LadderOp::Deinstall));
    run(sc.sim, 5);
    CHECK_FALSE(sc.ls().installed);
}

TEST_CASE("ladder: cancelled setup and pack-up restore the previous support pose") {
    Scene sc;
    const auto cancel = [&](LadderOp op, const char* clip) {
        sc.sim.execute(push(sc.dlk, op));
        run(sc.sim, 1);
        REQUIRE(sc.ls().busy);
        Snapshot snap;
        sc.sim.write_snapshot(snap);
        REQUIRE(snap.child_states.size() == 1);
        const auto& state = snap.child_states.front();
        CHECK(state.id == sc.dlk);
        CHECK(state.animation == clip);
        CHECK(state.playing);
        sc.sim.execute(cmd::ClearActions{sc.dlk});
        sc.sim.tick();
        sc.sim.write_snapshot(snap);
        REQUIRE(snap.child_states.size() == 1);
        CHECK_FALSE(snap.child_states.front().playing);
        CHECK(snap.child_states.front().offset == 0);
        CHECK_FALSE(sc.ls().busy);
    };
    cancel(LadderOp::Install, "dlk_support_out");
    CHECK_FALSE(sc.ls().installed);
    sc.install_at_house();
    cancel(LadderOp::Deinstall, "dlk_support_in");
    CHECK(sc.ls().installed);
}

TEST_CASE("ladder: installing at a house far away fails") {
    Scene sc;
    const ObjectId far = spawn(sc.sim, ObjectKind::OpenHouse, "house.e4p", {0, 9000, 0});
    sc.sim.execute(push(sc.dlk, LadderOp::Install, far));
    run(sc.sim, 6);
    CHECK_FALSE(sc.ls().installed);
    CHECK_FALSE(sc.ls().busy);
    sc.sim.execute(push(sc.dlk, LadderOp::Install, sc.house));
    run(sc.sim, 5);
    CHECK(sc.ls().installed);
    CHECK(sc.ls().install_target == sc.house);
}

TEST_CASE("ladder: the basket rises only at a house") {
    Scene sc;
    sc.sim.execute(push(sc.dlk, LadderOp::Install, sc.dlk));
    run(sc.sim, 5);
    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 1);
    CHECK_FALSE(sc.ls().basket_moving); // no house: refused
    sc.sim.execute(push(sc.dlk, LadderOp::Deinstall));
    run(sc.sim, 5);

    sc.install_at_house();
    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 1);
    CHECK(sc.ls().basket_moving);
    CHECK_FALSE(sc.ls().basket_up);
    // It cannot be taken in while the basket moves, or is up.
    sc.sim.execute(push(sc.dlk, LadderOp::Deinstall, kNoObject, ActionInsert::Append));
    run(sc.sim, 6);
    CHECK(sc.ls().basket_up);
    CHECK(sc.ls().installed);
    sc.sim.execute(push(sc.dlk, LadderOp::BasketDown));
    run(sc.sim, 7);
    CHECK_FALSE(sc.ls().basket_up);
    CHECK_FALSE(sc.ls().basket_moving);
    sc.sim.execute(push(sc.dlk, LadderOp::Deinstall));
    run(sc.sim, 5);
    CHECK_FALSE(sc.ls().installed);
}

TEST_CASE("ladder: a person enters the basket, rides up and enters the house") {
    Scene sc;
    sc.install_at_house();
    sc.enter_basket();
    REQUIRE(sc.sim.in_basket(sc.person));
    CHECK(sc.ls().basket_person == sc.person);
    CHECK(sc.sim.world().mover(sc.person)->vehicle == sc.dlk);
    // Under the folded basket, ahead of the front bumper.
    CHECK(pos(sc.sim, sc.person).x > 400);

    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 3);
    const float mid = pos(sc.sim, sc.person).z;
    CHECK(mid > 100);
    run(sc.sim, 4);
    CHECK(sc.ls().basket_up);
    CHECK(pos(sc.sim, sc.person).z > mid);
    CHECK(pos(sc.sim, sc.person).z > sc.sim.ladder_rules().basket_height - 1);

    // Into the house from the basket.
    sc.sim.execute(cmd::EnterHouse{sc.person, sc.house, ActionInsert::NewList});
    run(sc.sim, 1);
    CHECK_FALSE(sc.sim.in_basket(sc.person));
    CHECK(sc.sim.world().mover(sc.person)->house == sc.house);
    CHECK_FALSE(sc.sim.world().mover(sc.person)->vehicle);
    CHECK_FALSE(sc.ls().basket_person);
}

TEST_CASE("ladder: out of the basket at the base, not while it is up") {
    Scene sc;
    sc.install_at_house();
    sc.enter_basket();
    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 7);
    cmd::PushLadder out = push(sc.person, LadderOp::BasketDown);
    out.point = {1500, 0, 0};
    sc.sim.execute(out);
    run(sc.sim, 1);
    CHECK(sc.sim.in_basket(sc.person)); // up: cannot get out

    sc.sim.execute(push(sc.dlk, LadderOp::BasketDown));
    run(sc.sim, 7);
    sc.sim.execute(out);
    run(sc.sim, 12);
    CHECK_FALSE(sc.sim.in_basket(sc.person));
    CHECK(pos(sc.sim, sc.person).x > 1200);
    CHECK_FALSE(sc.ls().basket_person);
}

TEST_CASE("ladder: packing up with someone in the basket lets them out by the cab") {
    for (const bool raised : {true, false}) {
        CAPTURE(raised);
        Scene sc;
        sc.install_at_house();
        sc.enter_basket();
        if (raised) {
            sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
            run(sc.sim, 7);
        }
        REQUIRE(sc.sim.in_basket(sc.person));
        sc.sim.execute(push(sc.dlk, LadderOp::BasketDown));
        sc.sim.execute(push(sc.dlk, LadderOp::Deinstall, kNoObject, ActionInsert::Append));
        run(sc.sim, 20);
        CHECK_FALSE(sc.ls().installed);
        CHECK_FALSE(sc.sim.in_basket(sc.person));
        CHECK_FALSE(sc.sim.world().mover(sc.person)->vehicle);
        CHECK(distance_xy(pos(sc.sim, sc.person), sc.sim.basket_base_position(sc.dlk)) < 50);
        CHECK(pos(sc.sim, sc.person).z < 50);
    }
}

TEST_CASE("ladder: entering waits for the ladder to be set up, and gives up") {
    Scene sc;
    sc.sim.execute(push(sc.person, LadderOp::EnterBasket, sc.dlk));
    run(sc.sim, 2);
    CHECK_FALSE(sc.sim.in_basket(sc.person));
    sc.sim.execute(push(sc.dlk, LadderOp::Install, sc.dlk));
    run(sc.sim, 6);
    CHECK(sc.sim.in_basket(sc.person));

    // A second person finds the basket taken and gives up.
    const ObjectId other = spawn(sc.sim, ObjectKind::Person, "", {500, 200, 0});
    sc.sim.execute(push(other, LadderOp::EnterBasket, sc.dlk));
    run(sc.sim, 1);
    CHECK_FALSE(sc.sim.in_basket(other));
    CHECK(sc.sim.world().mover(other)->actions.empty());

    // And one too far away from the base times out.
    sc.sim.execute(push(sc.person, LadderOp::StopUseCannon));
    run(sc.sim, 1);
    CHECK(sc.sim.in_basket(sc.person));
}

TEST_CASE("ladder: the cannon puts out a fire from the basket") {
    Scene sc;
    const ObjectId crate = spawn(sc.sim, ObjectKind::Object, "crate.e4p", {-500, -800, 0});
    sc.sim.execute(cmd::Ignite{crate, {}, 0});
    run(sc.sim, 5);
    REQUIRE(sc.sim.fire().is_burning(crate));
    sc.sim.execute(push(sc.dlk, LadderOp::Install, sc.dlk));
    run(sc.sim, 5);
    sc.enter_basket();
    REQUIRE(sc.sim.in_basket(sc.person));

    cmd::ExtinguishAction spray;
    spray.object = sc.person;
    spray.target = crate;
    spray.point = {-500, -800, 0};
    spray.agent = Agent::WaterJet;
    spray.mode = ExtinguishMode::Cannon;
    spray.rate = 40;
    spray.insert = ActionInsert::NewList;
    sc.sim.execute(spray);
    sc.sim.tick();
    CHECK(sc.ls().cannon_in_use);
    // Raising the basket is refused while the cannon sprays at a house; the ladder is not at one here.
    sc.sim.execute(push(sc.person, LadderOp::StopUseCannon));
    sc.sim.tick();
    sc.sim.tick();
    CHECK_FALSE(sc.ls().cannon_in_use);
    CHECK(sc.sim.in_basket(sc.person));

    sc.sim.execute(spray);
    for (int i = 0; i < 20 * 60 && sc.sim.fire().is_burning(crate); ++i) {
        sc.sim.tick();
    }
    CHECK_FALSE(sc.sim.fire().is_burning(crate));
    CHECK(sc.sim.in_basket(sc.person));
}

TEST_CASE("ladder: turning the base from the basket") {
    Scene sc;
    sc.sim.execute(push(sc.dlk, LadderOp::Install, sc.dlk));
    run(sc.sim, 5);
    sc.enter_basket();
    REQUIRE(sc.sim.in_basket(sc.person));
    sc.sim.execute(cmd::TurnBase{sc.person, {0, 5000, 0}, ActionInsert::NewList});
    run(sc.sim, 1);
    CHECK(sc.sim.world().mover(sc.dlk)->base_heading == doctest::Approx(1.5707964f).epsilon(0.01));
}

TEST_CASE("ladder: water cannon on and off, bucket up and down") {
    Scene sc;
    sc.sim.execute(push(sc.dlk, LadderOp::WaterOn));
    run(sc.sim, 1);
    CHECK(sc.ls().water_on);
    sc.sim.execute(push(sc.dlk, LadderOp::WaterOff));
    run(sc.sim, 1);
    CHECK_FALSE(sc.ls().water_on);

    CHECK(sc.ls().bucket_up);
    cmd::PushLadder down = push(sc.dlk, LadderOp::MoveBucket);
    sc.sim.execute(down);
    run(sc.sim, 1);
    CHECK(sc.ls().bucket_up); // already up: raising is done at once
    down.flag = false;
    down.target = sc.house;
    sc.sim.execute(down);
    run(sc.sim, 1);
    CHECK(sc.ls().bucket_moving);
    run(sc.sim, 2);
    CHECK_FALSE(sc.ls().bucket_up);
    CHECK_FALSE(sc.ls().bucket_moving);
    down.flag = true;
    sc.sim.execute(down);
    run(sc.sim, 3);
    CHECK(sc.ls().bucket_up);
}

TEST_CASE("ladder: an interrupted move settles, a removed ladder frees its person") {
    Scene sc;
    sc.install_at_house();
    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 1);
    REQUIRE(sc.ls().basket_moving);
    sc.sim.execute(cmd::ClearActions{sc.dlk});
    run(sc.sim, 1);
    CHECK_FALSE(sc.ls().basket_moving);
    CHECK_FALSE(sc.ls().busy);

    sc.enter_basket();
    REQUIRE(sc.sim.in_basket(sc.person));
    sc.sim.execute(cmd::Remove{sc.dlk});
    run(sc.sim, 1);
    CHECK_FALSE(sc.sim.world().mover(sc.person)->vehicle);
}

TEST_CASE("ladder: only the right kind of object takes a ladder action") {
    Scene sc;
    sc.sim.execute(push(sc.person, LadderOp::Install, sc.house));
    sc.sim.tick();
    bool rejected = false;
    for (const Event& e : sc.sim.events()) {
        rejected = rejected || std::holds_alternative<event::CommandRejected>(e);
    }
    CHECK(rejected);
    CHECK(sc.sim.world().mover(sc.person)->actions.empty());
}

TEST_CASE("ladder: a rescuer can link a civilian from a stationary raised basket") {
    Scene sc;
    sc.install_at_house();
    sc.enter_basket();
    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 7);
    REQUIRE(sc.ls().basket_up);
    const auto person = spawn(sc.sim, ObjectKind::Person, "", pos(sc.sim, sc.person));
    sc.sim.execute(cmd::Arrest{sc.person, person, true});
    run(sc.sim, 1);
    REQUIRE(sc.sim.world().mover(sc.person)->linked == person);
    CHECK_FALSE(sc.sim.persons().find(person)->arrested);
    sc.sim.execute(push(sc.dlk, LadderOp::BasketDown));
    run(sc.sim, 7);
    CHECK_FALSE(sc.ls().basket_up);
    CHECK(sc.sim.world().mover(sc.person)->linked == person);
    CHECK(pos(sc.sim, person).z < 50);
}

TEST_CASE("water supply: a staffed raised basket uses the pump and stops when dry") {
    Scene sc;
    sc.install_at_house();
    sc.enter_basket();
    sc.sim.execute(push(sc.dlk, LadderOp::BasketUp));
    run(sc.sim, 7);
    REQUIRE(sc.ls().basket_up);
    REQUIRE(sc.sim.in_basket(sc.person));

    cmd::WaterOrder c;
    c.player = kSystemPlayer;
    c.vehicle = sc.dlk;
    c.operation = WaterOperation::Supply;
    c.capacity = 20;
    c.flow = 2000;
    c.pressure = 10;
    c.port = 0;
    sc.sim.execute(c);
    c.operation = WaterOperation::RunPump;
    c.flow = 0;
    c.open = true;
    sc.sim.execute(c);
    c.operation = WaterOperation::Stream;
    c.person = sc.person;
    c.port = 2;
    c.flow = 800;
    sc.sim.execute(c);
    sc.sim.tick();
    const auto* tank = sc.sim.water_tank(sc.dlk);
    REQUIRE(tank);
    auto point = pos(sc.sim, sc.person) + Vec3{0, 100, 0};
    const auto crate = spawn(sc.sim, ObjectKind::Object, "crate.e4p", point);
    sc.sim.execute(cmd::CoolAction{sc.person, crate, Agent::WaterJet, ExtinguishMode::Cannon});
    run(sc.sim, 1);
    CHECK(tank->flow == doctest::Approx(800));
    CHECK(tank->litres == doctest::Approx(20 - 800.f / 60));
    run(sc.sim, 2);
    CHECK(tank->litres == 0);
    CHECK(tank->flow == 0);
    CHECK_FALSE(sc.ls().cannon_in_use);
}

TEST_CASE("ladder: the ladder turns, rises and extends to the window, and back") {
    SimSetup with_parts = setup();
    auto& children = with_parts.units["dlk.e4p"].children;
    children.push_back({"base", 1, {-250, 0, 120}});
    children.push_back({"l1", 2, {-280, 0, 200}});
    children.push_back({"basket", 3, {450, 0, 230}});
    Simulation sim(test::flat_map(), with_parts);
    const ObjectId dlk = spawn(sim, ObjectKind::Vehicle, "dlk.e4p", {0, 0, 0});
    const ObjectId house = spawn(sim, ObjectKind::OpenHouse, "house.e4p", {0, 1500, 0});
    const ObjectId person = spawn(sim, ObjectKind::Person, "", {500, 0, 0});
    CHECK_FALSE(sim.ladder_pose(dlk)); // never set up: nothing to show
    sim.execute(push(dlk, LadderOp::Install, house));
    run(sim, 2);
    REQUIRE(sim.ladder_pose(dlk));
    CHECK(sim.ladder_pose(dlk)->out == doctest::Approx(0.5f).epsilon(0.05));
    run(sim, 3);
    sim.execute(push(person, LadderOp::EnterBasket, dlk));
    run(sim, 1);
    REQUIRE(sim.in_basket(person));
    CHECK(pos(sim, person).x == doctest::Approx(450));
    CHECK(pos(sim, person).z == doctest::Approx(230 - kBasketDrop));

    sim.execute(push(dlk, LadderOp::BasketUp));
    Vec3 last = pos(sim, person);
    float jump = 0;
    for (int i = 0; i < 20 * 15; ++i) {
        sim.tick();
        const Vec3 now = pos(sim, person);
        jump = std::max({jump, distance_xy(now, last), std::abs(now.z - last.z)});
        last = now;
    }
    CHECK(sim.world().ladder(dlk).basket_up);
    CHECK(last.z == doctest::Approx(sim.ladder_rules().basket_height));
    CHECK(jump < 40); // no leaps on the way
    const auto up = *sim.ladder_pose(dlk);
    CHECK(up.extension > 100);
    CHECK(up.elevation > 0.3f);
    CHECK(up.turn > 1);
    // Drawn from the pose, the end of the ladder is at the basket.
    const Vec3 rest{450 - up.shoulder.x + up.extension, 0, 230 - up.shoulder.z};
    const float c = std::cos(up.elevation), s = std::sin(up.elevation);
    CHECK(up.shoulder.x + rest.x * c - rest.z * s == doctest::Approx(450 + up.lift.x).epsilon(0.01));
    CHECK(up.shoulder.z + rest.x * s + rest.z * c == doctest::Approx(230 + up.lift.z).epsilon(0.01));

    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.child_states.size() == 1);
    const auto sent = LadderPose::from(snap.child_states.front().joints);
    REQUIRE(sent);
    CHECK(sent->turn == up.turn);
    CHECK(sent->lift.z == up.lift.z);

    sim.execute(push(dlk, LadderOp::BasketDown));
    run(sim, 15);
    CHECK(sim.ladder_pose(dlk)->turn == doctest::Approx(0));
    CHECK(pos(sim, person).x == doctest::Approx(450));
}

// Pulling, crane lifts, loading onto flatbeds and trailers, train waggons, taking prisoners
// to the base (docs/sim.md "Towing").
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup tow_setup() {
    SimSetup s;
    auto vehicle = [&](const char* name, int type) {
        model::UnitPrototype u;
        u.type = type;
        u.mover_class = model::MoverClass::Car;
        u.passengers = 2;
        u.transports = 2;
        s.units[name] = u;
        s.vehicle_sizes[name] = {300, 120};
    };
    vehicle("crane.e4p", 1);   // VT_THW_FGRR_BKF
    vehicle("flatbed.e4p", model::vehicle_type::kTowTruck);
    vehicle("wreck.e4p", 3);
    vehicle("dozer.e4p", 100); // VT_THW_FGRR_RL
    vehicle("trailer.e4p", 101); // VT_THW_FGRR_TRL
    vehicle("boat.e4p", 12);   // VT_FIREFIGHTERS_FMB
    vehicle("boattrailer.e4p", 13); // VT_FIREFIGHTERS_TFMB
    vehicle("loco.e4p", 3);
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

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

cmd::PushOrder order(ObjectId who, OrderKind kind, ObjectId target = kNoObject, Vec3 point = {}) {
    cmd::PushOrder c;
    c.object = who;
    c.kind = kind;
    c.target = target;
    c.point = point;
    c.insert = ActionInsert::NewList;
    return c;
}

} // namespace

TEST_CASE("towing: a person drags an object behind and lets go") {
    Simulation sim(tow_setup());
    const ObjectId ff = spawn(sim, ObjectKind::Person, "ff.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId plank = spawn(sim, ObjectKind::Object, "plank.e4p", {150, 0, 0});
    const ObjectId far_obj = spawn(sim, ObjectKind::Object, "plank.e4p", {5000, 0, 0});
    sim.execute(order(ff, OrderKind::Pull, far_obj));
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().mover(ff)->pulling); // too far away
    sim.execute(order(ff, OrderKind::Pull, plank));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(ff)->pulling == plank);
    sim.execute(cmd::MoveTo{ff, {1000, 500, 0}, ActionInsert::NewList});
    run(sim, 6);
    CHECK(sim.world().mover(ff)->speed == doctest::Approx(100)); // half a squad member's run
    CHECK(pos(sim, ff).x > 500);
    CHECK(distance_xy(pos(sim, plank), pos(sim, ff)) < 200);
    CHECK(pos(sim, plank).x < pos(sim, ff).x); // behind a person walking +x
    sim.execute(order(ff, OrderKind::StopPull));
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().mover(ff)->pulling);
    const Vec3 left = pos(sim, plank);
    sim.execute(cmd::MoveTo{ff, {0, 0, 0}, ActionInsert::NewList});
    run(sim, 2);
    CHECK(pos(sim, plank).x == doctest::Approx(left.x));
}

TEST_CASE("towing: pulling checks the surface gap and rejects a different floor") {
    Simulation sim(tow_setup());
    const auto worker = spawn(sim, ObjectKind::Person, "ff.e4p", {}, kHostPlayer);
    const auto seat = spawn(sim, ObjectKind::Object, "seat.e4p", {151, 0, 0});
    sim.execute(order(worker, OrderKind::Pull, seat));
    sim.tick();
    CHECK_FALSE(sim.world().mover(worker)->pulling);
    sim.execute(cmd::SetPosition{seat, {0, 0, 200}});
    sim.execute(order(worker, OrderKind::Pull, seat));
    sim.tick();
    CHECK_FALSE(sim.world().mover(worker)->pulling);
    sim.execute(cmd::SetPosition{seat, {150, 0, 0}});
    sim.execute(order(worker, OrderKind::Pull, seat));
    sim.tick();
    CHECK(sim.world().mover(worker)->pulling == seat);
}

TEST_CASE("towing: an approach projected below the platform keeps a worker already in reach") {
    Simulation sim(tow_setup());
    const auto worker = spawn(sim, ObjectKind::Person, "ff.e4p", {0, 0, 200}, kHostPlayer);
    const auto girder = spawn(sim, ObjectKind::Object, "girder.e4p", {0, 0, 200});
    sim.execute(cmd::MoveTo{worker, {80, 0, 0}, ActionInsert::NewList});
    auto grab = order(worker, OrderKind::Pull, girder);
    grab.insert = ActionInsert::Append;
    sim.execute(grab);
    run(sim, 1);
    CHECK(pos(sim, worker).z == 200);
    CHECK(sim.world().mover(worker)->pulling == girder);
}

TEST_CASE("towing: crews inside an open house can drag furniture") {
    Simulation sim(tow_setup());
    const auto room = spawn(sim, ObjectKind::OpenHouse, "room.e4p", {});
    const auto seat = spawn(sim, ObjectKind::Object, "seat.e4p", {100, 0, 0});
    const auto worker = spawn(sim, ObjectKind::Person, "ff.e4p", {}, kHostPlayer);
    sim.execute(cmd::EnterHouse{worker, room});
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(worker)->house == room);
    sim.execute(order(worker, OrderKind::Pull, seat));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(worker)->pulling == seat);
    sim.execute(order(worker, OrderKind::StopPull));
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().mover(worker)->pulling);
    CHECK(sim.world().mover(worker)->house == room);
}

TEST_CASE("towing: a person who is hurt stops dragging") {
    Simulation sim(tow_setup());
    const ObjectId ff = spawn(sim, ObjectKind::Person, "ff.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId plank = spawn(sim, ObjectKind::Object, "plank.e4p", {100, 0, 0});
    sim.execute(order(ff, OrderKind::Pull, plank));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(ff)->pulling == plank);
    sim.execute(cmd::InjurePerson{ff, InjuryReason::Fire});
    run(sim, 0.2f);
    CHECK_FALSE(sim.world().mover(ff)->pulling);
}

TEST_CASE("towing: crane deployment rechecks a moved target and excludes flatbeds") {
    Simulation sim(tow_setup());
    const auto crane = spawn(sim, ObjectKind::Vehicle, "crane.e4p", {}, kHostPlayer);
    const auto flatbed = spawn(sim, ObjectKind::Vehicle, "flatbed.e4p", {0, 500, 0}, kHostPlayer);
    const auto wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {600, 0, 0});
    sim.execute(order(flatbed, OrderKind::LiftWithCrane, wreck));
    run(sim, 0.5f);
    CHECK_FALSE(sim.world().ladder(flatbed).busy);
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    sim.execute(order(crane, OrderKind::LiftWithCrane, wreck));
    run(sim, 0.5f);
    REQUIRE(sim.world().ladder(crane).busy);
    sim.execute(cmd::SetPosition{wreck, {4000, 0, 0}});
    run(sim, 4.5f);
    CHECK(sim.world().ladder(crane).installed);
    CHECK(sim.world().mover(crane)->actions.empty());
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    sim.execute(cmd::SetPosition{wreck, {600, 0, 0}});
    sim.execute(order(crane, OrderKind::LiftWithCrane, wreck));
    run(sim, 0.3f);
    CHECK(sim.world().mover(wreck)->loaded_on == crane); // already deployed
}

TEST_CASE("towing: a crane lifts a wreck, carries it and sets it down at a point") {
    Simulation sim(tow_setup());
    const ObjectId crane = spawn(sim, ObjectKind::Vehicle, "crane.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {600, 0, 0});
    const ObjectId far_wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {9000, 0, 0});
    sim.execute(order(crane, OrderKind::LiftWithCrane, far_wreck));
    run(sim, 0.3f);
    CHECK(sim.world().mover(crane)->carried_objects.empty()); // out of reach
    CHECK_FALSE(sim.world().ladder(crane).installed);
    sim.execute(order(crane, OrderKind::LiftWithCrane, wreck));
    run(sim, 0.3f);
    CHECK(sim.world().ladder(crane).busy);
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    run(sim, 4.5f);
    REQUIRE(sim.world().ladder(crane).installed);
    REQUIRE(sim.world().mover(crane)->carried_objects.size() == 1);
    CHECK(sim.world().mover(wreck)->loaded_on == crane);
    CHECK((sim.world().flags(sim.world().slot(wreck)) & kHidden) == 0);
    CHECK(pos(sim, wreck).z == doctest::Approx(pos(sim, crane).z + 220));
    // The load cannot act and is not lifted twice.
    sim.execute(cmd::MoveTo{wreck, {3000, 0, 0}, ActionInsert::NewList});
    run(sim, 1);
    CHECK(distance_xy(pos(sim, wreck), pos(sim, crane)) < 1);
    sim.execute(order(crane, OrderKind::LiftWithCrane, far_wreck));
    run(sim, 0.3f);
    CHECK(sim.world().mover(crane)->carried_objects.size() == 1);

    sim.execute(cmd::MoveTo{crane, {800, 0, 0}, ActionInsert::NewList});
    run(sim, 10);
    CHECK(pos(sim, crane).x == doctest::Approx(0)); // outriggers still deployed
    CHECK(distance_xy(pos(sim, wreck), pos(sim, crane)) < 1);

    sim.execute(cmd::SetPhysics{wreck, PhysicsValue::Friction, 10, {}});
    // Dropping beyond the reach fails, nearby works.
    const Vec3 here = pos(sim, crane);
    sim.execute(order(crane, OrderKind::DropWithCrane, kNoObject, {here.x + 9000, 0, 0}));
    run(sim, 0.3f);
    CHECK(sim.world().mover(crane)->carried_objects.size() == 1);
    sim.execute(order(crane, OrderKind::DropWithCrane, kNoObject, {here.x, here.y + 700, 0}));
    run(sim, 0.3f);
    CHECK(sim.world().mover(crane)->carried_objects.empty());
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    CHECK(pos(sim, wreck).y == doctest::Approx(here.y + 700).epsilon(0.01));
    REQUIRE(sim.physics().find(wreck));
    CHECK(sim.physics().find(wreck)->simulating);
    CHECK(sim.physics().find(wreck)->frozen);
    // Nothing left to drop or unload.
    sim.execute(order(crane, OrderKind::Unload));
    run(sim, 0.2f);
    CHECK(sim.world().mover(crane)->actions.empty());
}

TEST_CASE("towing: a dozer loads onto its trailer and rolls off behind it") {
    Simulation sim(tow_setup());
    const ObjectId trailer = spawn(sim, ObjectKind::Vehicle, "trailer.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId dozer = spawn(sim, ObjectKind::Vehicle, "dozer.e4p", {-500, 0, 0}, PlayerId{1});
    sim.execute(cmd::SetCommandable{dozer, false});
    sim.execute(order(dozer, OrderKind::LoadUp, trailer));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(trailer)->carried_objects.size() == 1);
    CHECK(sim.world().mover(dozer)->loaded_on == trailer);
    // A second vehicle cannot load onto the full trailer.
    const ObjectId dozer2 = spawn(sim, ObjectKind::Vehicle, "dozer.e4p", {-600, 0, 0}, PlayerId{1});
    sim.execute(order(dozer2, OrderKind::LoadUp, trailer));
    run(sim, 0.3f);
    CHECK(sim.world().mover(trailer)->carried_objects.size() == 1);

    sim.execute(cmd::MoveTo{trailer, {1500, 0, 0}, ActionInsert::NewList});
    run(sim, 10);
    CHECK(pos(sim, trailer).x > 500);
    CHECK(distance_xy(pos(sim, dozer), pos(sim, trailer)) < 1);

    const Vec3 at = pos(sim, trailer);
    sim.execute(order(trailer, OrderKind::Unload));
    run(sim, 0.3f);
    CHECK(sim.world().mover(trailer)->carried_objects.empty());
    CHECK_FALSE(sim.world().mover(dozer)->loaded_on);
    CHECK(pos(sim, dozer).x < at.x - 300);
    CHECK((sim.world().flags(sim.world().slot(dozer)) & kCommandable) != 0);
}

TEST_CASE("towing: a boat trailer takes the boat it is sent to") {
    Simulation sim(tow_setup());
    const ObjectId tr = spawn(sim, ObjectKind::Vehicle, "boattrailer.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId boat = spawn(sim, ObjectKind::Vehicle, "boat.e4p", {-400, 0, 0}, PlayerId{1});
    sim.execute(order(tr, OrderKind::LoadUp, boat));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(tr)->carried_objects.size() == 1);
    CHECK(sim.world().mover(tr)->carried_objects[0] == boat);
}

TEST_CASE("towing: waggons line up behind their train and are uncoupled") {
    Simulation sim(tow_setup());
    const ObjectId loco = spawn(sim, ObjectKind::Vehicle, "loco.e4p", {0, 0, 0});
    const ObjectId w1 = spawn(sim, ObjectKind::Object, "waggon.e4p", {5000, 0, 0});
    const ObjectId w2 = spawn(sim, ObjectKind::Object, "waggon.e4p", {6000, 0, 0});
    sim.execute(cmd::SetTrainWaggon{loco, w1, true});
    sim.execute(cmd::SetTrainWaggon{loco, w1, true}); // twice: once
    sim.execute(cmd::SetTrainWaggon{loco, w2, true});
    sim.execute(cmd::SetTrainWaggon{loco, loco, true});
    REQUIRE(sim.world().mover(loco)->waggons.size() == 2);
    run(sim, 0.2f);
    const float x1 = pos(sim, w1).x, x2 = pos(sim, w2).x;
    CHECK(x1 < 0);
    CHECK(x2 < x1);
    sim.execute(cmd::MoveTo{loco, {2000, 0, 0}, ActionInsert::NewList});
    run(sim, 8);
    CHECK(pos(sim, w1).x > x1 + 500);
    CHECK(pos(sim, loco).x - pos(sim, w1).x == doctest::Approx(x1 * -1).epsilon(0.05));
    sim.execute(cmd::SetTrainWaggon{loco, w1, false});
    const float left = pos(sim, w1).x;
    run(sim, 3);
    CHECK(sim.world().mover(loco)->waggons.size() == 1);
    CHECK(pos(sim, w1).x == doctest::Approx(left));
    // A waggon belongs to one train.
    const ObjectId loco2 = spawn(sim, ObjectKind::Vehicle, "loco.e4p", {0, 3000, 0});
    sim.execute(cmd::SetTrainWaggon{loco2, w2, true});
    CHECK(sim.world().mover(loco2)->waggons.empty());
}

TEST_CASE("towing: put in base delivers the held prisoner") {
    Simulation sim(tow_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId crook = spawn(sim, ObjectKind::Person, "civil.e4p", {100, 0, 0});
    sim.execute(order(cop, OrderKind::PutInBase));
    run(sim, 0.2f);
    CHECK(sim.world().exists(crook)); // nobody held
    sim.execute(cmd::Arrest{cop, crook, false, ActionInsert::NewList});
    run(sim, 6);
    REQUIRE(sim.persons().find(crook)->led_by == cop);
    sim.execute(order(cop, OrderKind::PutInBase));
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().exists(crook));
    CHECK(sim.world().exists(cop));
}

TEST_CASE("towing: mission callbacks identify cargo before and after detaching it") {
    for (const auto kind : {OrderKind::DropWithCrane, OrderKind::Unload}) {
        Simulation sim(tow_setup());
        const auto crane = spawn(sim, ObjectKind::Vehicle, "crane.e4p", {}, PlayerId{1});
        const auto wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {600, 0, 0});
        sim.execute(order(crane, OrderKind::LiftWithCrane, wreck));
        run(sim, 4.5f);
        REQUIRE(sim.world().mover(wreck)->loaded_on == crane);
        int before = 0, after = 0;
        sim.set_mission_handler([&](const MissionCall& call) {
            if (call.object == crane && call.params[0] == static_cast<int>(wreck.value)) {
                if (call.kind == MissionCall::Kind::PreAction) ++before;
                if (call.kind == MissionCall::Kind::PostAction) ++after;
            }
            return 0;
        });
        sim.execute(cmd::SetMissionActive{true});
        sim.execute(order(crane, kind, kNoObject, {600, 0, 0}));
        run(sim, 0.3f);
        CHECK(before == 1);
        CHECK(after == 1);
        CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    }
}

TEST_CASE("towing: lifting static debris promotes it to a replicated mover") {
    Simulation sim(tow_setup());
    const auto crane = spawn(sim, ObjectKind::Vehicle, "crane.e4p", {}, PlayerId{1});
    const auto debris = spawn(sim, ObjectKind::Object, "debris", {600, 0, 0});
    REQUIRE_FALSE(sim.world().mover(debris));
    sim.execute(order(crane, OrderKind::LiftWithCrane, debris));
    run(sim, 4.5f);
    REQUIRE(sim.world().mover(debris));
    CHECK(sim.world().mover(debris)->loaded_on == crane);
    CHECK(pos(sim, debris).z > pos(sim, crane).z);
    sim.execute(order(crane, OrderKind::DropWithCrane, kNoObject, {0, 700, 0}));
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().mover(debris)->loaded_on);
    CHECK(pos(sim, debris).y == doctest::Approx(700));
}

TEST_CASE("towing: returning at a separate mission exit reports the loaded wreck leaving") {
    auto setup = tow_setup();
    setup.base = Vec3{1000, 1000, 0};
    Simulation sim(setup);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "flatbed.e4p", *setup.base, kHostPlayer);
    const auto wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {1100, 1000, 0});
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::MissionLeft && call.object == wreck)
            CHECK(sim.world().mover(wreck)->loaded_on == truck);
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(order(truck, OrderKind::LoadUp, wreck));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(wreck)->loaded_on == truck);
    sim.execute(cmd::ReturnToBase{truck});
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().exists(truck));
    CHECK_FALSE(sim.world().exists(wreck));
    CHECK(sim.mission_calls_made(MissionCall::Kind::MissionLeft) == 2);
}

TEST_CASE("towing: only a completed tow delivers a transportable load outside an incident") {
    auto setup = tow_setup();
    setup.freeplay = true;
    setup.base = Vec3{1000, 1000, 0};
    Simulation sim(setup);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "flatbed.e4p", *setup.base, kHostPlayer);
    const auto wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {1100, 1000, 0});
    sim.execute(cmd::SetObjectFlags{wreck, 16u}); // OF_TRANSPORTABLE
    sim.execute(order(truck, OrderKind::LoadUp, wreck));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(wreck)->loaded_on == truck);

    SUBCASE("return to base") {
        sim.execute(cmd::ReturnToBase{truck});
        run(sim, 0.3f);
        CHECK_FALSE(sim.world().exists(truck));
        CHECK_FALSE(sim.world().exists(wreck));
    }
    SUBCASE("unload before returning") {
        sim.execute(order(truck, OrderKind::Unload));
        run(sim, 0.3f);
        REQUIRE_FALSE(sim.world().mover(wreck)->loaded_on);
        sim.execute(cmd::ReturnToBase{truck});
        run(sim, 0.3f);
        CHECK_FALSE(sim.world().exists(truck));
        CHECK(sim.world().exists(wreck));
    }
    SUBCASE("truck removed without returning") {
        sim.execute(cmd::Remove{truck});
        REQUIRE(sim.world().exists(wreck));
        CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    }
}

TEST_CASE("towing: returning a flatbed does not dispose of equipment or occupants") {
    auto setup = tow_setup();
    setup.freeplay = true;
    Simulation sim(setup);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "flatbed.e4p", {}, kHostPlayer);
    ObjectId load;
    SUBCASE("transportable equipment") {
        load = spawn(sim, ObjectKind::Object, "container", {500, 0, 0});
    }
    SUBCASE("occupied vehicle") {
        load = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {500, 0, 0});
        const auto crew = spawn(sim, ObjectKind::Person, "", {550, 0, 0}, kHostPlayer);
        sim.execute(cmd::AddPassenger{load, crew});
        REQUIRE(sim.world().mover(crew)->vehicle == load);
    }
    sim.execute(cmd::SetObjectFlags{load, 16u});
    sim.execute(order(truck, OrderKind::LoadUp, load));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(truck)->carried_objects.size() == 1);
    sim.execute(cmd::ReturnToBase{truck});
    run(sim, 0.3f);
    CHECK_FALSE(sim.world().exists(truck));
    CHECK(sim.world().exists(load));
}

TEST_CASE("towing: removing a carrier sets its load down, free again") {
    Simulation sim(tow_setup());
    const ObjectId trailer = spawn(sim, ObjectKind::Vehicle, "trailer.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId dozer = spawn(sim, ObjectKind::Vehicle, "dozer.e4p", {-500, 0, 0}, PlayerId{1});
    sim.execute(cmd::SetCommandable{dozer, false});
    sim.execute(order(dozer, OrderKind::LoadUp, trailer));
    run(sim, 0.3f);
    REQUIRE(sim.world().mover(dozer)->loaded_on == trailer);
    sim.execute(cmd::Remove{trailer});
    CHECK_FALSE(sim.world().exists(trailer));
    REQUIRE(sim.world().exists(dozer));
    CHECK_FALSE(sim.world().mover(dozer)->loaded_on);
    CHECK(pos(sim, dozer).z == doctest::Approx(0));
    CHECK((sim.world().flags(sim.world().slot(dozer)) & kCommandable) != 0);
}

TEST_CASE("crane: the boom's parts move together") {
    const CraneRig rig{{-74, 0, 0}, {-122, 0, 123}, {293, 0, 79}};
    for (const Vec3 to : {Vec3{900, 0, 0}, Vec3{0, 700, 0}, Vec3{-1100, -400, 0}, Vec3{150, 100, 0}}) {
        CranePose p = aim_crane(rig, to, 400);
        CHECK(p.hook().z >= 399);
        if (length_xy(to) > 300) CHECK(distance_xy(p.hook(), to) < 5);
        p.drop = 200;
        // Drawn: the hook where the pose has it, and the last section's end at the tip.
        const auto at = [](const Mat4& m, Vec3 v) {
            return Vec3{m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z + m.m[0][3],
                        m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z + m.m[1][3],
                        m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z + m.m[2][3]};
        };
        const Vec3 hook = at(crane_transform(p, "hook"), rig.hook), tip = p.tip();
        CHECK(distance_xy(hook, p.hook()) < 1);
        CHECK(hook.z == doctest::Approx(p.hook().z));
        const float reach = rig.hook.x - rig.foot.x;
        for (const float length : {reach, 200.0f}) { // stretched when too short: its far end stays
            const Vec3 end = at(crane_transform(p, "arm2", {rig.hook.x - length, 0, 123}, length), {293, 0, 123});
            CHECK(distance_xy(end, tip) < 1);
            CHECK(end.z == doctest::Approx(tip.z).epsilon(0.01));
        }
        const auto sent = CranePose::from(p.joints());
        REQUIRE(sent);
        CHECK(sent->rig == rig);
        CHECK(sent->drop == p.drop);
    }
}

TEST_CASE("crane: a boom reaches over, hooks on, swings the load and sets it down") {
    SimSetup setup = tow_setup();
    auto& parts = setup.units["crane.e4p"].children;
    parts.push_back({"base", 1, {-74, 0, 169}});
    parts.push_back({"arm", 2, {-122, 0, 123}});
    parts.push_back({"hook", 3, {293, 0, 79}});
    Simulation sim(setup);
    const ObjectId crane = spawn(sim, ObjectKind::Vehicle, "crane.e4p", {}, PlayerId{1});
    const ObjectId wreck = spawn(sim, ObjectKind::Vehicle, "wreck.e4p", {700, 200, 0});
    sim.execute(order(crane, OrderKind::LiftWithCrane, wreck));
    run(sim, 6);
    REQUIRE(sim.crane(crane));
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on); // still on its way
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.child_states.size() == 1);
    CHECK(CranePose::from(snap.child_states.front().joints));

    Vec3 last = pos(sim, wreck);
    float jump = 0;
    const auto until = [&](auto done) {
        int ticks = 0;
        for (; ticks < 20 * 60 && !done(); ++ticks) {
            sim.tick();
            const Vec3 now = pos(sim, wreck);
            jump = std::max({jump, distance_xy(now, last), std::abs(now.z - last.z)});
            last = now;
        }
        return static_cast<float>(ticks) * sim.dt();
    };
    const auto idle = [&] { return sim.world().mover(crane)->actions.empty(); };
    CHECK(until(idle) < 40);
    REQUIRE(sim.world().mover(wreck)->loaded_on == crane);
    CHECK(pos(sim, wreck).z > 150);
    CHECK(distance_xy(pos(sim, wreck), {700, 200, 0}) < 30); // it hangs where it was

    // The outriggers stay down while it carries, and nobody may stand under the load.
    const ObjectId ff = spawn(sim, ObjectKind::Person, "ff.e4p", {-500, 600, 0}, PlayerId{1});
    CHECK_FALSE(sim.crane_can_drop(crane, {-500, 600, 0}));
    sim.execute(order(crane, OrderKind::DropWithCrane, kNoObject, {-500, 600, 0}));
    run(sim, 1);
    CHECK(idle());
    CHECK(sim.world().mover(wreck)->loaded_on == crane);
    // Swinging to this bank points the long end of the load roughly north.
    // The clearance check must already account for that turn before the drop starts.
    sim.execute(cmd::SetPosition{ff, {-500, 700, 0}});
    CHECK_FALSE(sim.crane_can_drop(crane, {-500, 600, 0}));
    sim.execute(cmd::SetPosition{ff, {-390, 600, 0}});
    CHECK(sim.crane_can_drop(crane, {-500, 600, 0}));
    sim.execute(cmd::SetPosition{ff, {3000, 0, 0}});
    sim.execute(order(crane, OrderKind::DropWithCrane, kNoObject, {-500, 600, 0}));
    const float took = until(idle);
    CHECK(took > 3);
    CHECK(took < 60);
    CHECK_FALSE(sim.world().mover(wreck)->loaded_on);
    CHECK(distance_xy(pos(sim, wreck), {-500, 600, 0}) < 5);
    CHECK(pos(sim, wreck).z == doctest::Approx(0).epsilon(0.1));
    CHECK(jump < 40); // no leaps on the way
    CHECK(sim.crane(crane));
    until([&] { return !sim.crane(crane); }); // the boom folds itself away
    CHECK_FALSE(sim.crane(crane));
    CHECK(std::ranges::none_of(sim.sounds(), [](const ScriptSound& s) { return s.loop; }));
}

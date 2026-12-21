// A player's Move keeps a running Shoot, Extinguish or Cool going while the person walks
// (docs/sim.md, "Move keeps the action"; SimSetup::move_keeps_action).
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <optional>
#include <string>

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
    model::UnitPrototype cop;
    cop.person = model::PersonPrototype{};
    cop.person->role = 2;
    cop.person->squad_type = 11; // PT_POLICEMEN
    cop.type = 11;
    s.units["cop.e4p"] = cop;
    model::UnitPrototype hydrant;
    hydrant.hydrant = true;
    s.units["hydrant.e4p"] = hydrant;
    s.fire.materials = &materials();
    s.fire.prototypes["crate.e4p"].material = "Wood";
    s.hoses.hose_length = 2000;
    s.combat.aim_time = 0.5f;
    s.combat.instant_hits = true; // every shot hits: the counts below do not depend on luck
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

const Mover& mover(const Simulation& sim, ObjectId id) {
    const Mover* m = sim.world().mover(id);
    REQUIRE(m);
    return *m;
}

// What happened while running.
struct Log {
    int shots = 0;
    std::optional<bool> finished; // how the last Action::Type `watch` of `who` ended
};

Log run(Simulation& sim, float seconds, ObjectId who, Action::Type watch) {
    Log log;
    const auto ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        for (const auto& e : sim.events()) {
            if (const auto* s = std::get_if<event::ShotFired>(&e); s && s->shooter == who) {
                ++log.shots;
            } else if (const auto* f = std::get_if<event::ActionFinished>(&e);
                       f && f->object == who && f->action == watch) {
                log.finished = f->success;
            }
        }
    }
    return log;
}

// A police officer and a sturdy target in range; the officer has started its Shoot.
struct Shooting {
    Simulation sim;
    ObjectId cop, target;

    explicit Shooting(SimSetup s) : sim(std::move(s)) {
        cop = spawn(sim, ObjectKind::Person, "cop.e4p", {0, 0, 0}, PlayerId{1});
        target = spawn(sim, ObjectKind::Person, "", {1200, 0, 0});
        sim.execute(cmd::SetPersonValue{target, PersonValue::MaxHealth, 1e6f});
        sim.execute(cmd::SetPersonValue{target, PersonValue::Health, 1e6f});
        sim.execute(cmd::Shoot{cop, target, ActionInsert::NewList});
        sim.tick();
        REQUIRE_FALSE(mover(sim, cop).actions.empty());
        REQUIRE(mover(sim, cop).actions.front().type == Action::Type::Shoot);
        REQUIRE(mover(sim, cop).actions.front().started); // taking aim
    }
};

} // namespace

TEST_CASE("keep action: a player's move keeps shooting while the officer walks") {
    Shooting t(setup());
    Simulation& sim = t.sim;
    sim.execute(cmd::MoveTo{t.cop, {0, 900, 0}, ActionInsert::NewList, true});
    REQUIRE(mover(sim, t.cop).sustained);
    CHECK(mover(sim, t.cop).sustained->type == Action::Type::Shoot);
    REQUIRE_FALSE(mover(sim, t.cop).actions.empty());
    CHECK(mover(sim, t.cop).actions.front().type == Action::Type::Move);

    // The walk goes on; shots fall at the rate of fire, not once.
    const Vec3 from = pos(sim, t.cop);
    Log log = run(sim, 4, t.cop, Action::Type::Shoot);
    CHECK(distance_xy(pos(sim, t.cop), from) > 150); // at the kept action's slower pace
    CHECK(log.shots >= 2);
    CHECK_FALSE(log.finished);
    Snapshot snap;
    sim.write_snapshot(snap);
    for (const ObjectState& o : snap.objects) {
        if (o.id == t.cop) {
            CHECK(o.sustained == static_cast<std::uint8_t>(static_cast<int>(Action::Type::Shoot) + 1)); // as `action`
        }
    }

    // A new way while walking keeps it too.
    sim.execute(cmd::MoveTo{t.cop, {300, 600, 0}, ActionInsert::NewList, true});
    CHECK(mover(sim, t.cop).sustained);

    // When the walk is over the Shoot comes back to the front and goes on as a Shoot does (it
    // fires once and is done, or fires until the target is down: either way it did not fail).
    log = run(sim, 15, t.cop, Action::Type::Shoot);
    CHECK_FALSE(mover(sim, t.cop).sustained);
    CHECK(distance_xy(pos(sim, t.cop), {300, 600, 0}) < 50);
    CHECK(log.shots >= 1);
    if (log.finished) {
        CHECK(*log.finished);
    } else {
        REQUIRE_FALSE(mover(sim, t.cop).actions.empty());
        CHECK(mover(sim, t.cop).actions.front().type == Action::Type::Shoot);
    }
}

TEST_CASE("keep action: a kept shot ends out of range, on another order, on Stop") {
    SUBCASE("out of range") {
        Shooting t(setup());
        t.sim.execute(cmd::MoveTo{t.cop, {-4000, 0, 0}, ActionInsert::NewList, true});
        const Log log = run(t.sim, 60, t.cop, Action::Type::Shoot);
        REQUIRE(log.finished);
        CHECK_FALSE(*log.finished);
        CHECK_FALSE(mover(t.sim, t.cop).sustained);
        CHECK(distance_xy(pos(t.sim, t.cop), {-4000, 0, 0}) < 50); // the walk went on
    }
    SUBCASE("a script's own move (no keep_action)") {
        Shooting t(setup());
        t.sim.execute(cmd::MoveTo{t.cop, {0, 900, 0}, ActionInsert::NewList, true});
        REQUIRE(mover(t.sim, t.cop).sustained);
        t.sim.execute(cmd::MoveTo{t.cop, {0, -900, 0}, ActionInsert::NewList, false});
        CHECK_FALSE(mover(t.sim, t.cop).sustained);
    }
    SUBCASE("another order") {
        Shooting t(setup());
        t.sim.execute(cmd::MoveTo{t.cop, {0, 900, 0}, ActionInsert::NewList, true});
        REQUIRE(mover(t.sim, t.cop).sustained);
        t.sim.execute(cmd::FistFight{t.cop, t.target, false, ActionInsert::NewList});
        CHECK_FALSE(mover(t.sim, t.cop).sustained);
    }
    SUBCASE("Stop") {
        Shooting t(setup());
        t.sim.execute(cmd::MoveTo{t.cop, {0, 900, 0}, ActionInsert::NewList, true});
        REQUIRE(mover(t.sim, t.cop).sustained);
        t.sim.execute(cmd::StopMovement{t.cop});
        CHECK_FALSE(mover(t.sim, t.cop).sustained);
        const Log log = run(t.sim, 3, t.cop, Action::Type::Shoot);
        CHECK(log.shots == 0);
    }
    SUBCASE("an appended walk leaves the Shoot at the front") {
        Shooting t(setup());
        t.sim.execute(cmd::MoveTo{t.cop, {0, 900, 0}, ActionInsert::Append, true});
        CHECK_FALSE(mover(t.sim, t.cop).sustained);
        CHECK(mover(t.sim, t.cop).actions.front().type == Action::Type::Shoot);
    }
}

TEST_CASE("keep action: the legacy rule cancels the action on every move") {
    SimSetup s = setup();
    s.move_keeps_action = false;
    Shooting t(s);
    t.sim.execute(cmd::MoveTo{t.cop, {0, 900, 0}, ActionInsert::NewList, true});
    CHECK_FALSE(mover(t.sim, t.cop).sustained);
    CHECK(mover(t.sim, t.cop).actions.front().type == Action::Type::Move);
    const Log log = run(t.sim, 4, t.cop, Action::Type::Shoot);
    CHECK(log.shots == 0);
}

TEST_CASE("keep action: a firefighter sprays while walking with the hose") {
    // A grown fire that takes a while to knock down, so the spray is still going when the walk
    // starts (the default balance puts a small fire out in under a second).
    SimSetup s = setup();
    s.fire.params.fire_extinguish_time_scale = 0.05f;
    Simulation sim(s);
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {0, 0, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {300, 0, 0}, PlayerId{1});
    sim.execute(cmd::SetCombat{ff, CombatValue::AutoTarget, 0, {}});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireHose});
    sim.execute(cmd::ConnectHose{ff, hydrant, -1});
    REQUIRE(sim.hose_of(ff) != nullptr);
    sim.execute(cmd::Ignite{crate, {}, 0});
    run(sim, 60, ff, Action::Type::Extinguish);
    REQUIRE(sim.fire().is_burning(crate));
    REQUIRE(sim.hose_of(ff) != nullptr);

    cmd::ExtinguishAction spray;
    spray.object = ff;
    spray.target = crate;
    spray.point = {600, 0, 0};
    spray.agent = Agent::WaterSpray;
    spray.rate = 3.33f;
    spray.insert = ActionInsert::NewList;
    sim.execute(spray);
    REQUIRE_FALSE(mover(sim, ff).actions.empty()); // the order was taken
    const Log sprayed = run(sim, 1, ff, Action::Type::Extinguish);
    INFO("finished: " << std::string(sprayed.finished ? (*sprayed.finished ? "ok" : "failed") : "no"));
    INFO("burning: " << sim.fire().is_burning(crate) << ", MW: " << sim.fire().heat_release(crate));
    REQUIRE_FALSE(mover(sim, ff).actions.empty());
    REQUIRE(mover(sim, ff).actions.front().type == Action::Type::Extinguish);

    SUBCASE("in reach the whole way: it puts the fire out, walking and then standing") {
        sim.execute(cmd::MoveWithHose{ff, {650, 320, 0}, ActionInsert::NewList, true});
        REQUIRE(mover(sim, ff).sustained);
        CHECK(mover(sim, ff).sustained->type == Action::Type::Extinguish);
        bool jets_while_walking = false;
        std::optional<bool> finished;
        for (int i = 0; i < 40; ++i) {
            sim.tick();
            Snapshot snap;
            sim.write_snapshot(snap);
            jets_while_walking = jets_while_walking || (!snap.agent_jets.empty() && mover(sim, ff).speed > 0);
            for (const auto& e : sim.events()) {
                if (const auto* f = std::get_if<event::ActionFinished>(&e);
                    f && f->object == ff && f->action == Action::Type::Extinguish) {
                    finished = f->success;
                }
            }
        }
        CHECK(jets_while_walking);
        const Log log = run(sim, 300, ff, Action::Type::Extinguish);
        if (log.finished) {
            finished = log.finished;
        }
        CHECK_FALSE(sim.fire().is_burning(crate));
        // Done, or back at the front after the walk, cooling what is left of the fire (an
        // Extinguish goes on while the put-out fire could flare up again).
        const Mover& m = mover(sim, ff);
        CHECK(!m.sustained);
        if (finished) {
            CHECK(*finished);
        } else {
            REQUIRE_FALSE(m.actions.empty());
            CHECK(m.actions.front().type == Action::Type::Extinguish);
        }
        CHECK(distance_xy(pos(sim, ff), {650, 320, 0}) < 50);
    }
    SUBCASE("walking out of reach ends it; the walk goes on") {
        sim.execute(cmd::MoveTo{ff, {300, 1500, 0}, ActionInsert::NewList, true});
        REQUIRE(mover(sim, ff).sustained);
        const Log log = run(sim, 30, ff, Action::Type::Extinguish);
        REQUIRE(log.finished);
        CHECK_FALSE(*log.finished);
        CHECK(distance_xy(pos(sim, ff), {300, 1500, 0}) < 50);
        CHECK(sim.fire().is_burning(crate));
    }
}

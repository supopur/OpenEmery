// Actions of mods (custom_action.cpp, docs/sim.md "Actions of mods"): walking up, working,
// and every way of ending, told exactly once.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

struct Told {
    CustomActionEvent event;
    ObjectId unit;
    int user;
};

struct Worker {
    Simulation sim{SimSetup{}};
    ObjectId a, patient;
    std::vector<Told> told;
    int rejected = 0;

    Worker() {
        sim.set_custom_action_handler([this](const Simulation::CustomActionCall& call) {
            told.push_back({call.event, call.unit, call.action->user});
        });
        a = spawn({0, 0, 0});
        patient = spawn({500, 0, 0});
        tick();
    }
    ObjectId spawn(Vec3 at) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "", at, 0, PlayerId{1}});
        sim.execute(cmd::SetCommandable{id, true});
        return id;
    }
    cmd::PushCustomAction action(ObjectId target, float seconds) const {
        cmd::PushCustomAction c;
        c.object = a;
        c.name = "splint";
        c.target = target;
        c.seconds = seconds;
        c.reach = 60;
        c.user = 7;
        return c;
    }
    void tick() {
        sim.tick();
        for (const Event& e : sim.events()) {
            rejected += std::holds_alternative<event::CommandRejected>(e) ? 1 : 0;
        }
    }
    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            tick();
        }
    }
    int count(CustomActionEvent e) const {
        return static_cast<int>(std::ranges::count(told, e, &Told::event));
    }
    bool idle() const { return sim.world().mover(a)->actions.empty(); }
    bool refused(const cmd::PushCustomAction& c) {
        const int before = rejected;
        sim.execute(c);
        tick();
        return rejected == before + 1;
    }
};

} // namespace

TEST_CASE("sim custom action: the unit walks up, works and is told once that it finished") {
    Worker w;
    w.sim.execute(w.action(w.patient, 1.0f));
    REQUIRE(w.sim.current_custom_action(w.a));
    w.run(1200);
    CHECK(w.count(CustomActionEvent::Started) == 1);
    CHECK(w.count(CustomActionEvent::Finished) == 1);
    CHECK(w.count(CustomActionEvent::Cancelled) == 0);
    CHECK(w.told.front().user == 7);
    CHECK(w.idle());
    const World& world = w.sim.world();
    CHECK(distance_xy(world.position(world.slot(w.a)), world.position(world.slot(w.patient))) < 250);
}

TEST_CASE("sim custom action: a new order cancels it exactly once") {
    Worker w;
    w.sim.execute(w.action(w.patient, 100.0f));
    w.run(10);
    w.sim.execute(cmd::MoveTo{w.a, {-500, 0, 0}});
    w.run(20);
    CHECK(w.count(CustomActionEvent::Cancelled) == 1);
    CHECK(w.count(CustomActionEvent::Finished) == 0);
}

TEST_CASE("sim custom action: the target or the unit going away cancels it, also while queued") {
    for (const bool unit_goes : {false, true}) {
        CAPTURE(unit_goes);
        Worker w;
        w.sim.execute(cmd::Wait{w.a, 100, ActionInsert::NewList});
        auto c = w.action(w.patient, 100.0f);
        c.insert = ActionInsert::Append;
        w.sim.execute(c);
        w.run(2);
        w.sim.execute(cmd::Remove{unit_goes ? w.a : w.patient});
        w.run(5);
        CHECK(w.count(CustomActionEvent::Cancelled) == 1);
        CHECK(w.count(CustomActionEvent::Started) == 0);
    }
}

TEST_CASE("sim custom action: without a time it goes on until finished") {
    Worker w;
    w.sim.execute(w.action(kNoObject, 0.0f));
    w.run(300);
    CHECK(w.count(CustomActionEvent::Started) == 1);
    CHECK(w.count(CustomActionEvent::Finished) == 0);
    w.sim.execute(cmd::FinishCustomAction{w.a});
    w.run(2);
    CHECK(w.count(CustomActionEvent::Finished) == 1);
    CHECK(w.idle());
    const int before = w.rejected;
    w.sim.execute(cmd::FinishCustomAction{w.a});
    w.tick();
    CHECK(w.rejected == before + 1);
}

TEST_CASE("sim custom action: an action put in front only interrupts it") {
    Worker w;
    w.sim.execute(w.action(kNoObject, 1.0f));
    w.run(5);
    w.sim.execute(cmd::Wait{w.a, 1, ActionInsert::Insert});
    w.run(600);
    CHECK(w.count(CustomActionEvent::Started) == 1);
    CHECK(w.count(CustomActionEvent::Finished) == 1);
    CHECK(w.count(CustomActionEvent::Cancelled) == 0);
}

TEST_CASE("sim custom action: bad input and players are refused") {
    Worker w;
    auto c = w.action(kNoObject, 1.0f);
    c.name = "";
    CHECK(w.refused(c));
    c.name = "EActionMove";
    CHECK(w.refused(c));
    c = w.action(kNoObject, std::numeric_limits<float>::quiet_NaN());
    CHECK(w.refused(c));
    c = w.action(w.a, 1.0f); // itself as the target
    CHECK(w.refused(c));
    c = w.action(ObjectId{9999}, 1.0f);
    CHECK(w.refused(c));
    const int before = w.rejected;
    w.sim.submit(CommandMessage{PlayerId{1}, w.action(kNoObject, 1.0f)});
    w.tick();
    CHECK(w.rejected == before + 1);
    CHECK(w.idle());
    CHECK(w.told.empty());
}

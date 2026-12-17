// Freeplay callouts (oe::sim::Simulation, sim/callouts.hpp), with methods written in C++.
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup burnable_setup() {
    static const model::FireMaterials kMats{{
        [] {
            model::FireMaterial m;
            m.name = "WoodCrate";
            m.ignition_heat = 2000.0f;
            m.heat_output = 1000.0f;
            m.burn_time = 600.0f;
            m.growth_time = 10.0f;
            m.cooling = 20.0f;
            return m;
        }(),
    }};
    model::FirePrototype crate;
    crate.children.push_back(
        {"FireObject", 1, {0, 0, 0}, 60.0f, 600.0f, "WoodCrate", false, false, std::nullopt});
    SimSetup setup;
    setup.fire.materials = &kMats;
    setup.fire.prototypes["crate.e4p"] = crate;
    return setup;
}

// A simulation whose callout methods are C++ functions, by "Type.Method".
struct Scene {
    Simulation sim{burnable_setup()};
    std::map<std::string, std::function<bool(const Simulation::CalloutCall&)>> methods;
    std::vector<std::string> calls; // "Type.Method" of every method called but Process

    Scene() {
        sim.set_callout_handler([this](const Simulation::CalloutCall& call) {
            const std::string key = call.type + "." + callout_method_name(call.method);
            if (call.method != CalloutMethod::Process) {
                calls.push_back(key);
            }
            const auto it = methods.find(key);
            return it == methods.end() || it->second(call);
        });
        sim.execute(cmd::SetCalloutRule{CalloutRule::Enabled, "", 0, 0, 0, 0});
    }
    void type(const char* name, float weight = 1, const char* category = "") {
        sim.execute(cmd::RegisterCallout{1, name, category, weight, 1});
    }
    void set(std::uint32_t call, CalloutValue value, float a = 0, float b = 0, int integer = 0) {
        sim.execute(cmd::SetCallout{call, value, {}, {}, {}, integer, a, b});
    }
    void place(std::uint32_t call, Vec3 at) {
        sim.execute(cmd::SetCallout{call, CalloutValue::Place, {}, at, {}, 0, 0, 0});
    }
    std::uint32_t start(const char* name) {
        const std::uint32_t id = sim.callouts().next_id();
        sim.execute(cmd::StartCallout{name});
        return id;
    }
    ObjectId spawn(ObjectKind kind, const char* name, Vec3 at, PlayerId owner = kNoPlayer) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{kind, kind == ObjectKind::Object ? "crate.e4p" : name, name, at, 0, owner});
        return id;
    }
    void run(double seconds) {
        const double until = sim.time() + seconds;
        while (sim.time() < until) {
            sim.tick();
        }
    }
    const Callout* call(std::uint32_t id) const { return sim.callouts().find(id); }
};

} // namespace

TEST_CASE("sim callouts: random calls by weight, limits and the seed") {
    auto pick = [] {
        Scene w;
        for (const char* name : {"A", "B", "Never"}) {
            w.methods[std::string(name) + ".OnSetup"] = [&w](const Simulation::CalloutCall& c) {
                w.place(c.call, {100, 0, 0});
                return true;
            };
        }
        w.type("A", 3, "fire");
        w.type("B", 1, "ems");
        w.type("Never", 0);
        w.sim.execute(cmd::SetCalloutRule{CalloutRule::Interval, "", 0, 1, 2, 0});
        w.sim.execute(cmd::SetCalloutRule{CalloutRule::MaxActive, "", 1, 0, 0, 0});
        w.sim.execute(cmd::SetCalloutRule{CalloutRule::Enabled, "", 1, 0, 0, 0});
        std::vector<std::string> types;
        for (int i = 0; i < 100; ++i) {
            w.run(3);
            std::vector<std::uint32_t> ids; // ended calls stay for a while
            for (const auto& [id, c] : w.sim.callouts().calls()) {
                if (c.active()) {
                    types.push_back(c.type);
                    ids.push_back(id);
                }
            }
            CHECK(ids.size() <= 1);
            for (const std::uint32_t id : ids) {
                w.set(id, CalloutValue::End, 0, 0, 1);
            }
            w.run(2);
        }
        return types;
    };
    const std::vector<std::string> first = pick();
    CHECK(first.size() >= 100);
    CHECK(std::count(first.begin(), first.end(), "A") > std::count(first.begin(), first.end(), "B"));
    CHECK(std::count(first.begin(), first.end(), "B") > 0);
    CHECK(std::count(first.begin(), first.end(), "Never") == 0);
    CHECK(pick() == first);
}

TEST_CASE("sim callouts: a category can be switched off and limited") {
    Scene w;
    w.type("A", 1, "fire");
    w.type("B", 1, "fire");
    w.type("C", 1, "ems");
    std::vector<double> weights;
    w.sim.execute(cmd::SetCalloutRule{CalloutRule::CategoryEnabled, "ems", 0, 0, 0, 0});
    w.sim.callouts().eligible(weights);
    CHECK(weights == std::vector<double>{1, 1, 0});
    w.sim.execute(cmd::SetCalloutRule{CalloutRule::CategoryLimit, "fire", 1, 0, 0, 0});
    w.start("A");
    w.sim.callouts().eligible(weights);
    CHECK(weights == std::vector<double>{0, 0, 0});
    w.sim.execute(cmd::SetCalloutRule{CalloutRule::DropScript, "", 0, 0, 0, 1});
    CHECK(w.sim.callouts().empty());
}

TEST_CASE("sim callouts: a refused call takes back what it made") {
    Scene w;
    ObjectId made;
    w.methods["A.OnSetup"] = [&](const Simulation::CalloutCall&) {
        made = w.spawn(ObjectKind::Person, "p", {0, 0, 0});
        return false;
    };
    w.type("A");
    const std::uint32_t id = w.start("A");
    w.run(0.2);
    CHECK(!w.call(id));
    CHECK(made);
    CHECK(!w.sim.world().exists(made));
    CHECK(w.calls == std::vector<std::string>{"A.OnSetup"});

    // Without a place there is no call either.
    w.methods.erase("A.OnSetup");
    const std::uint32_t second = w.start("A");
    w.run(0.2);
    CHECK(!w.call(second));
}

TEST_CASE("sim callouts: revealed at once, after a delay, when a unit comes near or by the script") {
    Scene w;
    float delay = -1;
    bool hide = false;
    w.methods["A.OnSetup"] = [&](const Simulation::CalloutCall& c) {
        w.place(c.call, {0, 0, 0});
        w.sim.execute(cmd::SetCallout{c.call, CalloutValue::Title, {}, {}, "Trouble", 0, 0, 0});
        w.set(c.call, CalloutValue::Worth, 0, 0, 50);
        if (hide) {
            w.set(c.call, CalloutValue::Hide, delay, 0);
        }
        return true;
    };
    w.sim.execute(cmd::RegisterCallout{1, "A", "", 1, 8});

    const std::uint32_t at_once = w.start("A");
    w.run(0.2);
    REQUIRE(w.call(at_once));
    CHECK(w.call(at_once)->phase == CalloutPhase::Revealed);
    REQUIRE(w.sim.freeplay_events().size() == 1);
    CHECK(w.sim.freeplay_events()[0].key == "Trouble");
    CHECK(w.sim.freeplay_events()[0].worth == 50);
    w.set(at_once, CalloutValue::End, 0, 0, 1);
    w.run(0.2);
    CHECK(w.sim.freeplay_events().empty());
    CHECK(w.sim.freeplay_score() == 50);

    hide = true;
    delay = 2;
    const std::uint32_t late = w.start("A");
    w.run(1);
    CHECK(w.call(late)->phase == CalloutPhase::Hidden);
    CHECK(w.sim.freeplay_events().size() == 1); // reported all the same
    w.run(2);
    CHECK(w.call(late)->phase == CalloutPhase::Revealed);
    w.set(late, CalloutValue::End, 0, 0, 0);
    w.run(0.2);
    CHECK(w.sim.freeplay_score() == 0); // a failed call costs its worth

    delay = -1; // neither a delay nor a radius: only the script reveals
    const std::uint32_t near = w.start("A");
    const std::uint32_t scripted = w.start("A");
    w.run(3);
    CHECK(w.call(near)->phase == CalloutPhase::Hidden);
    w.set(near, CalloutValue::Hide, -1, 500);
    w.spawn(ObjectKind::Vehicle, "engine", {400, 0, 0}, kHostPlayer);
    w.run(0.2);
    CHECK(w.call(near)->phase == CalloutPhase::Arrived); // within the arrival radius too
    CHECK(w.call(scripted)->phase == CalloutPhase::Hidden);
    w.set(scripted, CalloutValue::Reveal);
    w.run(0.2);
    CHECK(w.call(scripted)->phase != CalloutPhase::Hidden);
}

TEST_CASE("sim callouts: objectives end the call, and its things are removed afterwards") {
    Scene w;
    ObjectId crate, patient, stranded, thing_of_player, boot;
    std::uint32_t fire = 0, casualty = 0, rescue = 0, task = 0;
    w.methods["A.OnSetup"] = [&](const Simulation::CalloutCall& c) {
        w.place(c.call, {0, 0, 0});
        return true;
    };
    w.methods["A.OnSpawn"] = [&](const Simulation::CalloutCall& c) {
        crate = w.spawn(ObjectKind::Object, "crate", {0, 0, 0});
        patient = w.spawn(ObjectKind::Person, "patient", {3000, 0, 0});
        stranded = w.spawn(ObjectKind::Person, "stranded", {4000, 0, 0});
        thing_of_player = w.spawn(ObjectKind::Person, "hired", {5000, 0, 0}, kHostPlayer);
        boot = w.spawn(ObjectKind::Person, "kept", {6000, 0, 0});
        w.sim.execute(cmd::Ignite{crate, {}, 0.0f});
        w.sim.execute(cmd::InjurePerson{patient, InjuryReason::Unknown});
        auto add = [&](ObjectiveKind kind, ObjectId object) {
            const std::uint32_t id = w.sim.callouts().next_objective_id();
            w.sim.execute(cmd::AddObjective{c.call, kind, object, 0, ""});
            return id;
        };
        fire = add(ObjectiveKind::Fire, crate);
        casualty = add(ObjectiveKind::Casualty, patient);
        rescue = add(ObjectiveKind::Rescue, stranded);
        task = add(ObjectiveKind::Task, {});
        w.sim.execute(cmd::SetCallout{c.call, CalloutValue::KeepObject, boot, {}, {}, 0, 0, 0});
        return true;
    };
    bool success = false;
    w.methods["A.OnEnd"] = [&](const Simulation::CalloutCall& c) {
        success = c.success;
        w.set(c.call, CalloutValue::RemoveSpawned, 2);
        return true;
    };
    w.type("A");
    const std::uint32_t id = w.start("A");
    w.run(1);
    REQUIRE(w.call(id));
    REQUIRE(w.call(id)->objectives.size() == 4);
    REQUIRE(w.sim.fire().is_burning(crate));

    w.sim.execute(cmd::StopBurning{crate, {}});
    w.run(0.2);
    CHECK(w.sim.callouts().objective(fire)->done);
    CHECK(!w.sim.callouts().objective(casualty)->done);

    const ObjectId van = w.spawn(ObjectKind::Vehicle, "van", {3000, 100, 0}, kHostPlayer);
    w.sim.execute(cmd::AddPassenger{van, stranded});
    w.run(0.2);
    CHECK(w.sim.callouts().objective(rescue)->done);

    w.sim.execute(cmd::KillPerson{patient, InjuryReason::Unknown});
    w.run(0.2);
    CHECK(w.sim.callouts().objective(casualty)->failed);
    CHECK(w.call(id)->active());

    w.sim.execute(cmd::CompleteObjective{task, true});
    w.run(0.2);
    REQUIRE(w.call(id));
    CHECK(w.call(id)->phase == CalloutPhase::Ended);
    CHECK(!success); // one objective failed
    CHECK(w.sim.world().exists(crate));

    w.run(3);
    CHECK(!w.sim.world().exists(crate));
    CHECK(!w.sim.world().exists(patient));
    CHECK(w.sim.world().exists(thing_of_player));
    CHECK(w.sim.world().exists(boot));
    CHECK(w.sim.world().exists(stranded)); // still in the player's van
    CHECK(w.call(id));
    w.sim.execute(cmd::Remove{van});
    w.run(31);
    CHECK(!w.sim.world().exists(stranded));
    CHECK(!w.call(id));
}

TEST_CASE("sim callouts: a hidden call is listed with its things unseen, and worsens if ignored") {
    Scene w;
    ObjectId crate, patient;
    w.methods["A.OnSetup"] = [&](const Simulation::CalloutCall& c) {
        w.place(c.call, {0, 0, 0});
        w.set(c.call, CalloutValue::Hide, -1, 0);
        return true;
    };
    w.methods["A.OnSpawn"] = [&](const Simulation::CalloutCall& c) {
        crate = w.spawn(ObjectKind::Object, "crate", {0, 0, 0});
        patient = w.spawn(ObjectKind::Person, "patient", {100, 0, 0});
        w.sim.execute(cmd::Ignite{crate, {}, 0.0f});
        w.sim.execute(cmd::InjurePerson{patient, InjuryReason::Unknown});
        w.sim.execute(cmd::SetPersonValue{patient, PersonValue::InjuredLifeDrain, 0.1f});
        w.sim.execute(cmd::AddObjective{c.call, ObjectiveKind::Fire, crate, 800, ""});
        w.sim.execute(cmd::AddObjective{c.call, ObjectiveKind::Casualty, patient, 0, ""});
        return true;
    };
    const ObjectId neighbour = w.spawn(ObjectKind::Object, "crate", {300, 0, 0}); // not the call's
    w.type("A");
    const std::uint32_t id = w.start("A");
    w.run(1);
    REQUIRE(w.call(id));
    CHECK(w.call(id)->phase == CalloutPhase::Hidden);
    const auto hidden = [&](ObjectId object) {
        return (w.sim.world().flags(w.sim.world().slot(object)) & kHidden) != 0;
    };
    CHECK(hidden(crate));
    CHECK(hidden(patient));
    Snapshot snapshot;
    w.sim.write_snapshot(snapshot);
    CHECK(snapshot.fire_emitters.empty());
    REQUIRE(snapshot.callouts);
    REQUIRE(snapshot.callouts->size() == 1);
    CHECK((*snapshot.callouts)[0].casualties == 1);
    CHECK((*snapshot.callouts)[0].fires == 1);
    CHECK_FALSE((*snapshot.callouts)[0].revealed);
    CHECK((*snapshot.callouts)[0].urgency == CalloutUrgency::Escalating);

    // Ten times as fast: the fire catches the neighbour after about three seconds.
    w.set(id, CalloutValue::Escalation, 10, 0, 1);
    REQUIRE(w.sim.persons().find(patient));
    CHECK(w.sim.persons().find(patient)->injured_drain == doctest::Approx(1.0f)); // ten times 0.1
    w.run(5);
    CHECK(w.sim.fire().is_burning(neighbour));
    CHECK_FALSE(w.sim.fire().is_burning(patient));
    w.sim.write_snapshot(snapshot);
    CHECK((*snapshot.callouts)[0].fires == 2);

    w.set(id, CalloutValue::Urgency, 0, 0, static_cast<int>(CalloutUrgency::Handled));
    w.set(id, CalloutValue::Reveal);
    w.run(1);
    CHECK_FALSE(hidden(crate));
    CHECK_FALSE(hidden(patient));
    w.sim.write_snapshot(snapshot);
    CHECK_FALSE(snapshot.fire_emitters.empty());
    CHECK((*snapshot.callouts)[0].revealed);
    CHECK((*snapshot.callouts)[0].urgency == CalloutUrgency::Handled);

    // With a unit there the casualty bleeds as before.
    w.spawn(ObjectKind::Vehicle, "engine", {400, 0, 0}, kHostPlayer);
    w.run(0.5);
    CHECK(w.call(id)->phase == CalloutPhase::Arrived);
    CHECK(w.sim.persons().find(patient)->injured_drain == doctest::Approx(0.1f));
}

TEST_CASE("sim callouts: only the game changes them, and bad input is refused") {
    Scene w;
    w.sim.submit(CommandMessage{kHostPlayer, cmd::RegisterCallout{1, "A", "", 1, 1}});
    w.sim.submit(CommandMessage{kHostPlayer, cmd::StartCallout{"A"}});
    w.sim.tick();
    CHECK(w.sim.callouts().empty());

    w.sim.execute(cmd::RegisterCallout{1, "", "", 1, 1});
    w.sim.execute(cmd::RegisterCallout{1, std::string(65, 'x'), "", 1, 1});
    CHECK(w.sim.callouts().types().empty());
    for (int i = 0; i < 300; ++i) {
        w.type(("T" + std::to_string(i)).c_str(), std::nanf(""));
    }
    CHECK(w.sim.callouts().types().size() == kMaxCalloutTypes);
    CHECK(w.sim.callouts().types()[0].weight == 0);
    for (int i = 0; i < 100; ++i) {
        w.start("T1");
    }
    CHECK(w.sim.callouts().active_count() == kMaxCallouts);
    w.set(12345, CalloutValue::End);
    w.sim.execute(cmd::CompleteObjective{999, true});
    w.run(0.2);
}

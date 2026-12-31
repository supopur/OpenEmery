// Joint scenes (scene.cpp, docs/sim.md "Joint scenes"): joining, the phases, the part that comes
// off, the script events, refusals and every way of calling it off.
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::SceneDef door_removal() {
    model::SceneDef def;
    def.name = "door_removal";
    def.roles = {{"cut1", model::kEquipShears, {5, 45, 0}, true}, {"cut2", model::kEquipShears, {-45, 45, 0}, true}};
    def.parts = {{"door", model::ScenePart::Kind::Door, {}, 0.66f}};
    const auto phase = [](const char* name, float seconds, const char* clip) {
        model::ScenePhase p;
        p.name = name;
        p.seconds = seconds;
        p.clips = {clip, clip};
        return p;
    };
    model::ScenePhase cut = phase("cut", 1.0f, "usescissors");
    model::ScenePhase lift = phase("lift", 0.5f, "getheavyobj");
    lift.part = 0;
    lift.has_to = true;
    lift.to = {0, 15, 10};
    model::ScenePhase lay = phase("lay", 1.0f, "putheavyobj");
    lay.part = 0;
    lay.has_to = true;
    lay.to = {0, 80, 0};
    lay.lay = true;
    lay.event = "person_out";
    def.phases = {cut, lift, lay};
    return def;
}

SimSetup scene_setup() {
    SimSetup s;
    s.vehicle_sizes["car.e4p"] = {180, 83};
    s.vehicle_sizes["shell.e4p"] = {180, 83};
    s.units["car.e4p"].doors = {{{20, -40, 30}, model::DoorUse::Person, false, "door", "", 1}};
    return s;
}

struct Rescue {
    Simulation sim{scene_setup()};
    ObjectId car, a, b;
    int rejected = 0;
    std::vector<ScriptEvent> heard; // the scenes' script events

    Rescue() {
        sim.set_event_handler([this](const Simulation::EventCall& call) { heard.push_back(call.event); });
        for (const char* name : {"ScenePhase", "SceneEvent", "SceneDone", "SceneCancelled"}) {
            sim.execute(cmd::SubscribeEvent{1, name, "OnScene", {}, {}});
        }
        sim.set_scenes({door_removal()});
        car = spawn_vehicle("car.e4p", {0, 0, 0});
        a = spawn_person({100, -300, 0}, model::kEquipShears);
        b = spawn_person({-100, -300, 0}, model::kEquipShears);
        tick();
    }
    ObjectId spawn_vehicle(const char* prototype, Vec3 at) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, prototype, "", at, 0, kNoPlayer});
        return id;
    }
    ObjectId spawn_person(Vec3 at, std::uint32_t equipment) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "p.e4p", "", at, 0, PlayerId{1}});
        sim.execute(cmd::SetCommandable{id, true});
        if (equipment) {
            sim.execute(cmd::SetEquipment{id, equipment});
        }
        return id;
    }
    void join(ObjectId person, ObjectId vehicle, const char* scene = "door_removal") {
        sim.execute(cmd::JoinScene{person, scene, vehicle});
    }
    void tick() {
        sim.tick();
        for (const Event& e : sim.events()) {
            rejected += std::holds_alternative<event::CommandRejected>(e) ? 1 : 0;
        }
    }
    bool until(const std::function<bool()>& done, int ticks = 1200) {
        for (int i = 0; i < ticks && !done(); ++i) {
            tick();
        }
        return done();
    }
    bool running() const {
        const SceneRun* run = sim.scene_run(car);
        return run && !run->walking;
    }
    bool idle(ObjectId person) const { return sim.world().mover(person)->actions.empty(); }
    bool refused(ObjectId person, ObjectId vehicle, const char* scene = "door_removal") {
        const int before = rejected;
        join(person, vehicle, scene);
        tick();
        return rejected == before + 1;
    }
    bool heard_event(const std::string& name, const std::string& text) const {
        return std::ranges::any_of(heard, [&](const ScriptEvent& e) { return e.name == name && e.text == text; });
    }
    Snapshot snapshot() const {
        Snapshot s;
        sim.write_snapshot(s);
        return s;
    }
};

} // namespace

TEST_CASE("sim scene: two with shears take the door off and scripts hear of it") {
    Rescue r;
    const ObjectId patient = r.spawn_person({0, 500, 0}, 0);
    r.sim.execute(cmd::SetEnclosedPerson{r.car, patient});
    r.sim.submit(CommandMessage{PlayerId{1}, cmd::JoinScene{r.a, "door_removal", r.car}});
    r.tick();
    r.join(r.b, r.car);
    r.tick();
    CHECK(r.rejected == 0);
    REQUIRE(r.sim.scene_run(r.car));
    CHECK(r.sim.scene_run(r.car)->walking);
    CHECK(r.snapshot().scene_actors.empty());
    CHECK(r.sim.removed_parts(r.car) == nullptr);

    REQUIRE(r.until([&] { return r.running(); }));
    const Snapshot started = r.snapshot();
    REQUIRE(started.scene_actors.size() == 2);
    CHECK(started.scene_actors[0].id == r.a);
    CHECK(started.scene_actors[1].id == r.b);
    CHECK(started.scene_actors[0].start == started.scene_actors[1].start);
    CHECK(started.scene_actors[0].start <= started.time);
    REQUIRE(started.animation_names);
    CHECK((*started.animation_names)[started.scene_actors[0].clip] == "usescissors");

    REQUIRE(r.until([&] { return r.sim.scene_done(r.car, "door_removal"); }));
    CHECK(r.sim.scene_run(r.car) == nullptr);
    CHECK(r.idle(r.a));
    CHECK(r.idle(r.b));
    const Snapshot after = r.snapshot();
    CHECK(after.scene_actors.empty());
    REQUIRE(after.vehicle_parts.size() == 1);
    CHECK(after.vehicle_parts[0].id == r.car);
    REQUIRE(after.vehicle_parts[0].parts.size() == 1);
    const RemovedPart& door = after.vehicle_parts[0].parts[0];
    CHECK(door.kind == model::ScenePart::Kind::Door);
    CHECK(door.door == 1);
    CHECK(door.lay);
    CHECK(door.seconds == doctest::Approx(1.0f));
    CHECK(door.start > started.scene_actors[0].start);
    CHECK(door.to_offset.y == doctest::Approx(-80)); // outward: the door is on the right

    CHECK(r.heard_event("ScenePhase", "door_removal"));
    CHECK(r.heard_event("SceneEvent", "person_out"));
    CHECK(r.heard_event("SceneDone", "door_removal"));
    // The engine leaves the trapped where they are: that is the script's.
    CHECK(r.sim.world().mover(r.car)->enclosed_person == patient);
    r.sim.execute(cmd::FreeEnclosedPerson{r.car});
    r.tick();
    CHECK(r.sim.world().mover(r.car)->enclosed_person == kNoObject);
    CHECK((r.sim.world().flags(r.sim.world().slot(patient)) & kHidden) == 0);
    CHECK(r.sim.world().position(r.sim.world().slot(patient)).y < -40);
    CHECK(r.refused(r.a, r.car));
}

TEST_CASE("sim scene: who cannot join is refused") {
    Rescue r;
    const ObjectId bare = r.spawn_person({200, -300, 0}, 0);
    const ObjectId shell = r.spawn_vehicle("shell.e4p", {1000, 0, 0});
    r.tick();
    CHECK(r.refused(bare, r.car));
    CHECK(r.refused(r.a, r.car, "no_such_scene"));
    CHECK(r.refused(r.a, shell)); // no door
    CHECK(r.sim.scene_run(r.car) == nullptr);
    CHECK(r.idle(r.a));
    CHECK(r.sim.scene_refusal("door_removal", r.car, r.a) == nullptr);

    r.join(r.a, r.car);
    r.tick();
    CHECK(r.refused(r.a, r.car)); // already in it
}

TEST_CASE("sim scene: an actor ordered away calls it off and it can be taken up again") {
    Rescue r;
    r.join(r.a, r.car);
    r.join(r.b, r.car);
    REQUIRE(r.until([&] { return r.sim.removed_parts(r.car) != nullptr; }));
    r.sim.execute(cmd::MoveTo{r.a, {600, -600, 0}});
    r.tick();
    CHECK(r.sim.scene_run(r.car) == nullptr);
    CHECK(r.idle(r.b));
    CHECK_FALSE(r.sim.scene_done(r.car, "door_removal"));
    REQUIRE(r.sim.removed_parts(r.car));
    const RemovedPart dropped = r.sim.removed_parts(r.car)->parts.at(0);
    CHECK(dropped.lay);
    CHECK(r.snapshot().scene_actors.empty());

    // The door is off: nothing is left to cut.
    r.sim.execute(cmd::ClearActions{r.a});
    r.join(r.a, r.car);
    r.join(r.b, r.car);
    REQUIRE(r.until([&] { return r.sim.scene_done(r.car, "door_removal"); }));
    REQUIRE(r.sim.removed_parts(r.car));
    CHECK(r.sim.removed_parts(r.car)->parts.at(0) == dropped);
    CHECK(r.heard_event("SceneEvent", "person_out")); // a skipped phase still tells
    CHECK(r.heard_event("SceneCancelled", "door_removal"));
}

TEST_CASE("sim scene: removing the vehicle drops the scene and its parts") {
    Rescue r;
    r.join(r.a, r.car);
    r.join(r.b, r.car);
    REQUIRE(r.until([&] { return r.sim.removed_parts(r.car) != nullptr; }));
    r.sim.execute(cmd::Remove{r.car});
    r.tick();
    CHECK(r.sim.scene_run(r.car) == nullptr);
    CHECK(r.sim.removed_parts(r.car) == nullptr);
    CHECK(r.snapshot().vehicle_parts.empty());
    CHECK(r.snapshot().scene_actors.empty());
    CHECK(r.idle(r.a));
    CHECK(r.idle(r.b));
}

TEST_CASE("sim scene: CancelScene stops those still on their way") {
    Rescue r;
    r.join(r.a, r.car);
    r.tick();
    r.sim.execute(cmd::CancelScene{r.car});
    r.tick();
    CHECK(r.sim.scene_run(r.car) == nullptr);
    CHECK(r.idle(r.a));
    const int before = r.rejected;
    r.sim.execute(cmd::CancelScene{r.car});
    r.tick();
    CHECK(r.rejected == before + 1);
}

TEST_CASE("sim scene: a door that falls off, and the person gets out past it") {
    Rescue r;
    model::SceneDef def = door_removal();
    model::ScenePhase drop = def.phases[1];
    drop.has_to = false;
    drop.fall = true;
    drop.event = "person_out";
    def.phases = {def.phases[0], drop};
    r.sim.set_scenes({def});
    const ObjectId patient = r.spawn_person({0, 500, 0}, 0);
    r.sim.execute(cmd::SetEnclosedPerson{r.car, patient});
    r.join(r.a, r.car);
    r.join(r.b, r.car);
    REQUIRE(r.until([&] { return r.sim.removed_parts(r.car) != nullptr; }));
    const Vec3 at = r.sim.world().position(r.sim.world().slot(r.a));
    REQUIRE(r.until([&] { return r.sim.scene_done(r.car, "door_removal"); }));
    CHECK(r.sim.world().position(r.sim.world().slot(r.a)) == at); // nobody carries
    const RemovedPart door = r.sim.removed_parts(r.car)->parts.at(0);
    CHECK(door.fall);
    CHECK_FALSE(door.lay);
    CHECK(door.to_offset == door.from_offset);
    CHECK(door.to_heading == door.from_heading);
    CHECK(r.heard_event("SceneEvent", "person_out"));
    r.sim.execute(cmd::FreeEnclosedPerson{r.car});
    r.tick();
    CHECK(r.sim.world().position(r.sim.world().slot(patient)).y < -140); // 130 out from the door at -40
}

TEST_CASE("sim scene: a role walks to its stand place and faces the vehicle there") {
    Rescue r;
    model::SceneDef def = door_removal();
    model::ScenePhase step = def.phases[0];
    step.name = "step";
    step.clips = {"", ""};
    step.stand = {Vec3{-60, 200, 0}, std::nullopt};
    model::ScenePhase wait = def.phases[0];
    wait.seconds = 5;
    def.phases = {step, wait};
    r.sim.set_scenes({def});
    r.join(r.a, r.car);
    r.join(r.b, r.car);
    REQUIRE(r.until([&] { return r.running(); }));
    const Vec3 b_at = r.sim.world().position(r.sim.world().slot(r.b));
    const Snapshot walking = r.snapshot();
    REQUIRE(walking.animation_names);
    CHECK((*walking.animation_names)[walking.scene_actors.at(0).clip] == "walk");
    REQUIRE(r.until([&] { return r.sim.scene_run(r.car)->phase == 1; }));
    // Role a is anchored at the door (20, -40): y outward is to the right.
    const Vec3 a_at = r.sim.world().position(r.sim.world().slot(r.a));
    CHECK(a_at.x == doctest::Approx(-40));
    CHECK(a_at.y == doctest::Approx(-240));
    CHECK(r.sim.world().mover(r.a)->heading == doctest::Approx(std::atan2(240.0f, 40.0f)));
    CHECK(r.sim.world().position(r.sim.world().slot(r.b)) == b_at);
    REQUIRE(r.until([&] { return r.sim.scene_done(r.car, "door_removal"); }));
}

TEST_CASE("sim scene: any standing vehicle takes a scene, a moving body does not") {
    Rescue r;
    CHECK(r.sim.scene_refusal("door_removal", r.car, r.a) == nullptr);
    r.sim.execute(cmd::LaunchVehicle{r.car, 500});
    CHECK(r.refused(r.a, r.car));
    r.sim.execute(cmd::ReleaseVehicleBody{r.car});
    CHECK(r.sim.scene_refusal("door_removal", r.car, r.a) == nullptr);
}

TEST_CASE("sim scene: repair puts the parts back") {
    Rescue r;
    r.join(r.a, r.car);
    r.join(r.b, r.car);
    REQUIRE(r.until([&] { return r.sim.scene_done(r.car, "door_removal"); }));
    REQUIRE(r.sim.removed_parts(r.car));
    r.sim.execute(cmd::RepairVehicle{r.car});
    r.tick();
    CHECK(r.sim.removed_parts(r.car) == nullptr);
    CHECK_FALSE(r.sim.scene_done(r.car, "door_removal"));
}

TEST_CASE("sim scene: a part is carried to the other end when something stands in the way") {
    for (const bool blocked : {false, true}) {
        CAPTURE(blocked);
        Rescue r;
        model::SceneDef def;
        def.name = "roof";
        def.roles = {{"one", 0, {48, 64, 0}, false}};
        def.parts = {{"roof", model::ScenePart::Kind::Roof, {}, 0.68f}};
        model::ScenePhase carry;
        carry.name = "carry";
        carry.seconds = 1;
        carry.clips = {""};
        carry.part = 0;
        carry.has_to = true;
        carry.to = {-250, 0, 0};
        carry.lay = true;
        def.phases = {carry};
        r.sim.set_scenes({def});
        if (blocked) {
            r.spawn_vehicle("shell.e4p", {-260, 0, 0});
        }
        r.join(r.a, r.car, "roof");
        REQUIRE(r.until([&] { return r.sim.scene_done(r.car, "roof"); }));
        const VehicleParts* off = r.sim.removed_parts(r.car);
        REQUIRE(off);
        REQUIRE(off->parts.size() == 1);
        CHECK(off->parts[0].to_offset.x == doctest::Approx(blocked ? 250 : -250));
    }
}

TEST_CASE("sim scene: without scenes nothing is told and nobody joins") {
    Rescue r;
    r.sim.set_scenes({});
    CHECK(r.refused(r.a, r.car));
    CHECK(r.idle(r.a));
    CHECK(r.snapshot().vehicle_parts.empty());
    CHECK(r.snapshot().scene_actors.empty());
}

namespace {

// Two with shears kneel by whatever it is for a second.
model::SceneDef tend(model::SceneOn on) {
    model::SceneDef def;
    def.name = "tend";
    def.on = on;
    def.roles = {{"one", model::kEquipShears, {0, 80, 0}, false}, {"two", model::kEquipShears, {0, -80, 0}, false}};
    model::ScenePhase phase;
    phase.name = "work";
    phase.seconds = 1;
    phase.clips = {"treatinjured1", "treatinjured1"};
    def.phases = {phase};
    return def;
}

} // namespace

TEST_CASE("sim scene: two work on a patient, an object or a house") {
    for (const auto& [on, kind] : {std::pair{model::SceneOn::Person, ObjectKind::Person},
                                  std::pair{model::SceneOn::Object, ObjectKind::Object},
                                  std::pair{model::SceneOn::House, ObjectKind::House}}) {
        CAPTURE(static_cast<int>(on));
        Rescue r;
        r.sim.set_scenes({tend(on)});
        const ObjectId thing = r.sim.world().next_id();
        r.sim.execute(cmd::Spawn{kind, "thing.e4p", "", {600, 0, 0}, 0, kNoPlayer});
        r.tick();
        CHECK(r.sim.scene_refusal("tend", r.car, r.a) != nullptr); // a vehicle is none of these
        r.join(r.a, thing, "tend");
        r.join(r.b, thing, "tend");
        REQUIRE(r.until([&] { return r.sim.scene_done(thing, "tend"); }));
        CHECK(r.heard_event("SceneDone", "tend"));
        CHECK(r.idle(r.a));
        CHECK(r.snapshot().vehicle_parts.empty());
    }
}

TEST_CASE("sim scene: a patient who is carried off or dies ends the scene") {
    for (const bool dies : {false, true}) {
        CAPTURE(dies);
        Rescue r;
        r.sim.set_scenes({tend(model::SceneOn::Person)});
        const ObjectId patient = r.spawn_person({600, 0, 0}, 0);
        r.tick();
        r.join(r.a, patient, "tend");
        r.join(r.b, patient, "tend");
        REQUIRE(r.sim.scene_run(patient));
        if (dies) {
            r.sim.execute(cmd::KillPerson{patient});
        } else {
            r.sim.execute(cmd::MoveTo{patient, {1600, 900, 0}});
        }
        REQUIRE(r.until([&] { return r.sim.scene_run(patient) == nullptr; }));
        CHECK(r.heard_event("SceneCancelled", "tend"));
        CHECK_FALSE(r.sim.scene_done(patient, "tend"));
    }
}

TEST_CASE("sim scene: nobody is their own patient") {
    Rescue r;
    r.sim.set_scenes({tend(model::SceneOn::Person)});
    CHECK(r.refused(r.a, r.a, "tend"));
}

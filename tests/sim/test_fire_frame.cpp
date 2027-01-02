// What the viewer draws of the simulation's fire: agent jets in the snapshot and the
// translation of a snapshot into model::FireFrame (docs/presentation.md, "Fire").
#include "oe/sim/fire_frame.hpp"
#include "oe/sim/ladder.hpp"
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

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
    dlk.type = 202;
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

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

Snapshot snapshot(const Simulation& sim) {
    Snapshot s;
    sim.write_snapshot(s);
    return s;
}

const PlaceOf kNoPlaces = [](ObjectId) { return std::nullopt; };

} // namespace

TEST_CASE("fire frame: a hand line puts out a fire and shows a jet while it does") {
    Simulation sim(setup());
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {300, 0, 0});
    sim.execute(cmd::SetCombat{ff, CombatValue::AutoTarget, 0, {}});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::Ignite{crate, {}, 0});
    run(sim, 5);
    REQUIRE(sim.fire().is_burning(crate));
    const Snapshot before = snapshot(sim);
    CHECK(before.agent_jets.empty());
    model::FireFrame burning;
    write_fire_frame(before, kNoPlaces, UINT64_MAX, burning);
    CHECK(burning.emitters.size() == 1); // the crate burns, as a solid
    CHECK(burning.emitters[0].type == model::FireType::Solid);
    CHECK(burning.streams.empty());

    cmd::ExtinguishAction put_out;
    put_out.object = ff;
    put_out.target = crate;
    put_out.point = {600, 0, 0};
    put_out.agent = Agent::WaterSpray;
    put_out.rate = 3.33f;
    put_out.insert = ActionInsert::NewList;
    sim.execute(put_out);
    // A small fire goes out quickly: look at the first ticks of the delivery.
    Snapshot s;
    for (int i = 0; i < 10 && s.agent_jets.empty(); ++i) {
        sim.tick();
        s = snapshot(sim);
    }
    REQUIRE(s.agent_jets.size() == 1);
    const AgentJet& jet = s.agent_jets[0];
    CHECK(jet.source == ff);
    CHECK(jet.agent == Agent::WaterSpray);
    CHECK(jet.mode == ExtinguishMode::Hand);
    CHECK(jet.hits_fire);
    CHECK(jet.flow == doctest::Approx(3.33f));
    CHECK(jet.nozzle.z > 0); // at the hands, not on the ground
    CHECK(jet.target.x == doctest::Approx(600));

    model::FireFrame frame;
    write_fire_frame(s, kNoPlaces, UINT64_MAX, frame);
    REQUIRE(frame.streams.size() == 1);
    CHECK(frame.streams[0].kind == model::AgentKind::Water);
    CHECK(frame.streams[0].spray == doctest::Approx(1));
    CHECK_FALSE(frame.streams[0].monitor);
    CHECK(frame.streams[0].hits_fire);
    CHECK(frame.streams[0].flow > 0.3f);
    CHECK(frame.streams[0].flow < 1);

    // It goes on until the fire is out, then nothing comes out.
    run(sim, 600);
    CHECK_FALSE(sim.fire().is_burning(crate));
    CHECK(snapshot(sim).agent_jets.empty());
}

TEST_CASE("fire frame: ExtinguishAll clears active and fading fire smoke but not placed smoke") {
    for (bool original : {false, true}) {
        CAPTURE(original);
        auto config = setup();
        config.fire.original = original;
        config.fire.params.smoke_decay_time = 2;
        config.fire.params.smoke_emitter_full_soot = 0.1f;
        Simulation sim(config);
        const auto crate = spawn(sim, ObjectKind::Object, "crate.e4p", {});
        cmd::PlaceEffect mist;
        mist.kind = static_cast<std::uint8_t>(model::PlacedKind::Smoke);
        sim.execute(mist);
        sim.execute(cmd::SetFireValue{crate, {}, FireValue::HeatRelease, 2});
        sim.tick();
        sim.execute(cmd::StopBurning{crate, {}});
        const auto stopped = snapshot(sim);
        REQUIRE(stopped.fire_emitters.size() == 1);
        CHECK(stopped.fire_emitters.front().intensity == 0);

        model::FireFrame frame;
        sim.tick();
        const auto fading = snapshot(sim);
        REQUIRE(fading.fire_emitters.size() == 1);
        CHECK(fading.fire_emitters.front().smoke < stopped.fire_emitters.front().smoke);
        write_fire_frame(fading, kNoPlaces, UINT64_MAX, frame);
        REQUIRE(frame.emitters.size() == 1);
        CHECK(frame.emitters.front().smoke > 0);

        const auto other = spawn(sim, ObjectKind::Object, "crate.e4p", {3000, 0, 0});
        sim.execute(cmd::SetFireValue{other, {}, FireValue::HeatRelease, 2});
        sim.tick();
        REQUIRE(snapshot(sim).fire_emitters.size() == 2);
        sim.execute(cmd::ExtinguishAll{});
        const auto cleared = snapshot(sim);
        CHECK(cleared.fire_emitters.empty());
        CHECK(cleared.effects.size() == 1);
        write_fire_frame(cleared, kNoPlaces, UINT64_MAX, frame);
        CHECK(frame.emitters.empty());
        sim.tick();
        CHECK(snapshot(sim).fire_emitters.empty());
    }
}

TEST_CASE("fire frame: cooling a place that does not burn is a jet that hits no fire") {
    Simulation sim(setup());
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {300, 0, 0});
    sim.execute(cmd::SetCombat{ff, CombatValue::AutoTarget, 0, {}});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::CoolAction{ff, crate, Agent::WaterSpray, ExtinguishMode::Hand, 2, ActionInsert::NewList});
    run(sim, 2);
    const Snapshot s = snapshot(sim);
    REQUIRE(s.agent_jets.size() == 1);
    CHECK_FALSE(s.agent_jets[0].hits_fire);
    CHECK(s.agent_jets[0].source == ff);
}

TEST_CASE("fire frame: an idle vehicle monitor targets nearby fires without driving") {
    auto options = setup();
    options.units["monitor"].type = 8; // commandless TLF monitor
    options.fire.params.fire_extinguish_time_scale = 0.001f;
    options.fire.params.cannon_agent = static_cast<float>(Agent::WaterSpray);
    Simulation sim(options);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "monitor", {});
    const auto far = spawn(sim, ObjectKind::Object, "crate.e4p", {1800, 0, 0});
    const auto near = spawn(sim, ObjectKind::Object, "crate.e4p", {0, 900, 0});
    const auto outside = spawn(sim, ObjectKind::Object, "crate.e4p", {-3000, 0, 0});
    for (auto id : {far, near, outside}) {
        sim.execute(cmd::Ignite{id, {}, 0});
    }
    run(sim, 1);
    auto frame = snapshot(sim);
    REQUIRE(frame.agent_jets.size() == 1);
    CHECK(frame.agent_jets[0].source == truck);
    CHECK(frame.agent_jets[0].mode == ExtinguishMode::Cannon);
    CHECK(frame.agent_jets[0].agent == Agent::WaterSpray);
    CHECK(frame.agent_jets[0].target.y == doctest::Approx(900));
    CHECK(frame.agent_jets[0].hits_fire);

    sim.execute(cmd::Wait{truck, 0.5f}); // even an appended order interrupts automatic spraying
    sim.tick();
    CHECK(snapshot(sim).agent_jets.empty());
    sim.execute(cmd::SetHidden{near, true});
    run(sim, 1);
    frame = snapshot(sim);
    REQUIRE(frame.agent_jets.size() == 1);
    CHECK(frame.agent_jets[0].target.x == doctest::Approx(1800));
    sim.execute(cmd::SetCombat{truck, CombatValue::AutoTarget, 0, {}});
    run(sim, 1);
    CHECK(snapshot(sim).agent_jets.empty());
    sim.execute(cmd::SetHidden{far, true});
    sim.execute(cmd::SetCombat{truck, CombatValue::AutoTarget, 1, {}});
    run(sim, 1);
    CHECK(snapshot(sim).agent_jets.empty());
    CHECK(sim.world().mover(truck)->actions.empty());
    CHECK(sim.world().position(sim.world().slot(truck)) == Vec3{});
}

TEST_CASE("fire frame: switching a water cannon on and off controls automatic fire targeting") {
    auto options = setup();
    options.fire.params.fire_extinguish_time_scale = 0.001f;
    Simulation sim(options);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "dlk.e4p", {});
    const auto crate = spawn(sim, ObjectKind::Object, "crate.e4p", {0, 1200, 0});
    sim.execute(cmd::Ignite{crate, {}, 0});
    run(sim, 1);
    CHECK(snapshot(sim).agent_jets.empty());
    cmd::PushLadder toggle;
    toggle.object = truck;
    toggle.op = LadderOp::WaterOn;
    sim.execute(toggle);
    run(sim, 1);
    const auto frame = snapshot(sim);
    REQUIRE(frame.agent_jets.size() == 1);
    CHECK(frame.agent_jets[0].target.y == doctest::Approx(1200));
    CHECK(frame.agent_jets[0].hits_fire);
    toggle.op = LadderOp::WaterOff;
    sim.execute(toggle);
    run(sim, 1);
    CHECK(snapshot(sim).agent_jets.empty());
}

TEST_CASE("fire frame: a ladder's cannon that is switched on sprays ahead, as a monitor") {
    Simulation sim(setup());
    const ObjectId dlk = spawn(sim, ObjectKind::Vehicle, "dlk.e4p", {0, 0, 0});
    CHECK(snapshot(sim).agent_jets.empty());
    cmd::PushLadder on;
    on.object = dlk;
    on.op = LadderOp::WaterOn;
    on.insert = ActionInsert::NewList;
    sim.execute(on);
    run(sim, 1);
    const Snapshot s = snapshot(sim);
    REQUIRE(s.agent_jets.size() == 1);
    CHECK(s.agent_jets[0].source == dlk);
    CHECK(s.agent_jets[0].mode == ExtinguishMode::Cannon);
    CHECK_FALSE(s.agent_jets[0].hits_fire);
    CHECK(s.agent_jets[0].nozzle.z > 100); // on the roof
    model::FireFrame frame;
    write_fire_frame(s, kNoPlaces, UINT64_MAX, frame);
    REQUIRE(frame.streams.size() == 1);
    CHECK(frame.streams[0].monitor);
    CHECK(frame.streams[0].flow == doctest::Approx(1));

    cmd::PushLadder off = on;
    off.op = LadderOp::WaterOff;
    sim.execute(off);
    run(sim, 1);
    CHECK(snapshot(sim).agent_jets.empty());
}

TEST_CASE("fire frame: fire types, agents and the events of one tick") {
    CHECK(fire_type(FireCategory::Building) == model::FireType::Solid);
    CHECK(fire_type(FireCategory::Car) == model::FireType::Plastic);
    CHECK(fire_type(FireCategory::Tree) == model::FireType::Vegetation);
    CHECK(fire_type(FireCategory::Petrol) == model::FireType::Liquid);
    CHECK(fire_type(FireCategory::Gas) == model::FireType::Gas);
    CHECK(agent_kind(Agent::FoamB) == model::AgentKind::Foam);
    CHECK(agent_kind(Agent::PowderD) == model::AgentKind::Powder);
    CHECK(agent_kind(Agent::CO2) == model::AgentKind::CO2);
    CHECK(agent_spray(Agent::WaterJet) == 0);
    CHECK(agent_spray(Agent::WaterSpray) == 1);

    Snapshot s;
    FireEmitter house;
    house.fire = FireId{3};
    house.object = ObjectId{7};
    house.position = {100, 200, 0};
    house.size = 150;
    house.intensity = 0.6f;
    house.smoke = 0.4f;
    house.category = FireCategory::Building;
    house.inside = true;
    FireEmitter tank;
    tank.fire = FireId{9};
    tank.position = {900, 0, 0};
    tank.size = 10; // small: drawn no smaller than a minimum
    tank.category = FireCategory::Oil;
    s.fire_emitters = {house, tank};
    const auto add = [&](Event e) { s.recent_fire_events.push_back({s.recent_fire_events.size() + 1, std::move(e)}); };
    add(event::Exploded{ObjectId{7}, {500, 500, 0}, 600, 1000});
    add(event::Collapsed{ObjectId{7}});
    add(event::Flashover{FireId{3}, ObjectId{7}});
    add(event::FlaredUp{FireId{9}, {}});
    add(event::ThingThrown{ObjectId{1}, ThrowKind::Molotov, {40, 50, 0}});
    add(event::ThingThrown{ObjectId{1}, ThrowKind::Stone, {40, 50, 0}}); // a stone is no fire
    add(event::Collapsed{ObjectId{99}}); // nowhere to be found: dropped

    const PlaceOf place = [](ObjectId id) -> std::optional<EventPlace> {
        if (id == ObjectId{7}) {
            return EventPlace{{100, 200, 0}, 500};
        }
        return std::nullopt;
    };
    model::FireFrame f;
    const std::uint64_t newest = write_fire_frame(s, place, 0, f);
    CHECK(newest == 7);
    REQUIRE(f.emitters.size() == 2);
    CHECK(f.emitters[0].id == 3);
    CHECK(f.emitters[0].type == model::FireType::Solid);
    CHECK(f.emitters[0].inside);
    CHECK(f.emitters[0].intensity == doctest::Approx(0.6f));
    CHECK(f.emitters[0].smoke == doctest::Approx(std::sqrt(0.4f))); // lifted: thin smoke still shows
    CHECK(f.emitters[1].smoke == doctest::Approx(0)); // not burning, no smoke
    CHECK(f.emitters[0].radius == doctest::Approx(150));
    CHECK(f.emitters[1].type == model::FireType::Liquid);
    CHECK(f.emitters[1].radius >= 30);

    REQUIRE(f.events.size() == 5); // the stone and the unplaced collapse left out
    CHECK(f.events[0].kind == model::FireEventKind::Explosion);
    CHECK(f.events[0].position.x == doctest::Approx(500));
    CHECK(f.events[0].radius == doctest::Approx(300)); // half the blast radius
    CHECK(f.events[0].type == model::FireType::Solid);  // what the object burnt as
    CHECK(f.events[1].kind == model::FireEventKind::Collapse);
    CHECK(f.events[1].radius == doctest::Approx(400));
    CHECK(f.events[2].kind == model::FireEventKind::Flashover);
    CHECK(f.events[3].kind == model::FireEventKind::FlareUp);
    CHECK(f.events[3].type == model::FireType::Liquid);
    CHECK(f.events[4].kind == model::FireEventKind::FlareUp); // the molotov
    CHECK(f.events[4].position.x == doctest::Approx(40));

    // Events up to `newest` are not drawn again, newer ones are; emitters always.
    CHECK(write_fire_frame(s, place, newest, f) == 7);
    CHECK(f.events.empty());
    CHECK(f.emitters.size() == 2);
    CHECK(write_fire_frame(s, place, 3, f) == 7);
    REQUIRE(f.events.size() == 2); // the flare-up and the molotov (the stone and the collapse of 99 are left out)
    CHECK(f.events[0].kind == model::FireEventKind::FlareUp);
}

TEST_CASE("fire frame: the snapshot keeps the last fire events, numbered, whatever the frame rate") {
    Simulation sim(setup());
    CHECK(snapshot(sim).recent_fire_events.empty());
    sim.execute(cmd::ExplodeAt{{100, 100, 0}, 1000, 0});
    sim.tick();
    run(sim, 1); // frames that come later still see it
    Snapshot s = snapshot(sim);
    REQUIRE(s.recent_fire_events.size() == 1);
    CHECK(std::holds_alternative<event::Exploded>(s.recent_fire_events[0].event));
    const std::uint64_t first = s.recent_fire_events[0].seq;
    CHECK(first > 0);

    sim.execute(cmd::ExplodeAt{{200, 100, 0}, 1000, 0});
    run(sim, 1);
    s = snapshot(sim);
    REQUIRE(s.recent_fire_events.size() == 2);
    CHECK(s.recent_fire_events[1].seq > first);
    model::FireFrame f;
    // A view that saw the first one draws only the second.
    const std::uint64_t newest = write_fire_frame(s, kNoPlaces, first, f);
    REQUIRE(f.events.size() == 1);
    CHECK(f.events[0].position.x == doctest::Approx(200));
    CHECK(newest == s.recent_fire_events[1].seq);
}

TEST_CASE("fire frame: rotor dust keeps its original location, age and sequence") {
    Snapshot s;
    s.time = 21;
    s.recent_fire_events.push_back({1, event::RotorDust{ObjectId{42}, {}, 1}});
    s.recent_fire_events.push_back({2, event::RotorDust{ObjectId{42}, {300, 200, 80}, 20.25}});
    model::FireFrame frame;
    const auto seen = write_fire_frame(s, kNoPlaces, 0, frame);
    REQUIRE(frame.events.size() == 1);
    const auto& burst = frame.events.front();
    CHECK(burst.kind == model::FireEventKind::RotorDust);
    CHECK(burst.position.z == 80);
    CHECK(burst.source == 42);
    CHECK(burst.age == 0.75f);
    write_fire_frame(s, kNoPlaces, seen, frame);
    CHECK(frame.events.empty());
}

TEST_CASE("fire frame: aircraft water drop plays once across snapshots") {
    Snapshot s;
    s.recent_fire_events.push_back({1, event::AirDrop{{200, 100, 0}}});
    model::FireFrame frame;
    const auto seen = write_fire_frame(s, kNoPlaces, 0, frame);
    REQUIRE(frame.events.size() == 1);
    CHECK(frame.events.front().kind == model::FireEventKind::AirDrop);
    CHECK(frame.events.front().position.x == 200);
    write_fire_frame(s, kNoPlaces, seen, frame);
    CHECK(frame.events.empty());
}

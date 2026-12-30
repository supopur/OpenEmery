// Script sounds, messages and virtual objects in the simulation (oe/sim/sounds.hpp).
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using namespace oe::sim;

namespace {

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* name, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, "", name, at, 0, PlayerId{1}});
    return id;
}

std::uint32_t play(Simulation& sim, bool loop, float length) {
    const std::uint32_t id = sim.next_sound_id();
    sim.execute(cmd::PlaySound{"mod:Audio/a.wav", {10, 20, 0}, true, loop, length, kNoObject});
    return id;
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt() + 0.5f);
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

} // namespace

TEST_CASE("sounds: a helicopter starts, loops in flight and shuts down without duplicating voices") {
    SimSetup setup;
    auto& unit = setup.units["heli"];
    unit.type = 22;
    unit.mover_class = model::MoverClass::Airplane;
    unit.animations = {"start", "fly", "stop", "still"};
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "heli", "", {}, 0, kHostPlayer});
    sim.tick();
    CHECK(sim.sounds().empty());
    sim.execute(cmd::FlyTo{id, {800, 0, 0}});
    sim.tick();
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.sounds.size() == 1);
    const auto start = snapshot.sounds.front();
    CHECK(start.object == id);
    CHECK(start.positional);
    CHECK_FALSE(start.loop);
    CHECK(start.path.ends_with("/Rotor02.wav"));
    REQUIRE(snapshot.child_states.size() == 1);
    CHECK(snapshot.child_states.front().animation == "start");
    REQUIRE(snapshot.recent_fire_events.size() == 1);
    const auto* dust = std::get_if<event::RotorDust>(&snapshot.recent_fire_events.front().event);
    REQUIRE(dust);
    CHECK(dust->aircraft == id);
    CHECK(dust->position == Vec3{});
    SUBCASE("interrupted before liftoff") {
        sim.execute(cmd::ClearActions{id});
        sim.tick();
        CHECK(sim.sounds().empty());
        CHECK(sim.world().anim_state(id).animation == "still");
        return;
    }
    SUBCASE("normal flight") {
        run(sim, 4);
        CHECK(sim.world().anim_state(id).animation == "fly");
        REQUIRE(sim.find_sound(start.id));
        CHECK(sim.find_sound(start.id)->position.z > 15);
        run(sim, 5);
        REQUIRE(sim.sounds().size() == 1);
        const auto loop = sim.sounds().front();
        CHECK(loop.loop);
        CHECK(loop.path.ends_with("/Rotor01.wav"));
        CHECK(loop.id != start.id);
        sim.execute(cmd::FlyTo{id, {1000, 0, 0}});
        run(sim, 2);
        REQUIRE(sim.sound_playing(loop.id));
        CHECK(sim.find_sound(loop.id)->position.x == doctest::Approx(1000));
        sim.execute(cmd::FlyTo{id, {1000, 0, 0}, true});
        for (int i = 0; i < 300 && sim.sound_playing(loop.id); ++i) sim.tick();
        REQUIRE(sim.sounds().size() == 1);
        CHECK(sim.sounds().front().path.ends_with("/Rotor03.wav"));
        CHECK_FALSE(sim.sounds().front().loop);
        sim.write_snapshot(snapshot);
        REQUIRE(snapshot.recent_fire_events.size() == 2);
        const auto* landing = std::get_if<event::RotorDust>(&snapshot.recent_fire_events.back().event);
        REQUIRE(landing);
        CHECK(landing->position.x == doctest::Approx(1000));
        CHECK(landing->position.z == 0);
        CHECK(sim.world().anim_state(id).animation == "stop");
        run(sim, 7);
        CHECK(sim.sounds().empty());
        CHECK(sim.world().anim_state(id).animation == "still");
    }
}

TEST_CASE("sounds: replacement rotor samples control loop entry independently of takeoff") {
    SimSetup setup;
    auto& unit = setup.units["heli"];
    unit.type = 22;
    unit.mover_class = model::MoverClass::Airplane;
    unit.animations = {"start", "fly", "stop", "still"};
    setup.compat.lists["rotor_samples"] = {"mod:up.wav", "mod:cruise.wav", "mod:down.wav"};
    setup.rotor = {4.5f, 1.25f, 0};
    SUBCASE("a missing startup clip does not delay the loop") { setup.rotor.start = 0; }
    SUBCASE("a replacement startup clip outlasts liftoff") {}
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "heli", "", {}, 0, kHostPlayer});
    sim.execute(cmd::FlyTo{id, {800, 0, 0}});
    run(sim, 4);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().loop == (setup.rotor.start == 0));
    CHECK(sim.sounds().front().path == (setup.rotor.start == 0 ? "mod:cruise.wav" : "mod:up.wav"));
    run(sim, 1);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().loop);
    CHECK(sim.sounds().front().length == 1.25f);
    CHECK(sim.sounds().front().path == "mod:cruise.wav");
    sim.execute(cmd::FlyTo{id, {800, 0, 0}, true});
    for (int i = 0; i < 300 && !sim.sounds().empty(); ++i) sim.tick();
    CHECK(sim.sounds().empty());
    CHECK(sim.world().anim_state(id).animation == "stop");
}

TEST_CASE("sounds: technical helicopter hover uses its own loop above 15 units") {
    SimSetup setup;
    auto& unit = setup.units["rescue"];
    unit.type = 102;
    unit.mover_class = model::MoverClass::Airplane;
    setup.units["plane"].mover_class = model::MoverClass::Airplane;
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "rescue", "", {0, 0, 15}, 0, kHostPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "plane", "", {500, 0, 500}, 0, kHostPlayer});
    sim.tick();
    CHECK(sim.sounds().empty());
    sim.execute(cmd::SetPosition{id, {0, 0, 16}});
    sim.tick();
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().path.ends_with("/Thwrotor01.wav"));
    const auto voice = sim.sounds().front().id;
    // A script's stop holds until the rotor has been idle.
    sim.execute(cmd::StopSound{voice});
    sim.tick();
    sim.tick();
    CHECK(sim.sounds().empty());
    sim.execute(cmd::SetPosition{id, {0, 0, 15}});
    sim.tick();
    CHECK(sim.sounds().empty());
    sim.execute(cmd::SetPosition{id, {0, 0, 16}});
    sim.tick();
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().id != voice);
    sim.execute(cmd::Remove{id});
    sim.tick();
    CHECK(sim.sounds().empty());
}

TEST_CASE("sounds: a one-shot ends after its length, a loop plays until stopped") {
    Simulation sim(SimSetup{});
    const std::uint32_t once = play(sim, false, 1.0f);
    const std::uint32_t loop = play(sim, true, 1.0f);
    CHECK(once != 0);
    CHECK(loop == once + 1);
    CHECK(sim.sound_playing(once));
    run(sim, 0.9f);
    CHECK(sim.sound_playing(once));
    run(sim, 0.2f);
    CHECK_FALSE(sim.sound_playing(once));
    CHECK(sim.find_sound(once)); // lingers, so that a view lets it finish
    run(sim, kScriptSoundLinger);
    CHECK_FALSE(sim.find_sound(once));
    run(sim, 5);
    CHECK(sim.sound_playing(loop));
    sim.execute(cmd::StopSound{loop});
    CHECK_FALSE(sim.sound_playing(loop));
    CHECK(sim.sounds().empty());
    sim.execute(cmd::StopSound{loop}); // scripts keep old handles
    CHECK(play(sim, false, 1.0f) == loop + 1);
}

TEST_CASE("sounds: updating an existing loop preserves its position within the sample") {
    Simulation sim(SimSetup{});
    const auto id = play(sim, true, 1);
    run(sim, 2.6f);
    sim.execute(cmd::MoveSound{id, {10, 0, 0}});
    REQUIRE(sim.find_sound(id)->loop);
    sim.execute(cmd::MoveSound{id, {20, 0, 0}, cmd::SoundLoop::Once});
    REQUIRE(sim.find_sound(id));
    CHECK_FALSE(sim.find_sound(id)->loop);
    CHECK(sim.find_sound(id)->position.x == 20);
    run(sim, 0.3f);
    CHECK(sim.sound_playing(id));
    run(sim, 0.2f);
    CHECK_FALSE(sim.sound_playing(id));
    sim.execute(cmd::MoveSound{id, {}, cmd::SoundLoop::Repeat});
    CHECK_FALSE(sim.sound_playing(id));
}

TEST_CASE("sounds: an attached sound follows its object and ends with it") {
    Simulation sim(SimSetup{});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car", {0, 0, 0});
    const std::uint32_t id = play(sim, true, 1.0f);
    sim.execute(cmd::AttachSound{car, id, true});
    CHECK(sim.find_sound(id)->object == car);
    sim.execute(cmd::SetPosition{car, {500, 600, 0}});
    sim.tick();
    CHECK(sim.find_sound(id)->position.x == doctest::Approx(500));
    CHECK(sim.find_sound(id)->position.y == doctest::Approx(600));

    SUBCASE("detached from another object: nothing happens") {
        const ObjectId other = spawn(sim, ObjectKind::Vehicle, "other", {0, 0, 0});
        sim.execute(cmd::AttachSound{other, id, false});
        CHECK(sim.find_sound(id));
    }
    SUBCASE("unattached: the sound ends") {
        sim.execute(cmd::AttachSound{car, id, false});
        CHECK_FALSE(sim.find_sound(id));
    }
    SUBCASE("the object is removed: its looping sound ends") {
        sim.execute(cmd::Remove{car});
        sim.tick();
        CHECK_FALSE(sim.find_sound(id));
    }
}

TEST_CASE("sounds: moved and set in volume; only scripts play them") {
    Simulation sim(SimSetup{});
    const std::uint32_t id = play(sim, true, 1.0f);
    sim.execute(cmd::MoveSound{id, {1, 2, 3}});
    sim.execute(cmd::SetSoundVolume{id, 4.0f});
    CHECK(sim.find_sound(id)->position.z == doctest::Approx(3));
    CHECK(sim.find_sound(id)->volume == doctest::Approx(1));
    sim.execute(CommandMessage{PlayerId{1}, cmd::StopSound{id}});
    CHECK(sim.find_sound(id));
    sim.execute(cmd::PlaySound{"", {}, true, false, 1, kNoObject});
    CHECK(sim.sounds().size() == 1);
}

TEST_CASE("messages: kept in order, the oldest dropped") {
    Simulation sim(SimSetup{});
    for (std::size_t i = 0; i < kKeptMessages + 3; ++i) {
        sim.execute(cmd::ShowMessage{MessageKind::Ticker, kNoObject, std::to_string(i), -1, {1, 0, 0}});
    }
    REQUIRE(sim.messages().size() == kKeptMessages);
    CHECK(sim.messages().front().text == "3");
    CHECK(sim.messages().back().seq == kKeptMessages + 3);
}

TEST_CASE("virtual objects: touched by footprint, named without case") {
    model::Map map;
    model::MapEntity area;
    area.kind = model::MapEntityKind::VirtualObject;
    area.name = "KH_Back";
    area.area.emplace();
    area.area->points = {{0, 0, 0}, {1000, 0, 0}, {1000, 1000, 0}, {0, 1000, 0}};
    map.entities.push_back(area);
    Simulation sim(map, {});
    const ObjectId inside = spawn(sim, ObjectKind::Person, "in", {500, 500, 0});
    const ObjectId outside = spawn(sim, ObjectKind::Person, "out", {3000, 500, 0});
    CHECK(sim.has_virtual_object("kh_back"));
    CHECK_FALSE(sim.has_virtual_object("elsewhere"));
    CHECK(sim.colliding_with_virtual_object(inside, "KH_BACK"));
    CHECK_FALSE(sim.colliding_with_virtual_object(outside, "KH_Back"));
    CHECK_FALSE(sim.colliding_with_virtual_object(inside, "elsewhere"));
    sim.execute(cmd::SetHidden{inside, true});
    CHECK_FALSE(sim.colliding_with_virtual_object(inside, "KH_Back"));
}

TEST_CASE("sounds: closing a vehicle door plays the sound the compat rules name") {
    model::UnitPrototype proto;
    model::UnitDoor door;
    door.name = "door1";
    door.use = model::DoorUse::Equipment;
    proto.doors.push_back(door);
    proto.animations.push_back("ladder");
    SimSetup setup;
    setup.units.emplace("car", proto);
    SUBCASE("a sound is named") { setup.compat.door_close_sound = "mod:sounds/door.wav"; }
    SUBCASE("none named: the door is silent") {}
    const std::string close = setup.compat.door_close_sound;
    Simulation sim(setup);
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "car", {}, 0, PlayerId{1}});
    sim.execute(cmd::PlayDoorAnimation{car, "ladder", false, 0.05f, {}});
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK(sim.sounds().empty());

    sim.execute(cmd::PlayDoorAnimation{car, "door1", true, 0.05f, {}});
    for (int i = 0; i < 4; ++i) sim.tick();
    sim.execute(cmd::PlayDoorAnimation{car, "door1", false, 0.05f, {}});
    bool played = false;
    for (int i = 0; i < 4; ++i) {
        sim.tick();
        for (const ScriptSound& s : sim.sounds()) {
            CHECK(s.path == close);
            played = true;
        }
    }
    CHECK(played == !close.empty());
}

TEST_CASE("sounds: an unplaced helper owns a loop without moving its source") {
    Simulation sim(SimSetup{});
    const auto helper = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "helper", {}, 0, kNoPlayer, true});
    const auto id = play(sim, true, 1);
    sim.execute(cmd::AttachSound{helper, id, true});
    CHECK(sim.find_sound(id)->position.x == 10);
    sim.tick();
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.sounds.size() == 1);
    CHECK_FALSE(snapshot.sounds.front().object);
    CHECK(snapshot.sounds.front().position.y == 20);
    sim.execute(cmd::MoveSound{id, {500, 300, 0}});
    sim.tick();
    CHECK(sim.find_sound(id)->position.x == 500);
    sim.execute(cmd::Remove{helper});
    sim.tick();
    CHECK_FALSE(sim.find_sound(id));
}

TEST_CASE("sounds: hiding an object ends its attached loops only") {
    Simulation sim(SimSetup{});
    const auto alarm = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "", "alarm", {}, 0, kNoPlayer});
    const auto loop = play(sim, true, 1), once = play(sim, false, 5), other = play(sim, true, 1);
    sim.execute(cmd::AttachSound{alarm, loop, true});
    sim.execute(cmd::AttachSound{alarm, once, true});
    sim.execute(cmd::SetHidden{alarm, true});
    CHECK_FALSE(sim.find_sound(loop));
    CHECK(sim.find_sound(once));
    CHECK(sim.find_sound(other));
    // A loop given to something already hidden plays: scripts use hidden helpers for that.
    const auto helper = play(sim, true, 1);
    sim.execute(cmd::AttachSound{alarm, helper, true});
    sim.execute(cmd::SetHidden{alarm, true});
    CHECK(sim.find_sound(helper));
}

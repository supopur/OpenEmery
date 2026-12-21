// Script event bus (oe::sim::EventBus) and Simulation engine events.
#include "sim_test_maps.hpp"
#include "oe/model/map.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/events.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/tags.hpp"
#include "oe/sim/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::sim;

TEST_CASE("sim events: dispatch order, object and tag filters") {
    EventBus bus;

    const ObjectId a{1};
    const ObjectId b{2};
    const auto tags = [&](ObjectId o, const std::string& t) { return o == a && t == "mod.fire"; };

    const std::uint32_t s_all = bus.subscribe({0, 1, "Hit", "All", {}, {}});
    const std::uint32_t s_obj = bus.subscribe({0, 1, "Hit", "ObjB", b, {}});
    const std::uint32_t s_tag = bus.subscribe({0, 1, "Hit", "TagFire", {}, "mod.fire"});
    CHECK(s_all < s_obj);
    CHECK(s_obj < s_tag);

    bus.raise({"Hit", a, {}, 10, 0, 0.0f, "first", 0});
    bus.raise({"Hit", b, {}, 20, 0, 0.0f, "second", 0});

    std::vector<std::string> log;
    const std::size_t deferred = bus.dispatch(1, tags, [&](const EventSubscription& sub, const ScriptEvent& ev) {
        log.push_back(sub.callback + ":" + std::to_string(ev.user) + ":" + ev.text);
    });
    CHECK(deferred == 0);
    REQUIRE(log.size() == 4);
    CHECK(log[0] == "All:10:first");
    CHECK(log[1] == "TagFire:10:first");
    CHECK(log[2] == "All:20:second");
    CHECK(log[3] == "ObjB:20:second");
}

TEST_CASE("sim events: unsubscribe inside handler stops remaining handlers") {
    EventBus bus;
    const auto tags = [](ObjectId, const std::string&) { return false; };

    const std::uint32_t s1 = bus.subscribe({0, 1, "Ping", "First", {}, {}});
    const std::uint32_t s2 = bus.subscribe({0, 1, "Ping", "Second", {}, {}});
    const std::uint32_t s3 = bus.subscribe({0, 1, "Ping", "Third", {}, {}});

    bus.raise({"Ping", {}, {}, 1, 0, 0.0f, {}, 0});
    std::vector<std::uint32_t> ran;
    bus.dispatch(1, tags, [&](const EventSubscription& sub, const ScriptEvent&) {
        ran.push_back(sub.id);
        if (sub.id == s1) {
            CHECK(bus.unsubscribe(s2));
        }
    });
    REQUIRE(ran.size() == 2);
    CHECK(ran[0] == s1);
    CHECK(ran[1] == s3);
    CHECK(bus.find(s2) == nullptr);
}

TEST_CASE("sim events: handler-raised events dispatch next tick and stop at depth limit") {
    EventBus bus;
    const auto tags = [](ObjectId, const std::string&) { return false; };

    bus.subscribe({0, 1, "Chain", "Step", {}, {}});
    bus.raise({"Chain", {}, {}, 0, 0, 0.0f, {}, 0});

    std::vector<std::uint16_t> depths;
    for (std::uint64_t tick = 1; tick <= 20; ++tick) {
        bus.dispatch(tick, tags, [&](const EventSubscription&, const ScriptEvent& ev) {
            depths.push_back(ev.depth);
            bus.raise({"Chain", {}, {}, ev.user + 1, 0, 0.0f, {}, 0});
        });
    }
    REQUIRE(depths.size() == kMaxEventDepth);
    for (std::uint16_t i = 0; i < kMaxEventDepth; ++i) {
        CHECK(depths[i] == i);
    }
    CHECK(bus.depth_limit_hit());
}

TEST_CASE("sim events: overflow defers excess events to next tick") {
    EventBus bus;
    const auto tags = [](ObjectId, const std::string&) { return false; };

    bus.subscribe({0, 1, "Flood", "OnFlood", {}, {}});
    const std::size_t total = kMaxEventsPerTick + 5;
    for (std::size_t i = 0; i < total; ++i) {
        bus.raise({"Flood", {}, {}, static_cast<std::int32_t>(i), 0, 0.0f, {}, 0});
    }

    std::vector<std::int32_t> seen;
    const std::size_t d1 = bus.dispatch(1, tags, [&](const EventSubscription&, const ScriptEvent& ev) {
        seen.push_back(ev.user);
    });
    CHECK(d1 == 5);
    CHECK(seen.size() == kMaxEventsPerTick);

    const std::size_t d2 = bus.dispatch(2, tags, [&](const EventSubscription&, const ScriptEvent& ev) {
        seen.push_back(ev.user);
    });
    CHECK(d2 == 0);
    REQUIRE(seen.size() == total);
    CHECK(seen.front() == 0);
    CHECK(seen.back() == static_cast<std::int32_t>(total - 1));
}

TEST_CASE("sim events: subscriptions bound to an object die with it") {
    World world;
    World::ObjectSpec spec;
    spec.kind = ObjectKind::Vehicle;
    spec.name = "V1";
    spec.prototype = "v";
    const ObjectId obj = world.create(spec);
    const std::uint32_t bound = world.events().subscribe({0, 1, "FireStarted", "OnFire", obj, {}});
    const std::uint32_t global = world.events().subscribe({0, 1, "FireStarted", "OnAnyFire", {}, {}});
    CHECK(world.events().subscription_count(obj) == 1);

    REQUIRE(world.remove(obj));
    CHECK(world.events().find(bound) == nullptr);
    CHECK(world.events().find(global) != nullptr);
    CHECK(world.events().subscription_count(obj) == 0);
}

TEST_CASE("sim events: engine events for creation, removal, fire, injury, death and virtual areas") {
    model::Map map = test::flat_map();
    model::MapEntity area;
    area.kind = model::MapEntityKind::VirtualObject;
    area.name = "zone_a";
    area.area = model::MapPolygon{{{-50, -50, 0}, {50, -50, 0}, {50, 50, 0}, {-50, 50, 0}}, {}, {}};
    map.entities.push_back(area);

    Simulation sim(map, SimSetup{});

    std::vector<std::string> got;
    sim.set_event_handler([&](const Simulation::EventCall& call) {
        got.push_back(call.event.name + ":" + std::to_string(call.event.object.value) + ":" + call.event.text);
    });

    for (const char* ev : {"ObjectCreated", "ObjectRemoved", "FireStarted", "FireExtinguished",
                           "EnteredArea", "LeftArea", "Damaged", "Died"}) {
        sim.execute(cmd::SubscribeEvent{1, ev, "OnEv", {}, {}});
    }

    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P1", {0, 0, 0}, 0, kHostPlayer});
    sim.tick();

    REQUIRE(sim.world().size() == 1);
    const ObjectId pid = sim.world().id(0);
    const std::string pstr = std::to_string(pid.value);
    CHECK(std::find(got.begin(), got.end(), "ObjectCreated:" + pstr + ":") != got.end());
    CHECK(std::find(got.begin(), got.end(), "EnteredArea:" + pstr + ":zone_a") != got.end());

    // Move out of virtual area.
    got.clear();
    sim.execute(cmd::SetPosition{pid, {200, 0, 0}});
    sim.tick();
    CHECK(std::find(got.begin(), got.end(), "LeftArea:" + pstr + ":zone_a") != got.end());

    // Ignite and extinguish.
    got.clear();
    sim.execute(cmd::Ignite{pid, {}});
    sim.tick();
    CHECK(std::find(got.begin(), got.end(), "FireStarted:" + pstr + ":") != got.end());

    got.clear();
    sim.execute(cmd::StopBurning{pid, {}});
    sim.tick();
    CHECK(std::find(got.begin(), got.end(), "FireExtinguished:" + pstr + ":") != got.end());

    // Damage and kill.
    got.clear();
    sim.execute(cmd::HurtPerson{pid, InjuryReason::Shot, 20.0f});
    sim.execute(cmd::KillPerson{pid, InjuryReason::Shot});
    sim.tick();
    CHECK(std::find(got.begin(), got.end(), "Damaged:" + pstr + ":") != got.end());
    CHECK(std::find(got.begin(), got.end(), "Died:" + pstr + ":") != got.end());

    // Remove object.
    got.clear();
    sim.execute(cmd::Remove{pid});
    sim.tick();
    CHECK(std::find(got.begin(), got.end(), "ObjectRemoved:" + pstr + ":") != got.end());
}

TEST_CASE("sim events: a paused tick dispatches events of the commands it applied") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P1", {0, 0, 0}, 0, kHostPlayer});
    sim.tick();
    const ObjectId pid = sim.world().id(0);

    std::vector<std::string> got;
    sim.set_event_handler([&](const Simulation::EventCall& call) { got.push_back(call.event.name); });
    for (const char* ev : {"ObjectCreated", "Deselected"}) {
        sim.execute(cmd::SubscribeEvent{1, ev, "OnEv", {}, {}});
    }
    sim.execute(cmd::SetGameSpeed{0});
    sim.tick();
    got.clear();

    // Paused: the spawn's event is not lost; deselecting what was never selected raises nothing.
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "P2", {10, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::SetSelected{pid, false});
    sim.tick();
    CHECK(std::count(got.begin(), got.end(), "ObjectCreated") == 1);
    CHECK(std::count(got.begin(), got.end(), "Deselected") == 0);

    got.clear();
    sim.execute(cmd::SetSelected{pid, true});
    sim.execute(cmd::SetSelected{pid, false});
    sim.tick();
    CHECK(std::count(got.begin(), got.end(), "Deselected") == 1);
}

TEST_CASE("sim selection: a player selects only player units and downed persons") {
    SimSetup setup;
    model::UnitPrototype fire_engine; // a squad vehicle
    fire_engine.type = 8;
    fire_engine.wheels = 4;
    setup.units["engine"] = fire_engine;
    model::UnitPrototype gtf = fire_engine; // the base game's GTF: type 200 with wheels
    gtf.type = 200;
    setup.units["gtf"] = gtf;
    model::UnitPrototype kh_standpipe; // KH's standpipe: type 200, no wheels
    kh_standpipe.type = 200;
    setup.units["kh_standpipe"] = kh_standpipe;
    model::UnitPrototype desk; // KH's dispatch desk: type 7, no wheels
    desk.type = 7;
    setup.units["desk"] = desk;
    model::UnitPrototype getaway = fire_engine;
    getaway.type = 19; // VT_POLICE_GETAWAY
    setup.units["getaway"] = getaway;
    Simulation sim(setup);
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "engine", "engine", {0, 500, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "gtf", "gtf", {300, 500, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "kh_standpipe", "kh_standpipe", {600, 500, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "desk", "desk", {900, 500, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "getaway", "getaway", {1200, 500, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "ff", "own", {0, 0, 0}, 0, kHostPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "civ", "civilian", {200, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "parked", {400, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Object, "standpipe", "standpipe", {700, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "pol", "crew", {900, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Person, "civ", "hurt", {1100, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car", "scripted", {1300, 0, 0}, 0, kNoPlayer});
    sim.tick();
    const auto named = [&](const char* name) {
        for (std::uint32_t s = 0; s < sim.world().size(); ++s) {
            if (sim.world().name(s) == name) {
                return sim.world().id(s);
            }
        }
        return ObjectId{};
    };
    sim.execute(cmd::SetPersonValue{named("crew"), PersonValue::Role, 2.0f}); // a squad person
    sim.execute(cmd::InjurePerson{named("hurt"), InjuryReason::Shot});
    sim.execute(cmd::SetCommandable{named("scripted"), true});
    sim.tick();

    const auto select = [&](const char* name) {
        const ObjectId id = named(name);
        REQUIRE(id);
        sim.execute(CommandMessage{kHostPlayer, cmd::SetSelected{id, true}});
        return sim.is_selected(id, kHostPlayer);
    };
    CHECK(select("own"));
    CHECK(select("crew"));
    CHECK(select("scripted"));
    CHECK(select("hurt")); // downed: to see its health
    CHECK_FALSE(select("civilian"));
    CHECK_FALSE(select("parked"));
    CHECK_FALSE(select("standpipe"));
    CHECK(select("engine"));
    CHECK(select("gtf"));
    CHECK(select("desk"));
    CHECK_FALSE(select("kh_standpipe"));
    CHECK_FALSE(select("getaway"));

    // The snapshot tells the client which are player units.
    Snapshot snap;
    sim.write_snapshot(snap);
    const auto flagged = [&](const char* name) {
        const ObjectState* o = snap.find(named(name));
        return o && (o->flags & kPlayerUnit) != 0;
    };
    REQUIRE(snap.find(named("engine")));
    CHECK(snap.find(named("engine"))->vehicle_type == 8);
    sim.execute(cmd::SetVehicleRole{named("engine"), 24});
    sim.write_snapshot(snap);
    REQUIRE(snap.find(named("engine")));
    CHECK(snap.find(named("engine"))->vehicle_type == 24);
    CHECK(flagged("own"));
    CHECK(flagged("crew"));
    CHECK_FALSE(flagged("civilian"));
    CHECK_FALSE(flagged("parked"));
    CHECK(sim.selectable_by(kSystemPlayer, named("parked"))); // the game's scripts may
}

TEST_CASE("sim selection: player departure and object removal clear only their own selections") {
    Simulation sim(SimSetup{});
    const auto a = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "one", {}, 0, kHostPlayer});
    const auto b = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "p", "two", {}, 0, kHostPlayer});
    const PlayerId guest{63};
    sim.execute(cmd::SetSelected{a, true});
    sim.execute(cmd::SetSelected{b, true});
    sim.set_script_player(guest);
    sim.execute(cmd::SetSelected{b, true});
    sim.set_script_player(kNoPlayer);
    sim.remove_player(kHostPlayer);
    CHECK_FALSE(sim.is_selected(a, kNoPlayer));
    CHECK_FALSE(sim.is_selected(b, kHostPlayer));
    CHECK(sim.is_selected(b, guest));
    Snapshot snap;
    sim.write_player(guest, {}, snap);
    REQUIRE(snap.selected.size() == 1);
    CHECK(snap.selected.front() == b);
    sim.execute(cmd::Remove{b});
    CHECK_FALSE(sim.is_selected(b, guest));
    sim.write_player(guest, {}, snap);
    CHECK(snap.selected.empty());
}

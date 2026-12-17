// The protocol (docs/multiplayer.md): messages, the transport and the state's deltas.

#include "oe/net/protocol.hpp"
#include "oe/net/replication.hpp"
#include "oe/net/transport.hpp"
#include "oe/sim/timers.hpp"
#include "oe/sim/events.hpp"
#include "oe/sim/vec.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <doctest/doctest.h>

#include <limits>

using namespace oe;
using namespace oe::net;

namespace {

Bytes whole(const SharedState& state) {
    Bytes out;
    write_shared(nullptr, state, out);
    return out;
}

// The payload of a State message: both parts.
Bytes payload(const SharedState* base, const SharedState& next, const sim::Snapshot* player_base,
              const sim::Snapshot& player, const sim::NavigatorState& navigator) {
    Bytes out;
    write_shared(base, next, out);
    write_player(player_base, player_base ? &navigator : nullptr, player, navigator, out);
    return out;
}

sim::ObjectState mover(std::uint32_t id, float x) {
    sim::ObjectState s;
    s.id = sim::ObjectId{id};
    s.position = {x, 2, 3};
    s.flags = sim::kUpright;
    s.heading = x * 0.01f;
    s.rotation = sim::rotation_z(s.heading);
    return s;
}

SharedState sample() {
    SharedState s;
    sim::Snapshot& snap = s.snapshot;
    snap.tick = 7;
    snap.time = 0.35;
    snap.money = 5000;
    snap.objects = {mover(3, 10), mover(9, 20), mover(1000, 30)};
    snap.objects[2].flags = 0; // tipped over: its rotation is its own
    snap.objects[2].rotation = sim::rotation_z(1.5f);
    snap.events = {sim::event::Spawned{sim::ObjectId{3}},
                   sim::event::CommandRejected{sim::PlayerId{2}, 4, "not yours"},
                   sim::event::ActionTag{sim::ObjectId{9}, "tag"}};
    snap.spawned = {{sim::ObjectId{9}, "mod:a.e4p", "a", true}};
    snap.lights = {{sim::ObjectId{3}, 5, {}, {1, 2}}};
    snap.fire_emitters.push_back({sim::FireId{4}, sim::ObjectId{12}, {1, 1, 1}, 200, 0.5f, 0.2f, 1.5f});
    snap.hoses.push_back({1, sim::ObjectId{9}, sim::ObjectId{3}, 0, {}, {1, 2, 3}, {{4, 5, 6}}, true});
    snap.sounds.push_back({2, "mod:Audio/a.wav", {1, 2, 3}, {}, true, true, 0.5f, 2, 3});
    snap.recent_fire_events = {{1, sim::event::Exploded{{}, {1, 2, 3}, 100, 50}}};
    snap.animation_names =
        std::make_shared<const std::vector<std::string>>(std::vector<std::string>{"", "wave"});
    WorldObject house;
    house.id = sim::ObjectId{12};
    house.kind = sim::ObjectKind::House;
    house.position = {100, 200, 0};
    house.prototype = "mod:house.e4p";
    WorldObject car;
    car.id = sim::ObjectId{3};
    car.kind = sim::ObjectKind::Vehicle;
    car.moves = true;
    car.name = "car";
    s.objects = std::make_shared<const ObjectList>(ObjectList{car, house});
    return s;
}

} // namespace

TEST_CASE("net: client messages survive encoding") {
    const ClientMessage messages[] = {
        Hello{kProtocolVersion, "Anna"},
        SendCommand{true, {sim::kSystemPlayer, sim::cmd::MoveTo{sim::ObjectId{5}, {1, 2, 3}}}},
        Order{{sim::ObjectId{1}, sim::ObjectId{2}},
              "MoveTo",
              {sim::ObjectId{7}, {1, 2, 3}, true, {4, 5, 6}},
              false,
              kLeftCtrl},
        CallUnit{"RTW", 2, true},
        Control{ControlKind::TimeScale, 4.0},
        NavigatorReport{true, false, "HLF"},
    };
    for (const ClientMessage& message : messages) {
        const Bytes bytes = encode(message);
        const auto back = decode_client(bytes);
        REQUIRE(back);
        CHECK(back->index() == message.index());
        CHECK(encode(*back) == bytes);
        for (std::size_t n = 0; n < bytes.size(); ++n) {
            CHECK_FALSE(decode_client(ByteView(bytes).first(n)));
        }
        Bytes longer = bytes;
        longer.push_back(0);
        CHECK_FALSE(decode_client(longer));
    }
}

TEST_CASE("net: a server refuses what a client should not send") {
    CHECK_FALSE(decode_client(Bytes{}));
    CHECK_FALSE(decode_client(Bytes{200}));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(decode_client(encode(ClientMessage{SpawnSquad{{nan, 0, 0}, false, false}})));
    CHECK_FALSE(decode_client(encode(ClientMessage{
        SendCommand{false, {sim::kNoPlayer, sim::cmd::MoveTo{sim::ObjectId{5}, {nan, 0, 0}}}}})));
    // A list that claims more items than the message holds.
    Bytes order = encode(ClientMessage{RequestCommandBar{{sim::ObjectId{1}}}});
    order[1] = 0xff;
    order.push_back(0xff);
    order.push_back(0x7f);
    CHECK_FALSE(decode_client(order));
}

TEST_CASE("net: the local connection delivers whole messages in order") {
    auto [a, b] = make_local_connection();
    CHECK(a->send({1, 2}));
    CHECK(a->send({3}));
    CHECK(a->unread() == 2);
    CHECK(b->unread() == 0);
    auto first = b->receive();
    REQUIRE(first);
    CHECK(first->data == Bytes{1, 2});
    CHECK(a->unread() == 1);
    a->close();
    CHECK_FALSE(b->open());
    CHECK_FALSE(b->send({4}));
    auto second = b->receive(); // sent before the close
    REQUIRE(second);
    CHECK(second->data == Bytes{3});
    CHECK_FALSE(b->receive());
}

TEST_CASE("net: destroying an end of a local connection closes it") {
    auto [a, b] = make_local_connection();
    a.reset();
    CHECK_FALSE(b->open());
}

TEST_CASE("net: a state arrives whole and then as its changes") {
    const SharedState first = sample();
    sim::Snapshot player;
    player.groups[0] = {sim::ObjectId{3}};
    player.selected = {sim::ObjectId{9}};
    player.messages.push_back({1, sim::MessageKind::Ticker, {}, "hello", -1, {1, 1, 1}});
    sim::NavigatorState navigator;
    navigator.hidden = true;

    SharedState client;
    sim::NavigatorState client_navigator;
    std::vector<sim::ObjectId> changed;
    const Bytes full = payload(nullptr, first, nullptr, player, navigator);
    REQUIRE(read_state(full, true, client, client_navigator, &changed));
    CHECK(whole(client) == whole(first));
    CHECK(*client.objects == *first.objects);
    CHECK(client.snapshot.selected == player.selected);
    CHECK(client.snapshot.groups == player.groups);
    CHECK(client.snapshot.messages == player.messages);
    CHECK(client_navigator == navigator);
    CHECK(client.snapshot.objects[1].rotation == first.snapshot.objects[1].rotation);
    CHECK(changed.size() == 2);

    SharedState second = first;
    second.snapshot.tick = 8;
    second.snapshot.objects[0] = mover(3, 11);                          // moved
    second.snapshot.objects.erase(second.snapshot.objects.begin() + 1); // gone
    second.snapshot.objects.push_back(mover(1001, 40));                 // new
    second.snapshot.events.clear();
    second.snapshot.spawned.clear();
    second.snapshot.lights = {{sim::ObjectId{3}, 1, {}, {}}, {sim::ObjectId{8}, 2, {}, {}}};
    second.snapshot.lights[1].on_groups = {"stage2", "ta_left"};
    second.snapshot.lights[1].beacons = {{"roof", false, 0, true, -30, 30, true, 90, true, 12.5}};
    second.snapshot.lights[1].sync = 2;
    second.snapshot.recent_fire_events.push_back({2, sim::event::Collapsed{sim::ObjectId{12}}});
    ObjectList objects = *first.objects;
    objects[1].flags = sim::kHidden; // the house
    second.objects = std::make_shared<const ObjectList>(objects);

    changed.clear();
    const Bytes delta = payload(&first, second, &player, player, navigator);
    CHECK(delta.size() < full.size());
    // Nothing changed: the clock, the counters and one byte per list.
    CHECK(payload(&second, second, &player, player, navigator).size() < delta.size() / 2);
    REQUIRE(read_state(delta, false, client, client_navigator, &changed));
    CHECK(whole(client) == whole(second));
    CHECK(*client.objects == *second.objects);
    CHECK(client.snapshot.lights == second.snapshot.lights);
    CHECK(client.snapshot.selected == player.selected); // unchanged, not sent again
    CHECK(changed == std::vector<sim::ObjectId>{sim::ObjectId{12}});

    // A join replaces whatever was there.
    changed.clear();
    REQUIRE(read_state(payload(nullptr, first, nullptr, player, navigator), true, client, client_navigator,
                       &changed));
    CHECK(whole(client) == whole(first));
}

TEST_CASE("net: a damaged state is refused without harm") {
    const SharedState state = sample();
    const Bytes full = payload(nullptr, state, nullptr, sim::Snapshot{}, {});
    for (std::size_t n = 0; n < full.size(); ++n) {
        SharedState client;
        sim::NavigatorState navigator;
        CHECK_FALSE(read_state(ByteView(full).first(n), true, client, navigator));
    }
    for (std::size_t i = 0; i < full.size(); ++i) {
        Bytes damaged = full;
        damaged[i] = static_cast<std::uint8_t>(damaged[i] ^ 0xff);
        SharedState client;
        sim::NavigatorState navigator;
        (void)read_state(damaged, true, client, navigator); // may fail or differ, must not crash
    }
}

TEST_CASE("net: script data arrives whole, then as its changes, without private keys") {
    sim::DataStore store;
    const sim::DataOwner car = sim::DataOwner::of(sim::ObjectId{3});
    const sim::DataOwner house = sim::DataOwner::of(sim::ObjectId{12});
    store.set_private("kh.cause");
    store.set(car, "kh.cause", sim::data_string("arson"));
    store.set(car, "kh.int", sim::data_int(-5));
    store.set(car, "kh.float", sim::data_float(1.5f));
    store.set(car, "kh.bool", sim::data_bool(true));
    store.set(car, "kh.string", sim::data_string("Gr\xc3\xbc" "n"));
    store.set(car, "kh.vector", sim::data_vector({1, 2, 3}));
    store.set(house, "kh.object", sim::data_object(sim::ObjectId{3}));

    SharedState first = sample();
    first.snapshot.data = store.view();
    SharedState client;
    sim::NavigatorState navigator;
    const Bytes full = payload(nullptr, first, nullptr, {}, {});
    REQUIRE(read_state(full, true, client, navigator));
    REQUIRE(client.snapshot.data);
    CHECK(*client.snapshot.data == *first.snapshot.data);
    CHECK(client.snapshot.data->entries.size() == 6);
    for (const std::string& key : client.snapshot.data->keys) {
        CHECK(key != "kh.cause");
    }

    // A change, a removal, a new value and a new key; the rest is not sent again.
    SharedState second = first;
    store.add(car, "kh.int", 1);
    store.remove(car, "kh.bool");
    store.set(house, "kh.new", sim::data_bool(false));
    second.snapshot.data = store.view();
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    CHECK(delta.size() < full.size());
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(*client.snapshot.data == *second.snapshot.data);
    CHECK(whole(client) == whole(second));

    // Nothing changed: the same view is not sent.
    CHECK(payload(&second, second, nullptr, {}, {}).size() < delta.size());

    // Everything removed leaves the client with nothing.
    SharedState third = second;
    store.erase(car);
    store.erase(house);
    third.snapshot.data = store.view();
    REQUIRE(read_state(payload(&second, third, nullptr, {}, {}), false, client, navigator));
    CHECK(client.snapshot.data->entries.empty());
}

TEST_CASE("net: global and player data reach every client, private keys none") {
    sim::DataStore store;
    const sim::DataOwner game = sim::DataOwner::global();
    const sim::DataOwner one = sim::DataOwner::player(sim::PlayerId{1});
    const sim::DataOwner two = sim::DataOwner::player(sim::PlayerId{2});
    store.set_private("kh.cause");
    store.set(game, "kh.cause", sim::data_string("arson"));
    store.set(game, "kh.calls", sim::data_int(3));
    store.set(one, "kh.desk", sim::data_string("fire"));
    store.set(two, "kh.desk", sim::data_string("police"));
    store.set(two, "kh.cause", sim::data_int(1));

    SharedState first = sample();
    first.snapshot.data = store.view();
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    REQUIRE(client.snapshot.data);
    CHECK(*client.snapshot.data == *first.snapshot.data);
    CHECK(client.snapshot.data->entries.size() == 3);

    SharedState second = first;
    store.add(game, "kh.calls", 1);
    store.erase(two);
    second.snapshot.data = store.view();
    REQUIRE(read_state(payload(&first, second, nullptr, {}, {}), false, client, navigator));
    CHECK(*client.snapshot.data == *second.snapshot.data);
    const auto [first_two, last_two] = client.snapshot.data->of(two);
    CHECK(first_two == last_two);
    const auto [first_game, last_game] = client.snapshot.data->of(game);
    REQUIRE(last_game - first_game == 1);
    CHECK(first_game->value == sim::data_int(4));
}

TEST_CASE("net: tags arrive whole, then as their changes, without private ones") {
    sim::World world;
    const auto make = [&] {
        sim::World::ObjectSpec spec;
        return world.create(spec);
    };
    const sim::ObjectId one = make(), two = make();
    REQUIRE(world.add_tag(one, "kh.medic") == sim::TagStatus::Ok);
    REQUIRE(world.add_tag(one, "kh.station") == sim::TagStatus::Ok);
    REQUIRE(world.add_tag(two, "kh.medic") == sim::TagStatus::Ok);
    REQUIRE(world.add_tag(two, "kh.suspect") == sim::TagStatus::Ok);
    world.data().set_private("kh.suspect");

    const auto state = [&] {
        SharedState s = sample();
        s.snapshot.data = world.data().view();
        s.snapshot.tags = world.tag_view();
        return s;
    };
    const SharedState first = state();
    CHECK(first.snapshot.tags->entries.size() == 3);
    SharedState client;
    sim::NavigatorState navigator;
    const Bytes full = payload(nullptr, first, nullptr, {}, {});
    REQUIRE(read_state(full, true, client, navigator));
    REQUIRE(client.snapshot.tags);
    CHECK(*client.snapshot.tags == *first.snapshot.tags);
    const auto [from, to] = client.snapshot.tags->of(two);
    REQUIRE(to - from == 1);
    CHECK(client.snapshot.data->key_name(from->tag) == "kh.medic");

    // One tag more, one object's last tag gone: only that is sent.
    REQUIRE(world.remove_tag(two, "kh.medic"));
    REQUIRE(world.add_tag(one, "kh.new") == sim::TagStatus::Ok);
    const SharedState second = state();
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    CHECK(delta.size() < full.size());
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(*client.snapshot.tags == *second.snapshot.tags);
    CHECK(whole(client) == whole(second));

    world.remove(one);
    const SharedState third = state();
    REQUIRE(read_state(payload(&second, third, nullptr, {}, {}), false, client, navigator));
    CHECK(client.snapshot.tags->entries.empty());
}

TEST_CASE("net: script timers arrive whole, then as their changes") {
    sim::TimerTable table;
    const std::uint32_t one = table.add({1, "F", sim::ObjectId{4}, 0, 0, 100, false});
    table.add({1, "Watch::OnTick", {}, 0, 20, 120, false});

    const auto state = [&] {
        SharedState s = sample();
        s.snapshot.timers = table.view(0.05f);
        return s;
    };
    const SharedState first = state();
    SharedState client;
    sim::NavigatorState navigator;
    const Bytes full = payload(nullptr, first, nullptr, {}, {});
    REQUIRE(read_state(full, true, client, navigator));
    REQUIRE(client.snapshot.timers);
    CHECK(*client.snapshot.timers == *first.snapshot.timers);

    REQUIRE(table.set_paused(one, true, 40));
    table.add({2, "G", {}, 0, 0, 500, false});
    const SharedState second = state();
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    CHECK(delta.size() < full.size());
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(*client.snapshot.timers == *second.snapshot.timers);
    CHECK(client.snapshot.timers->entries.front().due == 60); // ticks left while paused
    CHECK(whole(client) == whole(second));
}

TEST_CASE("net: script event subscriptions and recent events replicate") {
    sim::EventBus bus;
    const auto tags = [](sim::ObjectId, const std::string&) { return false; };
    const std::uint32_t sub = bus.subscribe({0, 1, "FireStarted", "OnFire", sim::ObjectId{4}, "mod.tag"});
    bus.raise({"FireStarted", sim::ObjectId{4}, {}, 1, 0, 0.0f, "zone", 0});
    bus.dispatch(5, tags, [](const sim::EventSubscription&, const sim::ScriptEvent&) {});

    const auto state = [&] {
        SharedState s = sample();
        s.snapshot.script_events = bus.view();
        return s;
    };
    const SharedState first = state();
    SharedState client;
    sim::NavigatorState navigator;
    const Bytes full = payload(nullptr, first, nullptr, {}, {});
    REQUIRE(read_state(full, true, client, navigator));
    REQUIRE(client.snapshot.script_events);
    CHECK(*client.snapshot.script_events == *first.snapshot.script_events);

    REQUIRE(bus.unsubscribe(sub));
    const SharedState second = state();
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    CHECK(delta.size() < full.size());
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(*client.snapshot.script_events == *second.snapshot.script_events);
    CHECK(client.snapshot.script_events->subscriptions.empty());
    CHECK(whole(client) == whole(second));
}

TEST_CASE("net: the callout list reaches every client") {
    const auto state = [](std::uint16_t fires) {
        SharedState s = sample();
        sim::CalloutInfo call;
        call.id = 3;
        call.title = "Bin fire";
        call.place = {100, 200, 0};
        call.reported = 12.5;
        call.casualties = 2;
        call.fires = fires;
        call.urgency = sim::CalloutUrgency::Escalating;
        s.snapshot.callouts = std::make_shared<const sim::CalloutList>(sim::CalloutList{call});
        return s;
    };
    const SharedState first = state(1);
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    REQUIRE(client.snapshot.callouts);
    CHECK(*client.snapshot.callouts == *first.snapshot.callouts);

    const SharedState second = state(4);
    REQUIRE(read_state(payload(&first, second, nullptr, {}, {}), false, client, navigator));
    CHECK(*client.snapshot.callouts == *second.snapshot.callouts);
}

TEST_CASE("net: the weather and the ground's wetness arrive whole, then as small changes") {
    const auto grids = [](std::uint8_t wet, std::uint8_t patch) {
        auto g = std::make_shared<sim::WeatherGrids>();
        g->width = 64;
        g->height = 64;
        g->cell = 500;
        g->origin_x = -16000;
        g->origin_y = -16000;
        g->wet.assign(64 * 64, wet);
        g->snow.assign(64 * 64, 0);
        for (std::size_t i = 100; i < 140; ++i) { // a splash of hose water
            g->wet[i] = patch;
        }
        return std::shared_ptr<const sim::WeatherGrids>(std::move(g));
    };
    const auto state = [&](float rain, std::uint8_t wet, std::uint8_t patch) {
        SharedState s = sample();
        s.snapshot.weather_now.rain = rain;
        s.snapshot.weather_now.wind_x = 2.0f;
        s.snapshot.weather_target.rain = 1.0f;
        s.snapshot.weather_grids = grids(wet, patch);
        return s;
    };
    const SharedState first = state(0.25f, 10, 200);
    SharedState client;
    sim::NavigatorState navigator;
    const Bytes full = payload(nullptr, first, nullptr, {}, {});
    REQUIRE(read_state(full, true, client, navigator));
    CHECK(client.snapshot.weather_now == first.snapshot.weather_now);
    CHECK(client.snapshot.weather_target == first.snapshot.weather_target);
    REQUIRE(client.snapshot.weather_grids);
    CHECK(*client.snapshot.weather_grids == *first.snapshot.weather_grids);
    CHECK(full.size() < 1500); // 8,192 cells in a few runs, not byte for byte

    // The rain went on: every cell is a few steps wetter. One run, so the delta is small.
    const SharedState second = state(0.5f, 14, 204);
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    CHECK(delta.size() < full.size());
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(client.snapshot.weather_now.rain == 0.5f);
    CHECK(*client.snapshot.weather_grids == *second.snapshot.weather_grids);
    CHECK(whole(client) == whole(second));

    // Nothing changed: the same object, and next to nothing on the wire.
    SharedState third = second;
    const Bytes same = payload(&second, third, nullptr, {}, {});
    REQUIRE(read_state(same, false, client, navigator));
    CHECK(*client.snapshot.weather_grids == *second.snapshot.weather_grids);

    // A grid of another shape (a new map) is sent from zeros.
    SharedState other = second;
    auto small = std::make_shared<sim::WeatherGrids>(*second.snapshot.weather_grids);
    small->width = 32;
    small->height = 32;
    small->wet.assign(32 * 32, 77);
    small->snow.assign(32 * 32, 5);
    other.snapshot.weather_grids = small;
    REQUIRE(read_state(payload(&second, other, nullptr, {}, {}), false, client, navigator));
    CHECK(*client.snapshot.weather_grids == *small);
}

TEST_CASE("net: snow on vehicle roofs arrives whole, then only what changed") {
    const auto state = [](std::vector<sim::VehicleSnow> roofs) {
        SharedState s = sample();
        s.snapshot.vehicle_snow = std::move(roofs);
        return s;
    };
    const SharedState first = state({{sim::ObjectId{3}, 40}, {sim::ObjectId{9}, 255}});
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    CHECK(client.snapshot.vehicle_snow == first.snapshot.vehicle_snow);

    // One roof grew, one melted away, a new one appeared.
    const SharedState second = state({{sim::ObjectId{3}, 90}, {sim::ObjectId{12}, 7}});
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(client.snapshot.vehicle_snow == second.snapshot.vehicle_snow);
    CHECK(whole(client) == whole(second));

    // Nothing changed.
    const SharedState same = second;
    REQUIRE(read_state(payload(&second, same, nullptr, {}, {}), false, client, navigator));
    CHECK(client.snapshot.vehicle_snow == second.snapshot.vehicle_snow);

    // Every roof melted.
    const SharedState bare = state({});
    REQUIRE(read_state(payload(&second, bare, nullptr, {}, {}), false, client, navigator));
    CHECK(client.snapshot.vehicle_snow.empty());
}

TEST_CASE("net: a damaged weather grid is refused without harm") {
    SharedState s = sample();
    auto g = std::make_shared<sim::WeatherGrids>();
    g->width = 16;
    g->height = 16;
    g->cell = 500;
    g->wet.assign(256, 9);
    g->snow.assign(256, 0);
    s.snapshot.weather_grids = g;
    const Bytes full = payload(nullptr, s, nullptr, {}, {});
    for (std::size_t n = 0; n < full.size(); n += 7) {
        SharedState client;
        sim::NavigatorState navigator;
        CHECK_FALSE(read_state(ByteView(full).first(n), true, client, navigator));
    }
    // A shape that is too large or has no cell size.
    for (const bool huge : {true, false}) {
        auto bad = std::make_shared<sim::WeatherGrids>(*g);
        if (huge) {
            bad->width = 100000;
        } else {
            bad->cell = 0;
        }
        SharedState evil = s;
        evil.snapshot.weather_grids = bad;
        const Bytes bytes = payload(nullptr, evil, nullptr, {}, {});
        SharedState client;
        sim::NavigatorState navigator;
        CHECK_FALSE(read_state(bytes, true, client, navigator));
    }
}

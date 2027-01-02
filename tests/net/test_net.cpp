// The protocol (docs/multiplayer.md): messages, the transport and the state's deltas.

#include "oe/net/client.hpp"
#include "oe/net/protocol.hpp"
#include "oe/net/replication.hpp"
#include "oe/net/target_requests.hpp"
#include "oe/net/transport.hpp"
#include "oe/sim/timers.hpp"
#include "oe/sim/events.hpp"
#include "oe/sim/vec.hpp"
#include "oe/sim/violence.hpp"
#include "oe/sim/weather.hpp"
#include "oe/sim/world.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <limits>
#include <memory>
#include <vector>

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
    snap.spawned.write() = {{sim::ObjectId{9}, "mod:a.e4p", "a", true}};
    snap.lights.write() = {{sim::ObjectId{3}, 5, {}, {1, 2}}};
    snap.fire_emitters.push_back({sim::FireId{4}, sim::ObjectId{12}, {1, 1, 1}, 200, 0.5f, 0.2f, 1.5f});
    snap.fire_emitters.back().effect_index = 7;
    snap.fire_emitters.back().large = true;
    snap.hoses.write().push_back({1, sim::ObjectId{9}, sim::ObjectId{3}, 0, {}, {1, 2, 3}, {{4, 5, 6}}, true});
    snap.sounds.push_back({2, "mod:Audio/a.wav", {1, 2, 3}, {}, true, true, 0.5f, 2, 3});
    snap.agent_jets.emplace_back().extinguisher = true;
    snap.recent_fire_events = {{1, sim::event::Exploded{{}, {1, 2, 3}, 100, 50}},
                               {2, sim::event::AirDrop{{3, 4, 5}}}};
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

TEST_CASE("net: launch rings preserve the water target and include their boundary") {
    CommandBar bar;
    bar.units = {sim::ObjectId{42}};
    bar.launch_areas = {{{1, 2, 3}, {4, 2, 1}, 5}};
    const auto decoded = decode_server(encode(ServerMessage{bar}));
    REQUIRE(decoded);
    const auto* result = std::get_if<CommandBar>(&*decoded);
    REQUIRE(result);
    REQUIRE(result->launch_areas == bar.launch_areas);
    const auto& ring = result->launch_areas.front();
    CHECK(ring.hit({1, 2, 4}, {3, 4, -1}));
    CHECK_FALSE(ring.hit({1, 2, 4}, {3, 4.1f, -1}));
    CHECK_FALSE(ring.hit({1, 2, 4}, {0, 0, 1}));
}

TEST_CASE("self-click activation reaches the selected units") {
    OrderDone done;
    done.activate = "Heal";
    done.left_click = true;
    done.selection = {sim::ObjectId{7}, sim::ObjectId{8}};
    const auto decoded = decode_server(encode(ServerMessage{done}));
    REQUIRE(decoded);
    const auto* result = std::get_if<OrderDone>(&*decoded);
    REQUIRE(result);
    CHECK(result->activate == done.activate);
    CHECK(result->left_click);
    CHECK(result->selection == done.selection);
    CHECK_FALSE(result->drop_current);
}

TEST_CASE("net: client messages survive encoding") {
    const ClientMessage messages[] = {
        Hello{kProtocolVersion, "Anna"},
        SendCommand{true, {sim::kSystemPlayer, sim::cmd::MoveTo{sim::ObjectId{5}, {1, 2, 3}}}},
        Order{{sim::ObjectId{1}, sim::ObjectId{2}},
              "MoveTo",
              {sim::ObjectId{7}, {1, 2, 3}, true, {4, 5, 6}, {sim::ObjectId{8}, sim::ObjectId{3}}, 7700},
              false,
              kLeftCtrl},
        RequestCommandBar{{sim::ObjectId{4}, sim::ObjectId{9}}, kLeftCtrl | kRightShift},
        RequestPointer{{sim::ObjectId{4}, sim::ObjectId{9}}, "Heal",
                       {sim::ObjectId{7}, {1, 2, 3}, true, {4, 5, 6}, {sim::ObjectId{8}}}, kLeftCtrl},
        CallUnit{"RTW", 2, true, false, {}, false, {}},
        CallUnit{"BFE_ALL", 0, false, true, {-700, -7200, 10}, true, {"DOCTOR", "PARAMEDICS"}},
        Control{ControlKind::TimeScale, 4.0},
        NavigatorReport{true, false, "HLF", true, 12, true, true, true, false, 3, true, 40, 50, 17, true, true, false},
        RequestTargets{7, {sim::ObjectId{4}, sim::ObjectId{9}}, "Extinguish", {100, -200, 30}, 6400, kLeftShift},
        RequestPathDebug{sim::ObjectId{6}, 12, true},
        Disembark{sim::ObjectId{4}, sim::ObjectId{7}},
        sim::MouseButtons{true, false, true},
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
    // The map objects behind the clicked one come back in their order (a hydrant under a bush).
    const auto order = decode_client(encode(messages[2]));
    REQUIRE(order);
    const Order* o = std::get_if<Order>(&*order);
    REQUIRE(o);
    CHECK(o->click.door == 7700);
    CHECK(o->click.behind == std::vector<sim::ObjectId>{sim::ObjectId{8}, sim::ObjectId{3}});
}

TEST_CASE("net: the target highlight's request and answer round-trip, and the client keeps the answer") {
    // The request, as the server reads it.
    const RequestTargets request{42, {sim::ObjectId{3}, sim::ObjectId{8}}, "Heal", {1, 2, 3}, 5000, kRightCtrl};
    const auto read = decode_client(encode(ClientMessage{request}));
    REQUIRE(read);
    const auto* back = std::get_if<RequestTargets>(&*read);
    REQUIRE(back);
    CHECK(back->serial == 42);
    CHECK(back->units == request.units);
    CHECK(back->command == "Heal");
    CHECK(back->centre.x == 1);
    CHECK(back->centre.z == 3);
    CHECK(back->radius == 5000);
    CHECK(back->keys == kRightCtrl);
    // A radius that is no number is refused.
    RequestTargets bad = request;
    bad.radius = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(decode_client(encode(ClientMessage{bad})));

    // The answer, through a client: it keeps the latest and counts the answers.
    const Targets answer{42, "Heal", {sim::ObjectId{12}, sim::ObjectId{5}, sim::ObjectId{40}}};
    const Bytes bytes = encode(ServerMessage{answer});
    const auto decoded = decode_server(bytes);
    REQUIRE(decoded);
    CHECK(encode(*decoded) == bytes);
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        CHECK_FALSE(decode_server(ByteView(bytes).first(n)));
    }
    auto [mine, theirs] = make_local_connection();
    GameClient client(std::move(mine), "test");
    CHECK(client.targets_serial() == 0);
    theirs->send(bytes);
    REQUIRE(client.update());
    CHECK(client.targets_serial() == 1);
    CHECK(client.targets().serial == 42);
    CHECK(client.targets().command == "Heal");
    CHECK(client.targets().objects == answer.objects); // nearest first, as sent
    theirs->send(encode(ServerMessage{Targets{43, "Heal", {}}}));
    REQUIRE(client.update());
    CHECK(client.targets_serial() == 2);
    CHECK(client.targets().objects.empty());
}

TEST_CASE("net: the pathfinding debug answer round-trips") {
    PathDebug reply;
    reply.object = sim::ObjectId{6};
    reply.live.exists = true;
    reply.live.route = {{1, 2, 3}};
    reply.live.polygons.push_back({{1, 2, 3}, {4, 5, 6}, {7, 8, 9}, 3, true});
    reply.live.others.push_back({sim::ObjectId{9}, {4, 5, 6}, 1.0f, 300, 120});
    sim::PathPlan plan;
    plan.serial = 3;
    plan.planner = sim::PathPlanner::Vehicle;
    plan.log = {"one", "two"};
    plan.explored = {{7, 8, 9}};
    reply.plans.push_back(plan);
    const Bytes bytes = encode(ServerMessage{reply});
    const auto back = decode_server(bytes);
    REQUIRE(back);
    const auto& triangles = std::get<PathDebug>(*back).live.polygons;
    REQUIRE(triangles.size() == 1);
    CHECK(triangles.front().area == 3);
    CHECK(triangles.front().passable);
    CHECK(encode(*back) == bytes);
    for (std::size_t n = 0; n < bytes.size(); ++n) {
        CHECK_FALSE(decode_server(ByteView(bytes).first(n)));
    }
}

TEST_CASE("net: target requests go out only while needed, and at most a few times a second") {
    using Pacer = TargetRequestPacer;
    Pacer pacer;
    const sim::ObjectId one[] = {sim::ObjectId{1}};
    const sim::ObjectId two[] = {sim::ObjectId{1}, sim::ObjectId{2}};
    const Vec3 here{0, 0, 0};
    // The first asks at once.
    const auto first = pacer.due(10.0, "Heal", one, here, 4000);
    REQUIRE(first);
    CHECK(pacer.pending());
    // While it is out, the same question waits, however long the frames go on (up to the timeout).
    CHECK_FALSE(pacer.due(10.6, "Heal", one, here, 4000));
    CHECK_FALSE(pacer.due(11.9, "Heal", one, {9000, 0, 0}, 4000));
    // An answer to another request is not the latest.
    CHECK_FALSE(pacer.answered(*first + 1));
    CHECK(pacer.answered(*first));
    CHECK_FALSE(pacer.pending());
    // A still view: again only after the refresh time.
    const double t = 12.0;
    CHECK(pacer.due(t, "Heal", one, here, 4000));
    pacer.answered(pacer.serial());
    CHECK_FALSE(pacer.due(t + Pacer::kRefreshSeconds - 0.01, "Heal", one, here, 4000));
    CHECK(pacer.due(t + Pacer::kRefreshSeconds + 0.01, "Heal", one, here, 4000));
    pacer.answered(pacer.serial());
    // A view moved by a good part of the radius: sooner, but never before the least interval.
    const double u = t + 2.0;
    CHECK(pacer.due(u, "Heal", one, here, 4000));
    pacer.answered(pacer.serial());
    const Vec3 moved{4000 * Pacer::kMoveShare + 100, 0, 0};
    CHECK_FALSE(pacer.due(u + Pacer::kMinSeconds - 0.01, "Heal", one, moved, 4000));
    CHECK(pacer.due(u + Pacer::kMinSeconds + 0.01, "Heal", one, moved, 4000));
    pacer.answered(pacer.serial());
    // A small move waits for the refresh.
    const double v = u + 2.0;
    CHECK(pacer.due(v, "Heal", one, moved, 4000));
    pacer.answered(pacer.serial());
    CHECK_FALSE(pacer.due(v + 0.3, "Heal", one, {moved.x + 200, 0, 0}, 4000));
    // Another command or selection asks at once, even with a request out; the older answer is dropped.
    const double w = v + 5.0;
    const auto heal = pacer.due(w, "Heal", one, moved, 4000);
    REQUIRE(heal);
    const auto lift = pacer.due(w + 0.01, "Lift", one, moved, 4000);
    REQUIRE(lift);
    const auto both = pacer.due(w + 0.02, "Lift", two, moved, 4000);
    REQUIRE(both);
    CHECK_FALSE(pacer.answered(*heal));
    CHECK_FALSE(pacer.answered(*lift));
    CHECK(pacer.answered(*both));
    // A lost answer is given up on after the timeout.
    const double x = w + 10.0;
    REQUIRE(pacer.due(x, "Lift", two, moved, 4000));
    CHECK_FALSE(pacer.due(x + Pacer::kTimeoutSeconds - 0.01, "Lift", two, moved, 4000));
    CHECK(pacer.due(x + Pacer::kTimeoutSeconds + 0.01, "Lift", two, moved, 4000));
    // Target mode over: answers on their way are dropped, and the next pick asks at once.
    const std::uint32_t out = pacer.serial();
    pacer.reset();
    CHECK_FALSE(pacer.answered(out));
    CHECK(pacer.due(x + 2.1, "Lift", two, moved, 4000));
}

TEST_CASE("net: a server refuses what a client should not send") {
    CHECK_FALSE(decode_client(Bytes{}));
    CHECK_FALSE(decode_client(Bytes{200}));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(decode_client(encode(ClientMessage{SpawnSquad{{nan, 0, 0}, false, false, false, {}}})));
    CHECK_FALSE(decode_client(encode(ClientMessage{
        SendCommand{false, {sim::kNoPlayer, sim::cmd::MoveTo{sim::ObjectId{5}, {nan, 0, 0}}}}})));
    // A list that claims more items than the message holds.
    Bytes order = encode(ClientMessage{RequestCommandBar{{sim::ObjectId{1}}, 0}});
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
    player.groups[8] = {sim::ObjectId{4}};
    player.interface_parts = model::InterfaceParts{0x0405, 7};
    player.selected = {sim::ObjectId{9}};
    player.messages.push_back({1, sim::MessageKind::Ticker, {}, "hello", -1, {1, 1, 1}});
    sim::NavigatorState navigator;
    navigator.screens[0] = sim::ScreenClip{"screen", "intro.mpg", true, 17};
    navigator.screens[2] = sim::ScreenClip{"panel", "loop.mpg", false, 18};
    navigator.notice = "Continue?";
    navigator.notice_id = 4;
    navigator.action_name = "GetEquipment";
    navigator.instruction = "Pick a tool";
    navigator.equipment_open = true;
    navigator.ticker_speed = 90;
    navigator.crew_count = 2;
    navigator.show_objectives = true;
    navigator.radar_texture = "mod:Maps/second.dds";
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
    CHECK(client.snapshot.interface_parts == player.interface_parts);
    CHECK(client_navigator == navigator);
    CHECK(client.snapshot.objects[1].rotation == first.snapshot.objects[1].rotation);
    CHECK(changed.size() == 2);

    SharedState second = first;
    second.snapshot.tick = 8;
    second.snapshot.objects[0] = mover(3, 11);                          // moved
    second.snapshot.objects[0].pose.other = sim::ObjectId{1000};        // shoots at it
    second.snapshot.objects[0].pose.bits = sim::kPoseAimAt | sim::kPosePolice | sim::kPoseRunning;
    second.snapshot.objects[0].pose.shots = 255;
    second.snapshot.objects[0].pose.anim_serial = 3;
    second.snapshot.objects[0].vehicle_type = 24;
    second.snapshot.objects.erase(second.snapshot.objects.begin() + 1); // gone
    second.snapshot.objects.push_back(mover(1001, 40));                 // new
    second.snapshot.events.clear();
    second.snapshot.spawned.write().clear();
    second.snapshot.lights.write() = {{sim::ObjectId{3}, 1, {}, {}}, {sim::ObjectId{8}, 2, {}, {}}};
    second.snapshot.lights.write()[1].on_groups = {"stage2", "ta_left"};
    second.snapshot.lights.write()[1].beacons = {{"roof", false, 0, true, -30, 30, true, 90, true, 12.5}};
    second.snapshot.lights.write()[1].sync = 2;
    second.snapshot.recent_fire_events.push_back({3, sim::event::Collapsed{sim::ObjectId{12}}});
    second.snapshot.recent_fire_events.push_back({4, sim::event::RotorDust{sim::ObjectId{8}, {1, 2, 3}, 7.5}});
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
    REQUIRE(!client.snapshot.objects.empty());
    CHECK(client.snapshot.objects[0].vehicle_type == 24);
    CHECK(client.snapshot.objects[0].pose == second.snapshot.objects[0].pose); // ObjectState::pose
    CHECK(client.snapshot.selected == player.selected); // unchanged, not sent again
    CHECK(client.snapshot.interface_parts == player.interface_parts);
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
    store.set(sim::DataOwner::area(1), "oe.user_data", sim::data_int(7));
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

TEST_CASE("net: the free play's tasks and flag reach every client") {
    const auto state = [](sim::TaskState st, std::int32_t points) {
        SharedState s = sample();
        s.snapshot.freeplay = true;
        s.snapshot.freeplay_score = points;
        sim::FreeplayTask task;
        task.id = 1;
        task.type = "EFPEventCivilcarDefect";
        task.key = "ID_SUPERV_EVENT09";
        task.started = 7 * 3600 + 31 * 60;
        task.points = points;
        task.state = st;
        task.position = {1200, -3400, 0};
        task.target = sim::ObjectId{42};
        s.snapshot.freeplay_tasks = std::make_shared<const sim::FreeplayTaskList>(sim::FreeplayTaskList{task});
        return s;
    };
    const SharedState first = state(sim::TaskState::Open, 0);
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    CHECK(client.snapshot.freeplay);
    REQUIRE(client.snapshot.freeplay_tasks);
    CHECK(*client.snapshot.freeplay_tasks == *first.snapshot.freeplay_tasks);

    const SharedState second = state(sim::TaskState::Complete, 1500);
    REQUIRE(read_state(payload(&first, second, nullptr, {}, {}), false, client, navigator));
    CHECK(*client.snapshot.freeplay_tasks == *second.snapshot.freeplay_tasks);
    CHECK(client.snapshot.freeplay_score == 1500);
}

TEST_CASE("net: the scripts' newest log line reaches the client") {
    const Bytes bytes = encode(ServerMessage{ScriptLog{"Einsatzfrequenz gespeichert"}});
    const auto decoded = decode_server(bytes);
    REQUIRE(decoded);
    CHECK(encode(*decoded) == bytes);
    auto [mine, theirs] = make_local_connection();
    GameClient client(std::move(mine), "test");
    CHECK(client.script_log_serial() == 0);
    theirs->send(bytes);
    REQUIRE(client.update());
    CHECK(client.script_log_serial() == 1);
    CHECK(client.script_log() == "Einsatzfrequenz gespeichert");
}

TEST_CASE("net: free play's fleet reaches every client, again only when it changed") {
    const auto state = [](std::int32_t deployed) {
        SharedState s = sample();
        sim::Fleet f;
        f.active = true;
        f.parking = 35;
        f.units.push_back(sim::FleetUnit{"RW", 3, deployed, 15000, 7500});
        f.units.push_back(sim::FleetUnit{"LPF", 0, 0, 30000, 15000});
        s.snapshot.fleet = std::make_shared<const sim::Fleet>(std::move(f));
        return s;
    };
    const SharedState first = state(1);
    SharedState client;
    sim::NavigatorState navigator;
    const Bytes full = payload(nullptr, first, nullptr, {}, {});
    REQUIRE(read_state(full, true, client, navigator));
    REQUIRE(client.snapshot.fleet);
    CHECK(*client.snapshot.fleet == *first.snapshot.fleet);
    CHECK(client.snapshot.fleet->find("RW")->deployed == 1); // deployed is replicated

    SharedState same = first; // the same view: nothing of it is sent
    const Bytes nothing = payload(&first, same, nullptr, {}, {});
    REQUIRE(read_state(nothing, false, client, navigator));
    CHECK(*client.snapshot.fleet == *first.snapshot.fleet);

    const SharedState second = state(2);
    const Bytes changed = payload(&first, second, nullptr, {}, {});
    CHECK(nothing.size() < changed.size());
    REQUIRE(read_state(changed, false, client, navigator));
    CHECK(*client.snapshot.fleet == *second.snapshot.fleet);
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

TEST_CASE("net: children a script switched reach the client, then only what changed") {
    const auto state = [](std::vector<sim::ChildStates> children) {
        SharedState s = sample();
        s.snapshot.child_states.write() = std::move(children);
        return s;
    };
    SharedState first = state({{sim::ObjectId{4}, {28614}, {-2}, {}, 8, {{"boom", .45f}, {"slide", .2f}}}});
    first.snapshot.child_states.write().front().transforms.push_back({-2, {1, 2, 3}, {0, 0, 45}});
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    CHECK(client.snapshot.child_states == first.snapshot.child_states);

    // The sign changes from "doctor" to "doctor and police", another vehicle shows one.
    const SharedState second = state({{sim::ObjectId{4}, {28616}, {28614}, {}, 8, {{"boom", .55f}, {"slide", .2f}}},
                                      {sim::ObjectId{7}, {28615}, {}, {}, 0, {}, "open", 0.5, 1.f, false}});
    REQUIRE(read_state(payload(&first, second, nullptr, {}, {}), false, client, navigator));
    CHECK(client.snapshot.child_states == second.snapshot.child_states);
    CHECK(whole(client) == whole(second));
}

TEST_CASE("net: shots, fist hits and blood reach the client, each shot once") {
    const auto shot = [](std::uint64_t seq, std::uint32_t hit, std::uint8_t zone) {
        sim::event::ShotFired s;
        s.shooter = sim::ObjectId{9};
        s.target = sim::ObjectId{3};
        s.hit = sim::ObjectId{hit};
        s.origin = {1, 2, 150};
        s.impact = {400, 2, 120};
        s.travel = 0.02f;
        s.hit_zone = zone;
        return sim::NumberedEvent{seq, s};
    };
    SharedState first = sample();
    first.snapshot.recent_combat_events = {shot(5, 3, 2), shot(6, 0, 0)};
    first.snapshot.recent_combat_events.push_back(
        {7, sim::event::FistHit{sim::ObjectId{9}, sim::ObjectId{3}}});
    first.snapshot.blood = {{sim::ObjectId{3}, 2.5f, false}, {sim::ObjectId{1000}, 0, true}};
    first.snapshot.vehicle_dents = {{sim::ObjectId{9}, {{{10, -40, 30}, {0, 1, 0}, 20}}}};
    first.snapshot.recent_combat_events.push_back(
        {9, sim::event::VehicleDebris{sim::ObjectId{9}, {10, -40, 30}, {0, -1, 0}, 400}});
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    REQUIRE(client.snapshot.recent_combat_events.size() == 4);
    const auto* debris = std::get_if<sim::event::VehicleDebris>(&client.snapshot.recent_combat_events[3].event);
    REQUIRE(debris);
    CHECK(debris->vehicle == sim::ObjectId{9});
    CHECK(debris->out.y == doctest::Approx(-1.0f));
    CHECK(debris->strength == doctest::Approx(400.0f));
    const auto* got = std::get_if<sim::event::ShotFired>(&client.snapshot.recent_combat_events[0].event);
    REQUIRE(got);
    CHECK(got->hit == sim::ObjectId{3});
    CHECK(got->hit_zone == 2);
    CHECK(got->travel == doctest::Approx(0.02f));
    CHECK(client.snapshot.blood == first.snapshot.blood);
    CHECK(client.snapshot.vehicle_dents == first.snapshot.vehicle_dents);

    // The next tick: one more shot (a vest stopped it), the oldest dropped, the bleeding slower.
    SharedState second = first;
    second.snapshot.recent_combat_events.erase(second.snapshot.recent_combat_events.begin());
    const auto stopped_zone = static_cast<std::uint8_t>(2 | sim::kHitZoneStopped);
    second.snapshot.recent_combat_events.push_back(shot(10, 3, stopped_zone));
    second.snapshot.blood[0].bleeding = 1.0f;
    second.snapshot.vehicle_dents[0].dents.push_back({{90, 0, 30}, {-1, 0, 0}, 12});
    const Bytes delta = payload(&first, second, nullptr, {}, {});
    REQUIRE(read_state(delta, false, client, navigator));
    CHECK(whole(client) == whole(second));
    REQUIRE(client.snapshot.recent_combat_events.size() == 4);
    CHECK(client.snapshot.recent_combat_events.back().seq == 10);
    const auto* stopped = std::get_if<sim::event::ShotFired>(&client.snapshot.recent_combat_events.back().event);
    REQUIRE(stopped);
    CHECK((stopped->hit_zone & sim::kHitZoneStopped) != 0);
    CHECK(client.snapshot.blood[0].bleeding == doctest::Approx(1.0f));
    CHECK(client.snapshot.vehicle_dents == second.snapshot.vehicle_dents);
    // Nothing new: the lists cost a byte each.
    CHECK(payload(&second, second, nullptr, {}, {}).size() < delta.size());
}

TEST_CASE("net: removed vehicle parts, scene actors and the scene commands reach the other side") {
    sim::RemovedPart door;
    door.name = "door";
    door.door = 1;
    door.base_position = {1, 2, 3};
    door.base_rotation.m = {{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}};
    door.to_offset = {0, -80, 0};
    door.to_heading = 0.5f;
    door.ground = -2;
    door.start = 12.5;
    door.seconds = 2;
    door.lay = true;
    sim::RemovedPart roof;
    roof.name = "roof";
    roof.kind = model::ScenePart::Kind::Roof;
    roof.height = 0.66f;
    roof.child = "lid";
    roof.fall = true;

    SharedState first = sample();
    first.snapshot.vehicle_parts = {{sim::ObjectId{9}, {door, roof}}};
    first.snapshot.scene_actors = {{sim::ObjectId{3}, 0, 12.5}, {sim::ObjectId{4}, 1, 12.5}};
    first.snapshot.contaminated = {{sim::ObjectId{3}, 5}};
    first.snapshot.decontaminating = {{sim::ObjectId{9}, 0.5f}};
    first.snapshot.inactive_liquids = {0, 5};
    first.snapshot.particle_switches = {{sim::ObjectId{12}, false}};
    SharedState client;
    sim::NavigatorState navigator;
    REQUIRE(read_state(payload(nullptr, first, nullptr, {}, {}), true, client, navigator));
    CHECK(client.snapshot.vehicle_parts == first.snapshot.vehicle_parts);
    CHECK(client.snapshot.scene_actors == first.snapshot.scene_actors);
    CHECK(client.snapshot.contaminated == first.snapshot.contaminated);
    CHECK(client.snapshot.decontaminating == first.snapshot.decontaminating);
    CHECK(client.snapshot.inactive_liquids == first.snapshot.inactive_liquids);
    CHECK(client.snapshot.particle_switches == first.snapshot.particle_switches);

    SharedState second = first;
    second.snapshot.contaminated.clear();
    second.snapshot.inactive_liquids.clear();
    second.snapshot.particle_switches[0].on = true;
    second.snapshot.scene_actors.clear();
    second.snapshot.vehicle_parts[0].parts.pop_back();
    REQUIRE(read_state(payload(&first, second, nullptr, {}, {}), false, client, navigator));
    CHECK(client.snapshot.vehicle_parts == second.snapshot.vehicle_parts);
    CHECK(client.snapshot.scene_actors.empty());
    CHECK(client.snapshot.contaminated.empty());
    CHECK(client.snapshot.inactive_liquids.empty());
    CHECK(client.snapshot.particle_switches == second.snapshot.particle_switches);

    for (const sim::Command& command : {sim::Command{sim::cmd::JoinScene{sim::ObjectId{3}, "door_removal",
                                                                         sim::ObjectId{9}}},
                                        sim::Command{sim::cmd::CancelScene{sim::ObjectId{9}}}}) {
        Bytes bytes;
        sim::encode({sim::PlayerId{1}, command}, bytes);
        ByteReader reader(bytes);
        const auto back = sim::decode(reader);
        REQUIRE(back.ok());
        CHECK(back->command.index() == command.index());
    }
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

// --- The client's playout clock (docs/multiplayer.md "Smooth movement") -----------------------

namespace {

using TestClock = std::chrono::steady_clock;

// A connection the test feeds: each message comes with the time it arrives, and the client sees it
// once the clock the test sets has reached that time.
class FedConnection final : public Connection {
  public:
    bool send(Bytes) override { return true; }
    std::optional<Delivery> receive() override {
        if (queue.empty() || queue.front().arrived > now) {
            return std::nullopt;
        }
        Delivery out = std::move(queue.front());
        queue.pop_front();
        return out;
    }
    std::size_t unread() const override { return 0; }
    bool open() const override { return true; }
    void close() override {}

    std::deque<Delivery> queue;
    TestClock::time_point now{};
};

// One car driving along x at 10 units a tick (200 a second at 20 ticks a second).
SharedState car_at(std::uint64_t tick) {
    SharedState s;
    s.snapshot.tick = tick;
    s.snapshot.time = static_cast<double>(tick) * 0.05;
    s.snapshot.objects = {mover(5, static_cast<float>(tick) * 10.0f)};
    return s;
}

constexpr double kStepPerFrame = 200.0 / 60.0; // at 60 frames a second

struct Played {
    std::vector<double> x;       // where the picture showed the car, each frame
    std::vector<int> behind;     // ticks between the newest state and the one drawn towards
    std::size_t warm_from = 0;   // the first frame after the warm-up
    GameClient::TimelineStats at_warmup, at_end;
};

// `arrival_s[k]`: when the state of tick k reaches the client (not decreasing). The client draws 60
// frames a second until `end_s`; the first `warmup_s` seconds are for the clock to settle.
Played play(const std::vector<double>& arrival_s, double warmup_s, double end_s) {
    const TestClock::time_point t0 = TestClock::now();
    const auto at = [&](double seconds) {
        return t0 + std::chrono::duration_cast<TestClock::duration>(std::chrono::duration<double>(seconds));
    };
    auto fed = std::make_unique<FedConnection>();
    FedConnection* feed = fed.get();
    GameClient client(std::move(fed), "test");
    Welcome welcome;
    welcome.tick_rate = 20;
    feed->queue.push_back({encode(ServerMessage{welcome}), at(0)});
    sim::Snapshot player;
    sim::NavigatorState navigator;
    SharedState previous;
    for (std::size_t k = 0; k < arrival_s.size(); ++k) {
        SharedState state = car_at(k);
        State message;
        message.full = k == 0;
        message.payload = k == 0 ? payload(nullptr, state, nullptr, player, navigator)
                                 : payload(&previous, state, &player, player, navigator);
        feed->queue.push_back({encode(ServerMessage{std::move(message)}), at(arrival_s[k])});
        previous = std::move(state);
    }

    Played out;
    bool warm = false;
    for (int frame = 0; static_cast<double>(frame) / 60.0 <= end_s; ++frame) {
        const double seconds = static_cast<double>(frame) / 60.0;
        feed->now = at(seconds);
        REQUIRE(client.update(feed->now));
        const GameClient::View view = client.view();
        if (!view.latest) {
            continue;
        }
        const sim::ObjectState* a = view.previous->find(sim::ObjectId{5});
        const sim::ObjectState* b = view.latest->find(sim::ObjectId{5});
        REQUIRE(a);
        REQUIRE(b);
        out.x.push_back(static_cast<double>(a->position.x) +
                        static_cast<double>(b->position.x - a->position.x) * static_cast<double>(view.alpha));
        out.behind.push_back(static_cast<int>(view.newest->tick) - static_cast<int>(view.latest->tick));
        if (!warm && seconds >= warmup_s) {
            warm = true;
            out.warm_from = out.x.size();
            out.at_warmup = client.timeline();
        }
    }
    out.at_end = client.timeline();
    return out;
}

// The smallest and the largest move between two frames, from frame `from` on.
std::pair<double, double> steps(const Played& p, std::size_t from, std::size_t to) {
    double lowest = 1e9, highest = -1e9;
    for (std::size_t i = std::max<std::size_t>(from, 1); i < std::min(to, p.x.size()); ++i) {
        lowest = std::min(lowest, p.x[i] - p.x[i - 1]);
        highest = std::max(highest, p.x[i] - p.x[i - 1]);
    }
    return {lowest, highest};
}

} // namespace

TEST_CASE("net: states that arrive in bunches are played out evenly") {
    // The server sends a tick every 50 ms but the states come in threes: a tick waits up to 100 ms
    // for the last of its bunch. Drawn by arrival time (the old way) the car moves for a third of a
    // second and stands for the rest; on the tick timeline it must move the same way every frame.
    std::vector<double> arrival;
    for (int k = 0; k < 170; ++k) {
        arrival.push_back(static_cast<double>(3 * (k / 3) + 2) / 20.0);
    }
    const Played p = play(arrival, 1.5, 8.0);
    REQUIRE(p.x.size() > 300);
    const std::pair<double, double> moves = steps(p, p.warm_from, p.x.size());
    CHECK(moves.first >= 0.8 * kStepPerFrame);  // never stands still, never goes back
    CHECK(moves.second <= 1.2 * kStepPerFrame); // never jumps
    // The delay grew to cover the bunches and the picture never ran out of states after settling.
    CHECK(p.at_end.starved_frames == p.at_warmup.starved_frames);
    CHECK(p.at_end.resets == 0);
    CHECK(p.at_end.delay_ticks >= 3.5);
    CHECK(p.at_end.delay_ticks <= 4.5);
    CHECK(p.at_end.per_update_max >= 2);
    // The picture is a few ticks behind the newest state, never ahead of it.
    CHECK(*std::min_element(p.behind.begin() + static_cast<std::ptrdiff_t>(p.warm_from), p.behind.end()) >= 0);
    CHECK(*std::max_element(p.behind.begin() + static_cast<std::ptrdiff_t>(p.warm_from), p.behind.end()) <= 6);
}

TEST_CASE("net: a tick that arrives late is a short hold, never a jump back or ahead") {
    // Ticks 41 to 46 are held up for a quarter of a second and come together, then it goes on.
    std::vector<double> arrival;
    for (int k = 0; k < 160; ++k) {
        arrival.push_back(k >= 41 && k <= 46 ? 46.0 / 20.0 + 0.1 : static_cast<double>(k) / 20.0 + 0.1);
    }
    const Played p = play(arrival, 1.0, 7.0);
    REQUIRE(p.x.size() > 300);
    // All the way through: never backwards, and no move beyond what the clock may speed up to.
    const std::pair<double, double> moves = steps(p, p.warm_from, p.x.size());
    CHECK(moves.first >= 0.0);
    CHECK(moves.second <= 1.6 * kStepPerFrame);
    // It ran out of states once, for less than the stall, and went on without a jump.
    CHECK(p.at_end.starved_runs - p.at_warmup.starved_runs <= 1);
    CHECK(p.at_end.starved_frames - p.at_warmup.starved_frames <= 16);
    CHECK(p.at_end.resets == 0);
    // The stall made it keep more of a buffer (jitter), and the last second is even again.
    CHECK(p.at_end.jitter_ticks > 1.0);
    const std::pair<double, double> last = steps(p, p.x.size() - 60, p.x.size());
    CHECK(last.first >= 0.8 * kStepPerFrame);
    CHECK(last.second <= 1.2 * kStepPerFrame);
}

TEST_CASE("net: a paused game shows its newest state as it is") {
    auto fed = std::make_unique<FedConnection>();
    FedConnection* feed = fed.get();
    GameClient client(std::move(fed), "test");
    const TestClock::time_point t0 = TestClock::now();
    Welcome welcome;
    welcome.tick_rate = 20;
    feed->queue.push_back({encode(ServerMessage{welcome}), t0});
    sim::Snapshot player;
    sim::NavigatorState navigator;
    SharedState previous;
    for (std::uint64_t k = 0; k < 6; ++k) {
        SharedState state = car_at(k);
        State message;
        message.full = k == 0;
        message.paused = k >= 4; // the host paused after tick 3; the last states repeat it
        message.payload = k == 0 ? payload(nullptr, state, nullptr, player, navigator)
                                 : payload(&previous, state, &player, player, navigator);
        feed->queue.push_back({encode(ServerMessage{std::move(message)}), t0});
        previous = std::move(state);
    }
    feed->now = t0 + std::chrono::seconds(1);
    REQUIRE(client.update(feed->now));
    const GameClient::View view = client.view();
    REQUIRE(view.latest);
    CHECK(view.newest->tick == 5);
    CHECK(view.latest->tick == 5);
    CHECK(view.alpha == doctest::Approx(1.0f));
    CHECK(client.paused());
}

// --- Holding the picture still (photo mode) --------------------------------------------------

namespace {

WorldObject named_house(std::uint32_t id, const char* name) {
    WorldObject o;
    o.id = sim::ObjectId{id};
    o.kind = sim::ObjectKind::House;
    o.name = name;
    return o;
}

// A client at 20 ticks a second, fed states as the test goes on.
struct HeldGame {
    std::unique_ptr<FedConnection> owned = std::make_unique<FedConnection>();
    FedConnection* feed = owned.get();
    GameClient client{std::move(owned), "test"};
    TestClock::time_point t0 = TestClock::now();
    SharedState previous;
    sim::Snapshot player;
    sim::NavigatorState navigator;
    std::shared_ptr<const ObjectList> objects = std::make_shared<const ObjectList>();
    std::uint64_t next = 0;

    HeldGame() {
        feed->now = t0;
        Welcome welcome;
        welcome.tick_rate = 20;
        feed->queue.push_back({encode(ServerMessage{welcome}), t0});
    }

    // Sends `count` more ticks, one every 50 ms, updating the client with each.
    void run(int count) {
        for (int i = 0; i < count; ++i, ++next) {
            feed->now = t0 + std::chrono::milliseconds(50 * static_cast<std::int64_t>(next));
            SharedState state = car_at(next);
            state.objects = objects;
            State message;
            message.full = next == 0;
            message.payload = next == 0 ? payload(nullptr, state, nullptr, player, navigator)
                                        : payload(&previous, state, &player, player, navigator);
            feed->queue.push_back({encode(ServerMessage{std::move(message)}), feed->now});
            previous = std::move(state);
            REQUIRE(client.update(feed->now));
        }
    }
};

// Where the view shows the car of car_at().
double shown_x(const GameClient::View& view) {
    const sim::ObjectState* a = view.previous->find(sim::ObjectId{5});
    const sim::ObjectState* b = view.latest->find(sim::ObjectId{5});
    REQUIRE(a);
    REQUIRE(b);
    return static_cast<double>(a->position.x) +
           static_cast<double>(b->position.x - a->position.x) * static_cast<double>(view.alpha);
}

} // namespace

TEST_CASE("net: a held picture stays while states arrive, and steps on a tick at a time") {
    HeldGame game;
    game.run(20);
    game.client.hold(true);
    REQUIRE(game.client.held());
    const GameClient::View held = game.client.view();
    const double x = shown_x(held);
    game.run(30);
    const GameClient::View view = game.client.view();
    CHECK(view.previous == held.previous);
    CHECK(view.latest == held.latest);
    CHECK(view.newest == held.latest);
    CHECK(view.alpha == held.alpha);
    CHECK(shown_x(view) == x);

    std::uint64_t tick = view.latest->tick;
    while (game.client.step_held()) {
        CHECK(game.client.view().latest->tick <= tick + 1);
        CHECK(game.client.view().latest->tick >= tick);
        tick = game.client.view().latest->tick;
    }
    CHECK(tick == 49);
    CHECK(shown_x(game.client.view()) == doctest::Approx(490));
}

TEST_CASE("net: releasing a held picture reports what changed meanwhile") {
    HeldGame game;
    game.objects = std::make_shared<const ObjectList>(ObjectList{named_house(12, "a"), named_house(13, "b")});
    game.run(10);
    game.client.take_changed_objects();
    game.client.hold(true);
    const double x = shown_x(game.client.view());
    game.objects = std::make_shared<const ObjectList>(ObjectList{named_house(12, "burnt"), named_house(14, "c")});
    game.run(30);
    CHECK(game.client.take_changed_objects().empty());
    REQUIRE(game.client.object(sim::ObjectId{13}));
    CHECK(game.client.object(sim::ObjectId{12})->name == "a");
    CHECK_FALSE(game.client.object(sim::ObjectId{14}));

    game.client.hold(false);
    REQUIRE(game.client.update(game.feed->now));
    std::vector<sim::ObjectId> changed = game.client.take_changed_objects();
    std::sort(changed.begin(), changed.end());
    const std::vector<sim::ObjectId> expected{sim::ObjectId{12}, sim::ObjectId{13}, sim::ObjectId{14}};
    CHECK(changed == expected);
    CHECK(game.client.object(sim::ObjectId{12})->name == "burnt");
    CHECK_FALSE(game.client.object(sim::ObjectId{13}));
    // The live picture at once, a little behind the newest tick, not the held one.
    const GameClient::View view = game.client.view();
    CHECK(view.newest->tick == 39);
    CHECK(view.latest->tick >= 36);
    CHECK(shown_x(view) >= x);
}

TEST_CASE("net: a held client keeps a bounded number of states") {
    HeldGame game;
    game.run(10);
    game.client.hold(true);
    const std::shared_ptr<const sim::Snapshot> shown = game.client.view().latest;
    const std::uint64_t shown_tick = shown->tick;
    game.run(400);
    CHECK(shown->tick == shown_tick); // never reused
    int steps = 0;
    while (game.client.step_held()) {
        ++steps;
    }
    CHECK(steps <= 200);
    CHECK(steps >= 190);
    CHECK(game.client.view().latest->tick == 409);
}

TEST_CASE("net: incremental object tables stay sorted and preserve earlier snapshots") {
    sim::World world;
    ObjectTable table;
    sim::World::ObjectSpec spec;
    spec.name = "first";
    spec.id = sim::ObjectId{8};
    const auto a = world.create(spec);
    spec.id = sim::ObjectId{2};
    spec.name = "second";
    const auto b = world.create(spec);
    const auto slot = world.slot(a);
    const auto revision = world.static_revision();
    world.set_position(slot, {});
    world.set_rotation(slot, {});
    world.set_flags(slot, 0);
    world.set_owner(slot, sim::kNoPlayer);
    world.set_prototype(slot, {});
    world.set_model(slot, {});
    CHECK(world.static_revision() == revision);
    auto original = table.update(world);
    REQUIRE(original->size() == 2);
    CHECK(original->front().id == b);
    world.set_model(slot, "new");
    auto next = table.update(world);
    CHECK(next->back().model == "new");
    world.set_model(slot, "newer");
    world.set_owner(slot, sim::PlayerId{3});
    world.ensure_mover(b, {});
    auto latest = table.update(world);
    CHECK(original->back().model.empty());
    CHECK(next->back().model == "new");
    CHECK(latest->back().model == "newer");
    CHECK(latest->front().moves);
    original.reset();
    next.reset();

    world.set_flags(slot, sim::kHidden);
    world.set_flags(slot, 0);
    CHECK(table.update(world) == latest);
    REQUIRE(world.remove(a));
    spec.id = sim::ObjectId{1};
    const auto c = world.create(spec);
    const auto transient = world.create({});
    REQUIRE(world.remove(transient));
    const auto sorted = table.update(world);
    REQUIRE(sorted->size() == 2);
    CHECK(sorted->front().id == c);
    CHECK(sorted->back().id == b);
    CHECK(latest->back().id == a);

    // Wrap the bounded journal between reads. No stale entries may survive.
    latest.reset();
    for (int i = 0; i < 600; ++i) {
        world.set_position(world.slot(c), {static_cast<float>(i), 0, 0});
    }
    REQUIRE(world.remove(b));
    const auto rebuilt = table.update(world);
    REQUIRE(rebuilt->size() == 1);
    CHECK(rebuilt->front().id == c);
    CHECK(rebuilt->front().position.x == 599);
}

TEST_CASE("net: a long hose that moves at its end sends only the end") {
    auto first = sample();
    auto& hose = first.snapshot.hoses.write().front();
    hose.path.clear();
    for (int i = 0; i < 400; ++i) hose.path.push_back({static_cast<float>(i) * 120, static_cast<float>(i % 7), 0});
    hose.segments.assign(401, {0, 128, 0, -1});
    hose.version = 5;
    auto second = first;
    ++second.snapshot.tick;
    auto& moved = second.snapshot.hoses.write().front();
    moved.path.back().y += 10;
    moved.path.push_back({48000, 5, 0});
    moved.segments.push_back({12, 255, 3, 0xff0000});
    moved.version = 6;
    auto third = second; // only the holder
    ++third.snapshot.tick;
    third.snapshot.hoses.write().front().to.x += 4;

    sim::NavigatorState nav;
    SharedState state;
    const auto whole_state = payload(nullptr, first, nullptr, first.snapshot, nav);
    REQUIRE(read_state(whole_state, true, state, nav));
    const auto end = payload(&first, second, &first.snapshot, second.snapshot, nav);
    CHECK(whole_state.size() > 5000);
    CHECK(end.size() < 400);
    auto previous = std::move(state.snapshot);
    REQUIRE(read_state(end, false, state, nav, nullptr, &previous));
    CHECK(state.snapshot.hoses == second.snapshot.hoses);
    previous = std::move(state.snapshot);
    REQUIRE(read_state(payload(&second, third, &second.snapshot, third.snapshot, nav), false, state, nav, nullptr,
                       &previous));
    CHECK(state.snapshot.hoses == third.snapshot.hoses);
}

TEST_CASE("net: pooled deltas share unchanged lists and preserve previous frames") {
    const auto first = sample();
    auto second = first;
    ++second.snapshot.tick;
    second.snapshot.objects[0] = mover(3, 70);
    second.snapshot.events = {
        sim::event::ActionFinished{sim::ObjectId{3}, sim::Action::Type::RotateTarget, true},
        sim::event::ActionFinished{sim::ObjectId{3}, sim::Action::Type::ContaminationByObject, false}};
    auto third = second;
    ++third.snapshot.tick;
    third.snapshot.spawned.write().front().name = "new";
    third.snapshot.hoses.write().clear();

    sim::NavigatorState nav;
    SharedState state;
    REQUIRE(read_state(payload(nullptr, first, nullptr, first.snapshot, nav), true, state, nav));
    auto previous = std::move(state.snapshot);
    state.snapshot.objects.reserve(32);
    const auto* pool = state.snapshot.objects.data();
    REQUIRE(read_state(payload(&first, second, &first.snapshot, second.snapshot, nav), false, state, nav,
                       nullptr, &previous));
    CHECK(state.snapshot.objects.data() == pool);
    CHECK(previous.objects[0].position.x == 10);
    CHECK(state.snapshot.objects[0].position.x == 70);
    REQUIRE(state.snapshot.events.size() == second.snapshot.events.size());
    CHECK(whole(state) == whole(second));
    CHECK(&previous.spawned.front() == &state.snapshot.spawned.front());
    CHECK(&previous.hoses.front() == &state.snapshot.hoses.front());
    auto middle = std::move(state.snapshot);
    REQUIRE(read_state(payload(&second, third, &second.snapshot, third.snapshot, nav), false, state, nav,
                       nullptr, &middle));
    CHECK(state.snapshot.spawned.front().name == "new");
    CHECK(middle.spawned.front().name == "a");
    CHECK(previous.hoses.size() == 1);
    CHECK(state.snapshot.hoses.empty());
    CHECK(whole(state) == whole(third));
}

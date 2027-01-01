// Police and carrying orders (Action::Type::Order): halting, redirecting, tags, picking up,
// dropping, evacuating (docs/sim.md "Police orders").
#include "oe/sim/fire_frame.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>

using namespace oe;
using namespace oe::sim;

namespace {

SimSetup order_setup() {
    SimSetup s;
    model::UnitPrototype car;
    car.type = 0;
    car.mover_class = model::MoverClass::Car;
    car.passengers = 2;
    car.transports = 0;
    s.units["car.e4p"] = car;
    s.vehicle_sizes["car.e4p"] = {300, 120};
    model::UnitPrototype heli;
    heli.type = 22;
    heli.mover_class = model::MoverClass::Airplane;
    heli.passengers = 2;
    heli.transports = 2;
    s.units["heli.e4p"] = heli;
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

cmd::PushOrder order(ObjectId who, OrderKind kind, ActionInsert insert = ActionInsert::NewList) {
    cmd::PushOrder c;
    c.object = who;
    c.kind = kind;
    c.insert = insert;
    return c;
}

int count_tags(const Simulation& sim, ObjectId id, const std::string& tag) {
    int n = 0;
    for (const auto& e : sim.events()) {
        if (const auto* t = std::get_if<event::ActionTag>(&e); t && t->object == id && t->tag == tag) {
            ++n;
        }
    }
    return n;
}

} // namespace

TEST_CASE("orders: giving a traffic signal interrupts a running officer on the first tick") {
    auto setup = order_setup();
    setup.units["cop.e4p"].person.emplace().role = static_cast<std::int32_t>(PersonRole::Squad);
    Simulation sim(setup);
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {}, PlayerId{1});
    sim.execute(cmd::MoveTo{cop, {1200, 0, 0}, ActionInsert::NewList});
    run(sim, 1);
    Snapshot snapshot;
    sim.write_snapshot(snapshot);
    REQUIRE(snapshot.find(cop));
    REQUIRE(snapshot.find(cop)->speed == 200);
    REQUIRE((snapshot.find(cop)->pose.bits & kPoseRunning) != 0);
    const auto at = pos(sim, cop);
    auto signal = order(cop, OrderKind::Halt);
    signal.value = 250;
    std::string_view expected = "stopperson";
    SUBCASE("stop pedestrians") { signal.halt_type = 0; }
    SUBCASE("stop cars") {
        signal.halt_type = 1;
        expected = "stopvehicle";
    }
    SUBCASE("redirect cars") {
        signal.kind = OrderKind::Redirect;
        expected = "sendvehicle";
    }
    sim.execute(signal);
    for (int tick = 0; tick < 10; ++tick) {
        sim.tick();
        sim.write_snapshot(snapshot);
        const auto* officer = snapshot.find(cop);
        REQUIRE(officer);
        CHECK(officer->position == at);
        CHECK(officer->speed == 0);
        CHECK((officer->pose.bits & kPoseRunning) == 0);
        CHECK(officer->action == static_cast<int>(Action::Type::Order) + 1);
        CHECK(officer->pose.mode == static_cast<std::uint8_t>(signal.kind));
        CHECK(officer->pose.agent == signal.halt_type);
        CHECK((officer->pose.bits & kPoseActionClip) != 0);
        CHECK(sim.animation_name(officer->animation) == expected);
    }
    sim.execute(cmd::MoveTo{cop, {1200, 0, 0}, ActionInsert::NewList});
    run(sim, 1);
    CHECK(pos(sim, cop).x > at.x);
}

TEST_CASE("orders: a halt holds civilians in range until a tag clears it") {
    Simulation sim(order_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId near_p = spawn(sim, ObjectKind::Person, "civ.e4p", {100, 0, 0});
    const ObjectId far_p = spawn(sim, ObjectKind::Person, "civ.e4p", {2000, 0, 0});
    const ObjectId near_car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {-100, 100, 0});
    sim.execute(cmd::MoveTo{near_p, {1000, 0, 0}, ActionInsert::NewList});
    sim.execute(cmd::MoveTo{far_p, {3000, 0, 0}, ActionInsert::NewList});
    sim.execute(cmd::MoveTo{near_car, {-1000, 100, 0}, ActionInsert::NewList});
    auto halt = order(cop, OrderKind::Halt);
    halt.value = 250;
    halt.halt_type = 0; // persons
    sim.execute(halt);
    run(sim, 1);
    CHECK(pos(sim, near_p).x == doctest::Approx(100).epsilon(0.01));
    CHECK(pos(sim, far_p).x > 2050);
    CHECK(std::abs(pos(sim, near_car).x + 100) > 5); // vehicles were not halted
    CHECK_FALSE(sim.world().mover(near_car)->stopped_by_roadblock);
    CHECK(sim.world().mover(cop)->actions.size() == 1); // still halting

    auto stop = order(cop, OrderKind::Tag);
    stop.text = "stopped";
    sim.execute(stop);
    sim.tick();
    CHECK(count_tags(sim, cop, "stopped") == 1);
    run(sim, 1);
    CHECK(sim.world().mover(cop)->actions.empty());
    CHECK(pos(sim, near_p).x > 100); // walking again
}

TEST_CASE("orders: halting vehicles marks them stopped by the police; RedirectCar lets them go") {
    Simulation sim(order_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId car = spawn(sim, ObjectKind::Vehicle, "car.e4p", {-100, 100, 0});
    sim.execute(cmd::MoveTo{car, {-3000, 100, 0}, ActionInsert::NewList});
    sim.execute(cmd::SetHeading{cop, kPi});
    auto halt = order(cop, OrderKind::Halt);
    halt.value = 400;
    halt.halt_type = 2;
    sim.execute(halt);
    run(sim, 0.5f);
    const float x = pos(sim, car).x;
    run(sim, 1);
    CHECK(pos(sim, car).x == doctest::Approx(x));
    CHECK(sim.world().mover(car)->stopped_by_roadblock);

    sim.execute(order(cop, OrderKind::Tag)); // clears the halt
    sim.execute(order(car, OrderKind::RedirectCar));
    run(sim, 0.2f);
    CHECK_FALSE(sim.world().mover(car)->stopped_by_roadblock);
    CHECK(sim.world().mover(car)->halted_time <= 0);
}

TEST_CASE("orders: questioning turns a witness and sends the reply immediately") {
    model::Map map;
    map.groups = {{"public", {"first", "second"}}};
    map.preset = "public";
    Simulation sim(map, order_setup());
    const auto officer = spawn(sim, ObjectKind::Person, "cop", {}, PlayerId{1});
    const auto witness = spawn(sim, ObjectKind::Person, "visitor", {90, 0, 0});
    auto ask = order(officer, OrderKind::AskPerson);
    ask.target = witness;
    sim.execute(cmd::SetEquipment{officer, model::kEquipMegaphone});
    bool invalid = false;
    SUBCASE("the witness resumes the previously queued walk") {
        sim.execute(cmd::MoveTo{witness, {900, 0, 0}});
        sim.execute(ask);
        run(sim, 2);
        CHECK(pos(sim, witness).x == doctest::Approx(90));
        run(sim, 7);
        CHECK(pos(sim, witness).x > 90);
        return;
    }
    SUBCASE("the horizontal gap is exactly 50") {}
    SUBCASE("the witness has no reply") {
        sim.execute(cmd::SetMessageGroup{"missing", witness});
        invalid = true;
    }
    SUBCASE("the witness is too far away") {
        sim.execute(cmd::SetPosition{witness, {91, 0, 0}});
        invalid = true;
    }
    sim.execute(ask);
    sim.tick();
    const auto& w = sim.world();
    if (invalid) {
        CHECK(w.mover(officer)->actions.empty());
        CHECK(w.mover(witness)->actions.empty());
        CHECK(sim.messages().empty());
        CHECK(sim.equipment(officer) == model::kEquipMegaphone);
        return;
    }
    REQUIRE(sim.messages().size() == 1);
    CHECK(sim.messages().front().object == officer);
    CHECK(sim.messages().front().kind == MessageKind::Ticker);
    CHECK(sim.equipment(officer) == 0);
    REQUIRE_FALSE(w.mover(witness)->actions.empty());
    CHECK(w.mover(witness)->actions.back().type == Action::Type::Wait);
    for (int i = 1; i < 50; ++i) sim.tick();
    CHECK_FALSE(w.mover(officer)->actions.empty());
    CHECK(std::cos(w.mover(witness)->heading) < -0.99f);
    sim.tick();
    CHECK(w.mover(officer)->actions.empty());
    CHECK_FALSE(w.mover(witness)->actions.empty());
    run(sim, 4);
    CHECK(w.mover(witness)->actions.empty());
    CHECK(sim.messages().size() == 1);

    // Repeated questions draw fresh lines from the same person's group.
    for (int i = 0; i < 12; ++i) {
        sim.execute(ask);
        sim.tick();
    }
    bool first = false, second = false;
    for (const auto& msg : sim.messages()) {
        first |= msg.text == "first";
        second |= msg.text == "second";
    }
    CHECK(first);
    CHECK(second);
}

TEST_CASE("orders: negotiating in person checks range on approach and the target throughout") {
    Simulation sim(order_setup());
    const auto officer = spawn(sim, ObjectKind::Person, "cop", {}, PlayerId{1});
    const auto person = spawn(sim, ObjectKind::Person, "visitor", {140, 0, 0});
    auto talk = order(officer, OrderKind::Negotiate);
    sim.execute(talk);
    CHECK(sim.world().mover(officer)->actions.empty());
    talk.target = person;
    sim.execute(cmd::SetEquipment{officer, model::kEquipMegaphone});
    SUBCASE("beyond the two footprints plus 100") {
        sim.execute(cmd::SetPosition{person, {141, 0, 0}});
        sim.execute(talk);
        sim.tick();
        CHECK(sim.world().mover(officer)->actions.empty());
        CHECK(sim.equipment(officer) == model::kEquipMegaphone);
    }
    SUBCASE("a held pad cannot be discarded by negotiation") {
        sim.execute(cmd::SetEquipment{officer, model::kEquipJumppad});
        sim.execute(talk);
        sim.tick();
        CHECK(sim.equipment(officer) == model::kEquipJumppad);
        CHECK(sim.world().mover(officer)->actions.empty());
    }
    SUBCASE("a started conversation carries on while the person walks out of earshot") {
        bool aborted = false, completed = false;
        sim.set_mission_handler([&](const MissionCall& call) {
            if (call.name == "EActionNegotiate") {
                aborted |= call.kind == MissionCall::Kind::AbortAction;
                completed |= call.kind == MissionCall::Kind::PostAction;
            }
            return 0;
        });
        sim.execute(cmd::SetMissionActive{true});
        sim.execute(talk);
        sim.tick();
        CHECK(sim.equipment(officer) == 0);
        sim.execute(cmd::SetPosition{person, {800, 0, 0}});
        run(sim, 2.5f);
        CHECK_FALSE(sim.world().mover(officer)->actions.empty());
        CHECK_FALSE(completed);
        run(sim, 1);
        CHECK(sim.world().mover(officer)->actions.empty());
        CHECK(completed);
        CHECK_FALSE(aborted);
    }
    SUBCASE("a removed target aborts instead of completing the negotiation") {
        bool aborted = false, completed = false;
        sim.set_mission_handler([&](const MissionCall& call) {
            if (call.name == "EActionNegotiate") {
                aborted |= call.kind == MissionCall::Kind::AbortAction;
                completed |= call.kind == MissionCall::Kind::PostAction;
            }
            return 0;
        });
        sim.execute(cmd::SetMissionActive{true});
        sim.execute(talk);
        run(sim, 1);
        sim.execute(cmd::Remove{person});
        run(sim, 4);
        CHECK(aborted);
        CHECK_FALSE(completed);
    }
}

TEST_CASE("orders: sending people away makes civilians in range flee") {
    Simulation sim(order_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId near_p = spawn(sim, ObjectKind::Person, "civ.e4p", {100, 0, 0});
    const ObjectId far_p = spawn(sim, ObjectKind::Person, "civ.e4p", {1500, 0, 0});
    auto send = order(cop, OrderKind::SendPeople);
    send.point = {0, 0, 0};
    send.value = 250;
    sim.execute(send);
    run(sim, 2);
    CHECK(pos(sim, near_p).x > 150);
    CHECK(pos(sim, far_p).x == doctest::Approx(1500));
}

TEST_CASE("orders: pick up hides the object, it rides along, drop puts it down") {
    Simulation sim(order_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId block = spawn(sim, ObjectKind::Object, "roadblock.e4p", {100, 0, 0});
    auto pick = order(cop, OrderKind::PickUp);
    pick.target = block;
    sim.execute(pick);
    run(sim, 0.5f);
    const Mover* m = sim.world().mover(cop);
    REQUIRE(m);
    REQUIRE(m->carried_objects.size() == 1);
    CHECK((sim.world().flags(sim.world().slot(block)) & kHidden) != 0);
    // A second pick up is refused while carrying.
    sim.execute(pick);
    run(sim, 0.1f);
    CHECK(sim.world().mover(cop)->actions.empty());

    sim.execute(cmd::MoveTo{cop, {500, 0, 0}, ActionInsert::NewList});
    run(sim, 10);
    CHECK(pos(sim, block).x == doctest::Approx(pos(sim, cop).x).epsilon(0.01));

    sim.execute(order(cop, OrderKind::Drop));
    run(sim, 0.5f);
    CHECK(sim.world().mover(cop)->carried_objects.empty());
    CHECK((sim.world().flags(sim.world().slot(block)) & kHidden) == 0);
    CHECK(distance_xy(pos(sim, block), pos(sim, cop)) > 10);
    // Nothing left to drop.
    sim.execute(order(cop, OrderKind::Drop));
    run(sim, 0.1f);
    CHECK(sim.world().mover(cop)->actions.empty());
}

TEST_CASE("orders: a helicopter evacuates a house or one person into its transports") {
    Simulation sim(order_setup());
    const ObjectId heli = spawn(sim, ObjectKind::Vehicle, "heli.e4p", {0, 0, 0}, PlayerId{1});
    const ObjectId house = spawn(sim, ObjectKind::OpenHouse, "house.e4p", {5000, 0, 0});
    const ObjectId a = spawn(sim, ObjectKind::Person, "civ.e4p", {100, 0, 0});
    const ObjectId b = spawn(sim, ObjectKind::Person, "civ.e4p", {150, 0, 0});
    const ObjectId c = spawn(sim, ObjectKind::Person, "civ.e4p", {200, 0, 0});
    const ObjectId squad = spawn(sim, ObjectKind::Person, "cop.e4p", {250, 0, 0}, PlayerId{1});
    (void)house;
    (void)squad;
    auto one = order(heli, OrderKind::EvacuatePerson);
    one.target = a;
    sim.execute(one);
    run(sim, 0.5f);
    CHECK(sim.world().mover(heli)->transports.size() == 1);
    CHECK(sim.world().mover(a)->vehicle == heli);

    sim.execute(order(heli, OrderKind::Evacuate)); // everyone around, room for one more
    run(sim, 0.5f);
    CHECK(sim.world().mover(heli)->transports.size() == 2);
    CHECK_FALSE(sim.world().mover(squad)->vehicle); // squad members stay
    const int aboard = (sim.world().mover(b)->vehicle ? 1 : 0) + (sim.world().mover(c)->vehicle ? 1 : 0);
    CHECK(aboard == 1);
}

TEST_CASE("orders: suspect radar visibility and the overhead flight symbol") {
    Simulation sim(order_setup());
    const ObjectId p = spawn(sim, ObjectKind::Person, "g.e4p", {});
    Snapshot snapshot;
    const auto markers = [&] {
        sim.write_snapshot(snapshot);
        return snapshot.find(p)->flags & (kSuspectOnRadar | kFleeingSuspect);
    };
    sim.execute(cmd::SetPersonBehaviour{p, cmd::BehaviourSetting::Fleeing, 0, true, {}});
    CHECK(markers() == 0); // panicking civilian
    sim.execute(cmd::SetPersonBehaviour{p, cmd::BehaviourSetting::Fleeing, 0, false, {}});
    sim.execute(cmd::SetPersonValue{p, PersonValue::Role, static_cast<float>(PersonRole::Gangster)});
    CHECK(markers() == kSuspectOnRadar);
    sim.execute(cmd::SetPersonBehaviour{p, cmd::BehaviourSetting::Fleeing, 0, true, {}});
    CHECK(markers() == (kSuspectOnRadar | kFleeingSuspect));
    sim.execute(cmd::SetPersonValue{p, PersonValue::GangsterSymbolDisabled, 1});
    CHECK(markers() == 0);
    sim.execute(cmd::SetPersonValue{p, PersonValue::GangsterSymbolDisabled, 0});
    CHECK(markers() == (kSuspectOnRadar | kFleeingSuspect));
    sim.execute(cmd::SetPersonBehaviour{p, cmd::BehaviourSetting::Fleeing, 0, false, {}});
    CHECK(markers() == kSuspectOnRadar);
    SUBCASE("injury") { sim.execute(cmd::InjurePerson{p, InjuryReason::Shot}); }
    SUBCASE("arrest") {
        const auto officer = spawn(sim, ObjectKind::Person, "cop.e4p", {50, 0, 0}, PlayerId{1});
        sim.execute(cmd::Arrest{officer, p, false, ActionInsert::NewList});
        run(sim, 3);
        REQUIRE(sim.persons().find(p)->arrested);
    }
    CHECK(markers() == 0);
}

TEST_CASE("orders: gangster symbol value and invalid orders") {
    Simulation sim(order_setup());
    const ObjectId p = spawn(sim, ObjectKind::Person, "g.e4p", {0, 0, 0});
    CHECK_FALSE(sim.persons().find(p)->gangster_symbol_disabled);
    sim.execute(cmd::SetPersonValue{p, PersonValue::GangsterSymbolDisabled, 1});
    CHECK(sim.persons().find(p)->gangster_symbol_disabled);
    sim.execute(cmd::SetPersonValue{p, PersonValue::GangsterSymbolDisabled, 0});
    CHECK_FALSE(sim.persons().find(p)->gangster_symbol_disabled);

    auto bad = order(p, OrderKind::Halt);
    bad.value = std::numeric_limits<float>::quiet_NaN();
    sim.execute(bad);
    CHECK(sim.world().mover(p)->actions.empty());
    bad.value = 100;
    bad.halt_type = 7;
    sim.execute(bad);
    CHECK(sim.world().mover(p)->actions.empty());
}

TEST_CASE("traffic control: a halt applies only to the approach the officer faces and clears on release") {
    Simulation sim(order_setup());
    const ObjectId cop = spawn(sim, ObjectKind::Person, "cop.e4p", {}, PlayerId{1});
    const auto car = [&](Vec3 at, float angle, PlayerId owner = kNoPlayer) {
        const auto id = spawn(sim, ObjectKind::Vehicle, "car.e4p", at, owner);
        sim.execute(cmd::SetHeading{id, angle});
        return id;
    };
    const auto approaching = car({370, 0, 0}, kPi);
    const auto behind = car({-200, 0, 0}, 0);
    const auto leaving = car({160, 180, 0}, 0);
    const auto crossing = car({100, -180, 0}, kPi / 2);
    const auto owned = car({370, -180, 0}, kPi, PlayerId{1});
    auto halt = order(cop, OrderKind::Halt);
    halt.halt_type = 1;
    halt.value = 300;
    sim.execute(halt);
    sim.tick();
    CHECK(sim.world().mover(approaching)->stopped_by_roadblock);
    for (const auto id : {behind, leaving, crossing, owned}) {
        CHECK_FALSE(sim.world().mover(id)->stopped_by_roadblock);
    }
    sim.execute(cmd::SetHeading{cop, kPi});
    sim.tick();
    CHECK_FALSE(sim.world().mover(approaching)->stopped_by_roadblock);
    CHECK(sim.world().mover(behind)->stopped_by_roadblock);
    sim.execute(cmd::ClearActions{cop});
    sim.tick();
    CHECK_FALSE(sim.world().mover(behind)->stopped_by_roadblock);
}

TEST_CASE("orders: negotiation can target an occupied building while questioning needs a person") {
    Simulation sim(order_setup());
    const auto officer = spawn(sim, ObjectKind::Person, "cop.e4p", {}, PlayerId{1});
    const auto plane = spawn(sim, ObjectKind::OpenHouse, "plane.e4p", {246, 0, 0});
    auto action = order(officer, OrderKind::AskPerson);
    action.target = plane;
    sim.execute(action);
    run(sim, 0.3f);
    CHECK(sim.world().mover(officer)->actions.empty());
    bool complete = false, scouted = false;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::PreAction && call.name == "EActionScout" &&
            call.params[0] == static_cast<int>(plane.value)) scouted = true;
        if (call.kind == MissionCall::Kind::PostAction && call.name == "EActionNegotiate" &&
            call.params[0] == static_cast<int>(plane.value)) complete = true;
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    action.kind = OrderKind::Negotiate;
    sim.execute(action);
    run(sim, 0.3f);
    CHECK(sim.world().mover(officer)->actions.empty());
    CHECK(sim.equipment(officer) == 0);
    sim.execute(cmd::SetPosition{officer, {1, 0, 0}}); // horizontal edge gap of 225
    sim.execute(action);
    run(sim, 4.8f);
    CHECK(sim.equipment(officer) == model::kEquipMegaphone);
    CHECK_FALSE(complete);
    run(sim, 0.4f);
    CHECK(complete);
    action.kind = OrderKind::ScoutHouse;
    sim.execute(action);
    run(sim, 1);
    CHECK(scouted);
    CHECK_FALSE(sim.world().mover(officer)->actions.empty());
    run(sim, 6);
    CHECK((sim.world().flags(sim.world().slot(plane)) & kRoofOff) != 0);
    CHECK_FALSE(sim.world().mover(officer)->actions.empty());
    sim.execute(cmd::ClearActions{officer});
    sim.tick();
    CHECK((sim.world().flags(sim.world().slot(plane)) & kRoofOff) == 0);
}

TEST_CASE("orders: a scout reveals the house without operating its entrance") {
    auto setup = order_setup();
    setup.units["house"].doors = {{{120, 0, 0}, model::DoorUse::None, true, {}, {}, 1}};
    Simulation sim(setup);
    const auto& w = sim.world();
    const auto scout = spawn(sim, ObjectKind::Person, "scout", {}, PlayerId{1});
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house", {770, 0, 0});
    const auto open = [&] { return (w.flags(w.slot(house)) & kRoofOff) != 0; };
    auto scan = order(scout, OrderKind::ScoutHouse);
    scan.target = house;
    sim.execute(cmd::SetEquipment{scout, model::kEquipLaptop});
    sim.execute(scan);
    run(sim, 2);
    REQUIRE_FALSE(w.mover(scout)->actions.empty());
    CHECK(sim.animation_name(w.mover(scout)->actions.front().path) == "scout_sitdown");
    CHECK(sim.equipment(scout) == model::kEquipLaptop);
    run(sim, 3.5f);
    REQUIRE_FALSE(w.mover(scout)->actions.empty());
    CHECK(sim.animation_name(w.mover(scout)->actions.front().path) == "scout_work");
    CHECK(sim.equipment(scout) == 0);
    CHECK_FALSE(open());
    run(sim, 1);
    CHECK(open());
    run(sim, 3);
    CHECK(open());
    CHECK(w.house_state(house).doors.empty());

    SUBCASE("moving outside 750 releases the view") {
        sim.execute(cmd::SetPosition{scout, {-1, 0, 0}});
        sim.tick();
        CHECK(w.mover(scout)->actions.empty());
        CHECK_FALSE(open());
        CHECK(sim.equipment(scout) == model::kEquipLaptop);
    }
    SUBCASE("a second scout maintains the view after removal") {
        const auto second = spawn(sim, ObjectKind::Person, "other", {200, 0, 0}, PlayerId{1});
        scan.object = second;
        sim.execute(scan);
        run(sim, 7);
        sim.execute(cmd::Remove{scout});
        sim.tick();
        CHECK(open());
        sim.execute(cmd::ClearActions{second});
        sim.tick();
        CHECK_FALSE(open());
    }
    SUBCASE("a script still holds the roof open") {
        sim.execute(cmd::ShowCeiling{house, false});
        sim.execute(cmd::ClearActions{scout});
        sim.tick();
        CHECK(open());
    }
}

TEST_CASE("orders: area scouting plays the laptop, scans once and releases the queue") {
    auto setup = order_setup();
    setup.scout_laptop_seconds = 3;
    Simulation sim(setup);
    const auto scout = spawn(sim, ObjectKind::Person, "scout", {}, PlayerId{1});
    sim.execute(order(scout, OrderKind::ScoutHouse));
    sim.execute(cmd::Wait{scout, 10, ActionInsert::Append});
    Snapshot snapshot;
    model::FireFrame effects;
    const auto scans = [&] {
        sim.write_snapshot(snapshot);
        write_fire_frame(snapshot, {}, 0, effects);
        return effects.scans.size();
    };
    run(sim, 4.5f);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds().front().path == kScoutLaptop);
    CHECK(scans() == 0);
    run(sim, 2);
    REQUIRE(scans() == 1);
    CHECK(effects.scans.front().source == scout.value);
    run(sim, 3);
    CHECK(scans() == 0);
    REQUIRE_FALSE(sim.world().mover(scout)->actions.empty());
    CHECK(sim.animation_name(sim.world().mover(scout)->actions.front().path) == "scout_standup");
    run(sim, 3);
    REQUIRE_FALSE(sim.world().mover(scout)->actions.empty());
    CHECK(sim.world().mover(scout)->actions.front().type == Action::Type::Wait);
}

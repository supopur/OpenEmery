// Equipment and hoses in the simulation: taking equipment from vehicles, hoses on
// hydrants and vehicle connectors, the hose's length, no water without a connected hose,
// cooling (docs/sim.md, "Equipment and hoses").
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output, float res = 0) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ignition;
    m.heat_output = output;
    m.burn_time = 120;
    m.growth_time = 20;
    m.cooling = 100;
    m.heat_resistance = res;
    return m;
}

const model::FireMaterials& materials() {
    static const model::FireMaterials m{{
        material("Wood", 2000, 1500),
        material("Car", 50000, 2000, 150),
        material("Person", 1, 1, 50),
    }};
    return m;
}

// A water tender 600 long and 120 wide with two hose connectors, hoses and extinguishers in
// its lockers; a hydrant; a crate that burns.
SimSetup setup() {
    SimSetup s;
    model::UnitPrototype gtf;
    gtf.type = 200; // VT_FIREFIGHTERS_GTF
    gtf.passengers = 2;
    gtf.carries = model::kEquipFireHose | model::kEquipFireExtinguisher;
    gtf.object_flags = (1u << 19) | (1u << 16); // OF_HAS_HOSE, OF_HAS_FIRE_EXTINGUISHER
    gtf.connectors = {{-140, 45, 30}, {-140, -45, 30}};
    gtf.doors = {{{-60, -60, 60}, model::DoorUse::Equipment, false}};
    s.units["gtf.e4p"] = gtf;
    s.vehicle_sizes["gtf.e4p"] = {600, 120};
    model::UnitPrototype hydrant;
    hydrant.hydrant = true;
    s.units["hydrant.e4p"] = hydrant;
    s.fire.materials = &materials();
    s.fire.prototypes["gtf.e4p"].material = "Car";
    s.fire.prototypes["crate.e4p"].material = "Wood";
    s.hoses.hose_length = 2000;
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, kNoPlayer});
    return id;
}

Vec3 pos(const Simulation& sim, ObjectId id) {
    return sim.world().position(sim.world().slot(id));
}

bool run_until_idle(Simulation& sim, ObjectId id, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
        const Mover* m = sim.world().mover(id);
        if (!m || m->actions.empty()) {
            return true;
        }
    }
    return false;
}

void run(Simulation& sim, float seconds) {
    const auto ticks = static_cast<int>(seconds / sim.dt());
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

bool last_action(const Simulation& sim, ObjectId id, Action::Type type, bool success) {
    for (const auto& e : sim.events()) {
        if (const auto* f = std::get_if<event::ActionFinished>(&e); f && f->object == id && f->action == type) {
            return f->success == success;
        }
    }
    return false;
}

} // namespace

TEST_CASE("sim equipment: data of units, hydrants and connectors") {
    Simulation sim(setup());
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 0, 0});
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {1000, 0, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {0, 1000, 0});
    CHECK(sim.carried_equipment(gtf) == (model::kEquipFireHose | model::kEquipFireExtinguisher));
    CHECK((sim.object_flags(gtf) & (1u << 19)) != 0);
    CHECK(sim.is_hydrant(hydrant));
    CHECK_FALSE(sim.is_hydrant(crate));
    CHECK_FALSE(sim.hydrant_in_use(hydrant));
    CHECK(sim.connector_count(gtf) == 2);
    CHECK(sim.connector_count(hydrant) == 0);
    // Heading 0: the connector at +y is on the left, the nearest to a person there.
    CHECK(sim.free_connector(gtf, {0, 500, 0}) == 0);
    CHECK(sim.free_connector(gtf, {0, -500, 0}) == 1);
    const auto stand = sim.connector_stand_point(gtf, 1, 40);
    REQUIRE(stand);
    CHECK(stand->x == doctest::Approx(-140));
    CHECK(stand->y == doctest::Approx(-100));

    sim.execute(cmd::SetObjectFlags{crate, 128}); // OF_COOLABLE
    CHECK(sim.object_flags(crate) == 128);
}

TEST_CASE("sim equipment: taking and putting away equipment") {
    Simulation sim(setup());
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {-60, -200, 0});
    const ObjectId far = spawn(sim, ObjectKind::Person, "", {3000, 0, 0});

    sim.execute(cmd::GetEquipment{ff, gtf, model::kEquipFireHose, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.equipment(ff) == model::kEquipFireHose);
    // Swap for an extinguisher; the vehicle carries no axe; too far away.
    sim.execute(cmd::GetEquipment{ff, gtf, model::kEquipFireExtinguisher, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.equipment(ff) == model::kEquipFireExtinguisher);
    sim.execute(cmd::GetEquipment{ff, gtf, model::kEquipFireAxe, ActionInsert::NewList});
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::GetEquipment, false));
    CHECK(sim.equipment(ff) == model::kEquipFireExtinguisher);
    sim.execute(cmd::GetEquipment{far, gtf, model::kEquipFireHose, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.equipment(far) == 0);

    sim.execute(cmd::RemoveEquipment{ff, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.equipment(ff) == 0);

    // Players may take equipment; only the game sets it directly.
    sim.execute(CommandMessage{PlayerId{1}, cmd::SetEquipment{ff, model::kEquipFireAxe}});
    CHECK(sim.equipment(ff) == 0);
}

TEST_CASE("sim equipment: a centre marker on a rotated truck ends on the firefighter's side") {
    Simulation sim(setup());
    const auto truck = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "gtf.e4p", "", {}, kPi / 2, kNoPlayer});
    const auto ff = spawn(sim, ObjectKind::Person, "", {500, 0, 0});
    sim.watch(ff);
    sim.execute(cmd::MoveTo{ff, pos(sim, truck)});
    sim.execute(cmd::TurnTo{ff, pos(sim, truck), ActionInsert::Append});
    sim.execute(cmd::GetEquipment{ff, truck, model::kEquipFireHose});
    sim.tick();
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.watched_route.size() >= 2);
    CHECK(snap.watched_route.back().x >= 78);
    REQUIRE(run_until_idle(sim, ff, 10));
    CHECK(pos(sim, ff).x >= 78);
    CHECK(sim.equipment(ff) == model::kEquipFireHose);
}

TEST_CASE("sim equipment: following a long truck reaches its rear and advances to pickup") {
    Simulation sim(setup());
    const auto truck = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto ff = spawn(sim, ObjectKind::Person, "", {-1000, 0, 0});
    cmd::PushOrder follow;
    follow.object = ff;
    follow.kind = OrderKind::Follow;
    follow.target = truck;
    sim.execute(follow);
    sim.execute(cmd::GetEquipment{ff, truck, model::kEquipFireExtinguisher});
    sim.tick();
    sim.execute(cmd::SetPosition{truck, {300, 0, 0}}); // force a new approach
    REQUIRE(run_until_idle(sim, ff, 20));
    CHECK(pos(sim, ff).x <= -18);
    CHECK(sim.equipment(ff) == model::kEquipFireExtinguisher);
}

TEST_CASE("sim equipment: putting away a roadblock needs no route to the origin") {
    for (const float origin_x : {-1024.0f, 1024.0f}) {
        CAPTURE(origin_x);
        model::Map map;
        map.terrain = {17, 9, 128, {origin_x, -256}, std::vector<float>(17 * 9, -32)};
        map.cell_grid.resize(256 * 256);
        Simulation sim(map, {});
        const Vec3 at{origin_x + 512, 256, -32};
        const auto officer = spawn(sim, ObjectKind::Person, "", at);
        sim.execute(cmd::SetEquipment{officer, model::kEquipRoadblock});
        REQUIRE(sim.equipment(officer) == model::kEquipRoadblock);

        sim.execute(cmd::RemoveEquipment{officer, ActionInsert::NewList});
        sim.tick();
        CHECK(last_action(sim, officer, Action::Type::RemoveEquipment, true));
        CHECK(sim.equipment(officer) == 0);
        CHECK(pos(sim, officer) == at);
    }
}

TEST_CASE("sim equipment: scripted pickup does not advertise equipment or relax ordinary actions") {
    auto s = setup();
    s.units["gtf.e4p"].carries = 0;
    s.units["gtf.e4p"].object_flags = 0;
    Simulation sim(s);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto ff = spawn(sim, ObjectKind::Person, "", {-140, 150, 0});

    sim.execute(cmd::GetEquipment{ff, ff, model::kEquipShears});
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::GetEquipment, false));
    sim.execute(cmd::GetEquipment{ff, ff, model::kEquipShears, ActionInsert::Append, true});
    sim.tick();
    CHECK(sim.equipment(ff) == model::kEquipShears);
    CHECK(sim.carried_equipment(ff) == 0);

    sim.execute(cmd::GetEquipment{ff, truck, model::kEquipFireHose});
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::GetEquipment, false));
    CHECK(sim.equipment(ff) == model::kEquipShears);
    sim.execute(cmd::GetEquipment{ff, truck, model::kEquipFireHose, ActionInsert::Append, true});
    sim.tick();
    REQUIRE(sim.equipment(ff) == model::kEquipFireHose);
    CHECK(sim.carried_equipment(truck) == 0);
    CHECK((sim.object_flags(truck) & (1u << 19)) == 0);
    sim.execute(cmd::UseEquipment{ff, truck, 0, {}, 0, ActionInsert::NewList});
    sim.tick();
    REQUIRE(sim.hose_of(ff));
    CHECK(sim.hose_of(ff)->source == truck);
}

TEST_CASE("sim equipment: scripted pickup respects the source, reach, compartments and stock") {
    auto s = setup();
    s.hoses.vehicle_stock = 1;
    model::UnitChild locker;
    locker.name = "locker";
    locker.instantiate = true;
    locker.carries = model::kEquipChainsaw;
    s.units["van.e4p"].children.push_back(locker);
    Simulation sim(s);
    const auto van = spawn(sim, ObjectKind::Vehicle, "van.e4p", {});
    const auto far = spawn(sim, ObjectKind::Vehicle, "van.e4p", {3000, 0, 0});
    const auto ff = spawn(sim, ObjectKind::Person, "", {0, 150, 0});
    const auto other = spawn(sim, ObjectKind::Person, "", {100, 150, 0});
    const auto crate = spawn(sim, ObjectKind::Object, "crate.e4p", {0, 250, 0});
    const auto unplaced = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "van.e4p", "", {}, 0, kNoPlayer, true});
    const auto denied = [&](ObjectId source, std::uint32_t item) {
        sim.execute(cmd::GetEquipment{ff, source, item, ActionInsert::NewList, true});
        sim.tick();
        CHECK(last_action(sim, ff, Action::Type::GetEquipment, false));
        CHECK(sim.equipment(ff) == 0);
    };
    denied(kNoObject, model::kEquipFireAxe);
    denied(other, model::kEquipFireAxe);
    denied(crate, model::kEquipFireAxe);
    denied(unplaced, model::kEquipFireAxe);
    denied(far, model::kEquipFireAxe);
    denied(van, 0);
    denied(van, model::kEquipFireAxe | model::kEquipChainsaw);

    sim.execute(cmd::SetChildEnabled{van, "locker", false});
    denied(van, model::kEquipChainsaw);
    sim.execute(cmd::SetChildEnabled{van, "locker", true});
    sim.execute(cmd::GetEquipment{ff, van, model::kEquipChainsaw});
    sim.tick();
    CHECK(sim.equipment(ff) == model::kEquipChainsaw);

    // The script stocks axes independently of the van's prototype and its locker.
    sim.execute(cmd::GetEquipment{ff, van, model::kEquipFireAxe, ActionInsert::Append, true});
    sim.tick();
    CHECK(sim.equipment(ff) == model::kEquipFireAxe);
    sim.execute(cmd::GetEquipment{other, van, model::kEquipFireAxe, ActionInsert::Append, true});
    sim.tick();
    CHECK(last_action(sim, other, Action::Type::GetEquipment, false));
    CHECK(sim.equipment(other) == 0);
}

TEST_CASE("sim equipment: scripted pickup authority is local to the game") {
    Simulation sim(setup());
    const auto ff = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {}, 0, PlayerId{1}});
    const cmd::GetEquipment pickup{ff, ff, model::kEquipFireAxe, ActionInsert::Append, true};
    sim.execute(CommandMessage{PlayerId{1}, pickup});
    CHECK_FALSE(sim.take_rejection().empty());
    sim.tick();
    CHECK(sim.equipment(ff) == 0);

    Bytes bytes;
    encode({kSystemPlayer, pickup}, bytes);
    ByteReader reader(bytes);
    auto decoded = decode(reader);
    REQUIRE(decoded.ok());
    sim.execute(*decoded);
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::GetEquipment, false));
    CHECK(sim.equipment(ff) == 0);
}

TEST_CASE("sim equipment: hoses on hydrants and connectors") {
    Simulation sim(setup());
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 0, 0});
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {1000, 0, 0});
    const ObjectId a = spawn(sim, ObjectKind::Person, "", {1100, 0, 0});
    const ObjectId b = spawn(sim, ObjectKind::Person, "", {1000, 120, 0});
    const ObjectId c = spawn(sim, ObjectKind::Person, "", {-140, 150, 0});
    const ObjectId d = spawn(sim, ObjectKind::Person, "", {-140, -150, 0});
    const ObjectId e = spawn(sim, ObjectKind::Person, "", {-100, -150, 0});

    // Without a hose nothing connects.
    sim.execute(cmd::UseEquipment{a, hydrant, 0, {}, 1, ActionInsert::NewList});
    run(sim, 1.2f);
    CHECK_FALSE(sim.hydrant_in_use(hydrant));
    for (const ObjectId p : {a, b, c, d, e}) {
        sim.execute(cmd::SetEquipment{p, model::kEquipFireHose});
    }
    // The coupling ignores the time argument on both attachment and removal.
    sim.execute(cmd::UseEquipment{a, hydrant, 0, {}, 1, ActionInsert::NewList});
    sim.tick();
    REQUIRE(sim.hose_of(a));
    CHECK(sim.hose_of(a)->source == hydrant);
    CHECK(sim.hose_of(a)->id != 0);
    CHECK(sim.hydrant_in_use(hydrant));
    CHECK(sim.hose_at(hydrant) == sim.hose_of(a));
    // One hose per hydrant.
    sim.execute(cmd::UseEquipment{b, hydrant, 0, {}, 0, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(sim.hose_of(b));
    CHECK(last_action(sim, b, Action::Type::UseEquipment, false));

    // Two connectors on the tender: the nearest free one each, then none is left.
    sim.execute(cmd::UseEquipment{c, gtf, 0, {}, 0, ActionInsert::NewList});
    sim.execute(cmd::UseEquipment{d, gtf, 0, {}, 0, ActionInsert::NewList});
    sim.tick();
    REQUIRE(sim.hose_of(c));
    REQUIRE(sim.hose_of(d));
    CHECK(sim.hose_of(c)->connector == 0);
    CHECK(sim.hose_of(d)->connector == 1);
    CHECK(sim.used_connectors(gtf) == 2);
    CHECK(sim.free_connector(gtf, {}) == -1);
    // CheckFreeConnector drops the rest of the order when the tender is full.
    sim.execute(cmd::CheckFreeConnector{e, gtf, ActionInsert::NewList});
    sim.execute(cmd::UseEquipment{e, gtf, 0, {}, 0, ActionInsert::Append});
    sim.tick();
    CHECK(sim.world().mover(e)->actions.empty());
    CHECK_FALSE(sim.hose_of(e));

    // Using the hose on what it is connected to takes it off; the person keeps the hose.
    sim.execute(cmd::UseEquipment{a, gtf, 0, {}, 10, ActionInsert::NewList});
    sim.tick();
    REQUIRE(sim.hose_of(a));
    sim.execute(cmd::UseEquipment{a, hydrant, 0, {}, 10, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(sim.hose_of(a));
    CHECK_FALSE(sim.hydrant_in_use(hydrant));
    CHECK(sim.equipment(a) == model::kEquipFireHose);
    sim.execute(cmd::UseEquipment{d, gtf, 0, {}, 10, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(sim.hose_of(d));
    CHECK(sim.used_connectors(gtf) == 1);
    sim.execute(cmd::UseEquipment{d, gtf, 0, {}, 1, ActionInsert::NewList});
    sim.tick();
    REQUIRE(sim.hose_of(d));
    // Putting the hose away disconnects it; the game can do both directly.
    sim.execute(cmd::RemoveEquipment{c, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(sim.hose_of(c));
    CHECK(sim.used_connectors(gtf) == 1);
    sim.execute(cmd::ConnectHose{b, hydrant, -1});
    CHECK(sim.hose_of(b));
    sim.execute(cmd::DisconnectHose{b});
    CHECK_FALSE(sim.hose_of(b));

    // Snapshots draw each hose from its start to the holder.
    Snapshot snap;
    sim.tick();
    sim.write_snapshot(snap);
    REQUIRE(snap.hoses.size() == 1);
    CHECK(snap.hoses[0].holder == d);
    CHECK(distance_xy(snap.hoses[0].from, *sim.connector_position(gtf, 1)) < 1);
}

TEST_CASE("sim equipment: a remote disconnect cannot detach a hose after a failed approach") {
    Simulation sim(setup());
    const auto ff = spawn(sim, ObjectKind::Person, "", {});
    const auto hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireHose});
    sim.execute(cmd::ConnectHose{ff, hydrant, -1});
    REQUIRE(sim.hose_of(ff));
    sim.execute(cmd::SetPosition{ff, {800, 0, 0}});
    sim.execute(cmd::UseEquipment{ff, hydrant, 0, {}, 10, ActionInsert::NewList});
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::UseEquipment, false));
    CHECK(sim.hose_of(ff));
}

TEST_CASE("sim equipment: the shears still use the script duration in seconds") {
    Simulation sim(setup());
    const auto ff = spawn(sim, ObjectKind::Person, "", {100, 0, 0});
    const auto car = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto patient = spawn(sim, ObjectKind::Person, "", {});
    sim.execute(cmd::SetEnclosedPerson{car, patient});
    sim.execute(cmd::SetEquipment{ff, model::kEquipShears});
    sim.execute(cmd::UseEquipment{ff, car, 0, {}, 10, ActionInsert::NewList});
    run(sim, 9.9f);
    CHECK(sim.world().mover(car)->enclosed_person == patient);
    run(sim, 0.2f);
    CHECK_FALSE(sim.world().mover(car)->enclosed_person);
}

TEST_CASE("sim equipment: a hose holder stops where the hose ends") {
    Simulation sim(setup());
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {0, 0, 0});
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 1000, 0});
    const ObjectId a = spawn(sim, ObjectKind::Person, "", {100, 0, 0});
    const ObjectId b = spawn(sim, ObjectKind::Person, "", {-140, 1150, 0});
    sim.execute(cmd::SetEquipment{a, model::kEquipFireHose});
    sim.execute(cmd::SetEquipment{b, model::kEquipFireHose});
    sim.execute(cmd::ConnectHose{a, hydrant, -1});
    sim.execute(cmd::ConnectHose{b, gtf, -1});
    REQUIRE(sim.hose_of(a));
    REQUIRE(sim.hose_of(b));

    sim.execute(cmd::MoveWithHose{a, {5000, 0, 0}, ActionInsert::NewList});
    CHECK(run_until_idle(sim, a, 60));
    CHECK(distance_xy(pos(sim, a), {0, 0, 0}) == doctest::Approx(2000).epsilon(0.01));
    CHECK(sim.hose_of(a)); // still connected
    // A plain move is held back the same way.
    sim.execute(cmd::MoveTo{a, {0, -5000, 0}, ActionInsert::NewList});
    CHECK(run_until_idle(sim, a, 60));
    CHECK(distance_xy(pos(sim, a), {0, 0, 0}) <= 2001);

    // The tender is moved far away: its hose comes off.
    sim.execute(cmd::SetPosition{gtf, {0, 8000, 0}});
    sim.tick();
    CHECK_FALSE(sim.hose_of(b));
    CHECK(sim.used_connectors(gtf) == 0);
    // The holder is removed: its hose comes off the hydrant.
    sim.execute(cmd::Remove{a});
    sim.tick();
    CHECK_FALSE(sim.hydrant_in_use(hydrant));
}

TEST_CASE("sim equipment: no water without a connected hose") {
    Simulation sim(setup());
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {0, 0, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {300, 0, 0});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireHose});
    sim.execute(cmd::Ignite{crate, {}, 0});
    run(sim, 5);
    REQUIRE(sim.fire().is_burning(crate));

    cmd::ExtinguishAction spray;
    spray.object = ff;
    spray.target = crate;
    spray.point = {600, 0, 0};
    spray.agent = Agent::WaterSpray;
    spray.rate = 3.33f;
    spray.insert = ActionInsert::NewList;
    sim.execute(spray);
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::Extinguish, false));
    CHECK(sim.fire().is_burning(crate));

    sim.execute(cmd::ConnectHose{ff, hydrant, -1});
    sim.execute(spray);
    CHECK(run_until_idle(sim, ff, 300));
    CHECK_FALSE(sim.fire().is_burning(crate));
}

TEST_CASE("sim equipment: a connected hose can spray from farther away than an extinguisher") {
    auto s = setup();
    s.fire.params.fire_extinguish_time_scale = 0.001f;
    Simulation sim(s);
    const auto hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {});
    const auto ff = spawn(sim, ObjectKind::Person, "", {100, 0, 0});
    const auto crate = spawn(sim, ObjectKind::Object, "crate.e4p", {1100, 0, 0});
    sim.execute(cmd::SetCommandable{ff, true});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::Ignite{crate, {}, 0});
    run(sim, 2);
    REQUIRE(sim.world().mover(ff)->actions.empty());
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireHose});
    sim.execute(cmd::ConnectHose{ff, hydrant, -1});
    REQUIRE(sim.hose_of(ff));
    run(sim, 2);
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.agent_jets.size() == 1);
    CHECK(snap.agent_jets.front().source == ff);
    CHECK(pos(sim, ff).x == doctest::Approx(100));
}

TEST_CASE("sim equipment: cooling keeps an object from catching fire") {
    Simulation sim(setup());
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {300, 0, 0});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::Ignite{crate, {}, 100}); // heat, below what ignites it
    REQUIRE_FALSE(sim.fire().is_burning(crate));
    const float before = sim.fire().ignition_dose(crate);
    REQUIRE(before > 0);

    sim.execute(cmd::CoolAction{ff, crate, Agent::WaterSpray, ExtinguishMode::Hand, 2, ActionInsert::NewList});
    run(sim, 10);
    CHECK(sim.fire().ignition_dose(crate) < before * 0.5f);
    // Cooling goes on until another order.
    const Mover* m = sim.world().mover(ff);
    REQUIRE_FALSE(m->actions.empty());
    CHECK(m->actions.front().type == Action::Type::Cool);
    sim.execute(cmd::TurnBase{ff, {0, 600, 0}, ActionInsert::NewList});
    sim.tick();
    CHECK(m->actions.empty());
    CHECK(m->base_heading == doctest::Approx(heading_to(pos(sim, ff), {0, 600, 0})));
}

// Each placeholder of HoseRules switched away from its default (docs/legacy/behaviour.md,
// "Equipment and hoses"): an answer about the original is a one-line change.
TEST_CASE("sim equipment: the placeholder rules can be switched") {
    SimSetup s = setup();
    s.hoses.hose_stops_walk = false;
    s.hoses.keep_hose_after_disconnect = false;
    s.hoses.extinguisher_seconds = 2;
    s.hoses.vehicle_stock = 1;
    s.hoses.cool_seconds = 1;
    s.hoses.enter_vehicle_with_equipment = true;
    s.hoses.vehicle_drives_with_hoses = true;
    Simulation sim(s);
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 0, 0});
    const ObjectId hydrant = spawn(sim, ObjectKind::Object, "hydrant.e4p", {0, 3000, 0});
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, -1000, 0});
    const ObjectId a = spawn(sim, ObjectKind::Person, "", {-60, -200, 0});
    const ObjectId b = spawn(sim, ObjectKind::Person, "", {-60, -220, 0});
    const ObjectId c = spawn(sim, ObjectKind::Person, "", {100, 3000, 0});

    // One hose in stock: the second person gets none.
    sim.execute(cmd::GetEquipment{a, gtf, model::kEquipFireHose, ActionInsert::NewList});
    sim.execute(cmd::GetEquipment{b, gtf, model::kEquipFireHose, ActionInsert::NewList});
    sim.tick();
    CHECK(sim.equipment(a) == model::kEquipFireHose);
    CHECK(sim.equipment(b) == 0);

    // Walking past the end of the hose: the hose comes off and the walk goes on.
    sim.execute(cmd::SetEquipment{c, model::kEquipFireHose});
    sim.execute(cmd::ConnectHose{c, hydrant, -1});
    sim.execute(cmd::MoveTo{c, {2600, 3000, 0}, ActionInsert::NewList});
    CHECK(run_until_idle(sim, c, 60));
    CHECK_FALSE(sim.hose_of(c));
    CHECK(distance_xy(pos(sim, c), {2600, 3000, 0}) < 1);

    // Unscrewing the hose leaves the person with nothing.
    sim.execute(cmd::ConnectHose{a, gtf, -1});
    REQUIRE(sim.hose_of(a));
    sim.execute(cmd::UseEquipment{a, gtf, 0, {}, 0, ActionInsert::NewList});
    sim.tick();
    CHECK_FALSE(sim.hose_of(a));
    CHECK(sim.equipment(a) == 0);

    // An extinguisher sprays 2 s, then is empty.
    sim.execute(cmd::SetCombat{a, CombatValue::AutoTarget, 0, {}});
    sim.execute(cmd::GetEquipment{a, gtf, model::kEquipFireExtinguisher, ActionInsert::NewList});
    sim.tick();
    REQUIRE(sim.equipment(a) == model::kEquipFireExtinguisher);
    sim.execute(cmd::SetPosition{a, {600, -700, 0}});
    sim.execute(cmd::Ignite{crate, {}, 0});
    run(sim, 3);
    REQUIRE(sim.fire().is_burning(crate));
    cmd::ExtinguishAction spray;
    spray.object = a;
    spray.target = crate;
    spray.point = {600, -1000, 0};
    spray.agent = Agent::WaterSpray;
    spray.rate = 0.1f; // too little to put it out in 2 s
    spray.insert = ActionInsert::NewList;
    sim.execute(spray);
    CHECK(run_until_idle(sim, a, 10));
    CHECK(last_action(sim, a, Action::Type::Extinguish, false));
    CHECK(sim.world().mover(a)->equipment_used == doctest::Approx(2).epsilon(0.05));

    // Cooling stops by itself after 1 s (no water limit for a person without equipment).
    sim.execute(cmd::RemoveEquipment{b, ActionInsert::NewList});
    sim.execute(cmd::SetPosition{b, {600, -700, 0}});
    sim.execute(cmd::CoolAction{b, crate, Agent::WaterSpray, ExtinguishMode::Hand, 2, ActionInsert::NewList});
    CHECK(run_until_idle(sim, b, 3));
    CHECK(last_action(sim, b, Action::Type::Cool, true));

    // Allowed to get into a vehicle with equipment, the person keeps it.
    sim.execute(cmd::SetEquipment{c, model::kEquipFireHose});
    sim.execute(cmd::EnterVehicle{c, gtf});
    CHECK(run_until_idle(sim, c, 120));
    REQUIRE(sim.world().mover(c)->vehicle);
    sim.tick();
    CHECK(sim.equipment(c) == model::kEquipFireHose);
}

TEST_CASE("sim vehicle doors: boarding and loading approach a recessed crew door from outside") {
    auto s = setup();
    s.vehicle_sizes["gtf.e4p"] = {600, 240};
    s.units["gtf.e4p"].doors = {{{0, -25, 50}, model::DoorUse::Person, false}};
    s.units["gtf.e4p"].transports = 1;
    Simulation sim(s);
    const auto truck = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto crew = spawn(sim, ObjectKind::Person, "", {0, 450, 0});
    ObjectId passenger = crew;
    SUBCASE("boarding") { sim.execute(cmd::EnterVehicle{crew, truck}); }
    SUBCASE("loading") {
        passenger = spawn(sim, ObjectKind::Person, "", {0, 520, 0});
        sim.execute(cmd::PutInVehicle{crew, truck, passenger});
    }
    sim.tick();
    const auto* walker = sim.world().mover(crew);
    REQUIRE_FALSE(walker->route.empty());
    CHECK(walker->route.back().position.y <= -138);
    REQUIRE(run_until_idle(sim, crew, 20));
    CHECK(sim.world().mover(passenger)->vehicle == truck);
    if (passenger != crew) CHECK(pos(sim, crew).y <= -138);
}

TEST_CASE("sim vehicle doors: a trapped passenger stays aboard until an exit is clear") {
    Simulation sim(setup());
    const auto truck = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto neighbour = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, -140, 0});
    spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 140, 0});
    const auto ff = spawn(sim, ObjectKind::Person, "", {});
    sim.execute(cmd::AddPassenger{truck, ff});
    sim.execute(cmd::LeaveVehicle{ff});
    sim.tick();
    CHECK(last_action(sim, ff, Action::Type::LeaveVehicle, false));
    REQUIRE(sim.world().mover(ff)->vehicle == truck);
    sim.execute(cmd::SetPosition{neighbour, {0, -800, 0}});
    sim.execute(cmd::LeaveVehicle{ff});
    sim.tick();
    CHECK_FALSE(sim.world().mover(ff)->vehicle);
    CHECK(pos(sim, ff).y <= -78);
}

TEST_CASE("sim vehicle doors: boarding swings the door, a script's door type reaches the leaf") {
    SimSetup s = setup();
    model::UnitDoor door{{0, -60, 50}, model::DoorUse::Person, false};
    door.id = 7;
    s.units["gtf.e4p"].doors = {door};
    Simulation sim(s);
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {-60, -200, 0});
    sim.execute(cmd::EnterVehicle{ff, gtf});
    CHECK(run_until_idle(sim, ff, 120));
    Snapshot snapshot;
    const auto leaf = [&] {
        sim.write_snapshot(snapshot);
        for (const ChildStates& states : snapshot.child_states.read()) {
            for (const DoorMotion& motion : states.doors) {
                if (states.id == gtf && motion.attachment == "door:7") return std::optional(motion);
            }
        }
        return std::optional<DoorMotion>();
    };
    auto swung = leaf();
    REQUIRE(swung);
    CHECK(swung->pose(swung->start) == 0.0f);
    CHECK(swung->pose(swung->start + 0.4) == 1.0f);
    CHECK(swung->pose(swung->start + 2.0) == 0.0f);

    sim.execute(cmd::PlayDoorAnimation{gtf, "type:" + std::to_string(static_cast<int>(model::DoorUse::Person)),
                                       true, 1.0f, {}});
    sim.tick();
    auto opened = leaf();
    REQUIRE(opened);
    CHECK(opened->pose(opened->start + 0.5) == 1.0f);
    CHECK(opened->pose(opened->start + 5.0) == 1.0f);
}

// The rules (docs/legacy/behaviour.md, "Equipment and hoses"): people board with
// equipment (the default; the rule can be switched off), and a vehicle with hoses on its
// connectors cannot move.
TEST_CASE("sim equipment: entering with equipment switched off, no driving with hoses") {
    CHECK(SimSetup{}.hoses.enter_vehicle_with_equipment);
    SimSetup s = setup();
    s.hoses.enter_vehicle_with_equipment = false;
    Simulation sim(s);
    const ObjectId gtf = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {0, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {-60, -200, 0});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::EnterVehicle{ff, gtf});
    run_until_idle(sim, ff, 120);
    CHECK_FALSE(sim.world().mover(ff)->vehicle);
    CHECK(last_action(sim, ff, Action::Type::EnterVehicle, false));
    sim.execute(cmd::SetEquipment{ff, 0});
    sim.execute(cmd::EnterVehicle{ff, gtf});
    CHECK(run_until_idle(sim, ff, 120));
    CHECK(sim.world().mover(ff)->vehicle);

    const ObjectId hoser = spawn(sim, ObjectKind::Person, "", {-60, 200, 0});
    sim.execute(cmd::SetEquipment{hoser, model::kEquipFireHose});
    sim.execute(cmd::UseEquipment{hoser, gtf, 0, {}, 0, ActionInsert::NewList});
    run_until_idle(sim, hoser, 120);
    REQUIRE(sim.used_connectors(gtf) == 1);
    sim.execute(cmd::MoveTo{gtf, {2000, 0, 0}});
    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    CHECK(pos(sim, gtf).x == doctest::Approx(0).epsilon(0.01));
    CHECK(sim.used_connectors(gtf) == 1);
}

namespace {
model::AerialRig folding_rig() {
    return {-128.475f, -52.5f, 137.8f, 455.6f, 2.7f, 247.5f, -561.6f, 20.95f, -4.2f,
            -110.65f,  1.6f,   3.06f,  750,    1350, 40,     56,      22.6f,  -241.5f,
            117.5f,    23.35f, 75,     8,      800,  -36,    41,      -80};
}
SimSetup aerial_setup() {
    auto s = setup();
    auto& unit = s.units["platform.oeproto.toml"];
    unit.type = 6;
    unit.aerial = folding_rig();
    s.vehicle_sizes["platform.oeproto.toml"] = {500, 130};
    return s;
}
} // namespace

TEST_CASE("aerial: inverse and forward agree at rated outreach, behind the pivot and on a straight DLK") {
    auto r = folding_rig();
    for (Vec3 point : {Vec3{r.pivot, 750, 592}, Vec3{r.pivot - 375, 0, 24}, Vec3{r.pivot, -500, 650}}) {
        const auto result = aerial_solve(r, {}, point);
        CAPTURE(point.x);
        CAPTURE(point.y);
        CAPTURE(point.z);
        REQUIRE(result);
        const auto actual = aerial_geometry(r, *result).basket;
        CHECK(distance_xy(actual, point) < .1f);
        CHECK(std::abs(actual.z - point.z) < .1f);
    }
    CHECK_FALSE(aerial_solve(r, {}, {r.pivot, 751, 600}));
    CHECK_FALSE(aerial_solve(r, {}, {r.pivot, 0, 1351}));
    r.jib_limit = r.jib = r.bend = 0;
    const auto point = aerial_geometry(r, {2.1f, 1, .7f, 0}).basket;
    const auto result = aerial_solve(r, {}, point);
    REQUIRE(result);
    CHECK(result->elevation == doctest::Approx(1));
    CHECK(result->extension == doctest::Approx(.7));
    CHECK(result->jib == 0);
}

TEST_CASE("aerial: only a machinist can deploy, steer, interrupt and stow the platform") {
    Simulation sim(aerial_setup());
    const auto truck = spawn(sim, ObjectKind::Vehicle, "platform.oeproto.toml", {});
    const auto driver = spawn(sim, ObjectKind::Person, "", sim.aerial_station(truck, false));
    auto order = [&](std::string op, Vec3 point = {}) {
        sim.execute(cmd::AerialOrder{truck, op == "operate" ? driver : kNoObject, kSystemPlayer, op, point});
    };
    order("operate");
    REQUIRE(sim.aerial(truck));
    const auto& a = *sim.aerial(truck);
    CHECK_FALSE(a.active());
    sim.execute(cmd::AddTag{driver, "aerial.operator"});
    order("operate");
    run(sim, 6);
    REQUIRE(a.ready());
    CHECK(a.lift == 8);
    CHECK(a.status == "holding");
    Snapshot out;
    sim.write_snapshot(out);
    REQUIRE(!out.child_states.empty());
    CHECK(out.child_states.front().joints.size() == 12);
    CHECK(out.child_states.front().lift == 8);
    order("aim", {-500, 0, 0});
    run(sim, 6);
    CHECK(a.status == "holding");
    CHECK(a.basket.x == doctest::Approx(-500));
    CHECK(a.basket.z == doctest::Approx(32));
    const auto held = a.pose;
    order("aim", {0, 2000, 0});
    CHECK(a.status == "unreachable");
    CHECK(a.pose == held);
    order("bed");
    run(sim, 8);
    CHECK(a.pose == AerialPose{});
    order("aim", {-128.475f, 750, 600});
    run(sim, 10);
    CHECK(a.status == "holding");
    CHECK(a.basket.y == doctest::Approx(750));
    CHECK(a.basket.z == doctest::Approx(600));
    order("left");
    run(sim, 16);
    CHECK(a.status == "manual");
    order("bed");
    run(sim, 12);
    CHECK(a.pose == AerialPose{});
    order("slow");
    order("left");
    order("up");
    run(sim, 1);
    CHECK(a.pose.yaw == doctest::Approx(-.042).epsilon(.001));
    CHECK(a.pose.jib == doctest::Approx(.04).epsilon(.001));
    order("right");
    CHECK(a.manual.yaw == 0);
    CHECK(a.manual.jib == 1);
    sim.execute(cmd::RemoveTag{driver, "aerial.operator"});
    sim.tick();
    CHECK_FALSE(a.ready());
    CHECK(a.manual == AerialPose{});
    CHECK(a.active());
    sim.execute(cmd::AddTag{driver, "aerial.operator"});
    order("operate");
    order("slow");
    order("stow");
    run(sim, 10);
    CHECK_FALSE(a.active());
    CHECK(a.lift == 0);
    CHECK(a.pose == AerialPose{});
}

TEST_CASE("aerial: blocked pickup and occupied jack reject movement") {
    Simulation sim(aerial_setup());
    const auto truck = spawn(sim, ObjectKind::Vehicle, "platform.oeproto.toml", {});
    const auto driver = spawn(sim, ObjectKind::Person, "", sim.aerial_station(truck, false));
    sim.execute(cmd::AddTag{driver, "aerial.operator"});
    SUBCASE("footprint") {
        spawn(sim, ObjectKind::Person, "", {22, 118, 0});
        sim.execute(cmd::AerialOrder{truck, driver, kSystemPlayer, "operate"});
        CHECK(sim.aerial(truck)->status == "foot blocked");
        CHECK_FALSE(sim.aerial(truck)->active());
    }
    SUBCASE("a person arrives after the route has been approved") {
        sim.execute(cmd::AerialOrder{truck, driver, kSystemPlayer, "operate"});
        run(sim, 6);
        sim.execute(cmd::AerialOrder{truck, {}, kSystemPlayer, "aim", {-500, 0, 0}});
        REQUIRE(sim.aerial(truck)->status == "aiming");
        run(sim, .5f);
        spawn(sim, ObjectKind::Person, "", {-500, 0, 0});
        run(sim, 5);
        CHECK(sim.aerial(truck)->status == "blocked");
        CHECK(sim.aerial(truck)->basket.z > 90);
        sim.execute(cmd::AerialOrder{truck, {}, kSystemPlayer, "bed"});
        run(sim, 10);
        CHECK(sim.aerial(truck)->pose == AerialPose{});
    }
    SUBCASE("basket") {
        sim.execute(cmd::AerialOrder{truck, driver, kSystemPlayer, "operate"});
        run(sim, 6);
        const auto before = sim.aerial(truck)->pose;
        spawn(sim, ObjectKind::Person, "", {-500, 0, 0});
        sim.execute(cmd::AerialOrder{truck, {}, kSystemPlayer, "aim", {-500, 0, 0}});
        run(sim, 4);
        CHECK(sim.aerial(truck)->status == "blocked");
        CHECK(sim.aerial(truck)->pose == before);
    }
}

TEST_CASE("aerial: a dry monitor draws from a staffed B outlet and loses throw with pressure") {
    for (float pressure : {3.f, 10.f}) {
        Simulation sim(aerial_setup());
        const auto truck = spawn(sim, ObjectKind::Vehicle, "platform.oeproto.toml", {});
        const auto driver = spawn(sim, ObjectKind::Person, "", sim.aerial_station(truck, false));
        sim.execute(cmd::AddTag{driver, "aerial.operator"});
        sim.execute(cmd::AerialOrder{truck, driver, kSystemPlayer, "operate"});
        run(sim, 6);
        const auto engine = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {-80, -260, 0});
        const auto operator_id = spawn(sim, ObjectKind::Person, "", {220, -350, 0});
        const auto hose = spawn(sim, ObjectKind::Person, "", {-80, -162, 0});
        const auto crate = spawn(sim, ObjectKind::Object, "crate.e4p", {-2200, 0, 0});
        const auto& a = *sim.aerial(truck);
        sim.execute(cmd::Ignite{crate, {}, 0});
        sim.execute(cmd::SetEquipment{hose, model::kEquipFireHose});
        cmd::WaterOrder w;
        w.player = kSystemPlayer;
        w.vehicle = engine;
        w.capacity = 2000;
        w.flow = 2000;
        w.pressure = pressure;
        sim.execute(w);
        w.operation = WaterOperation::AddPort;
        w.position = {0, 60, 30};
        w.name = "supply";
        w.size = HoseSize::B;
        w.direction = PortDirection::Output;
        sim.execute(w);
        w.operation = WaterOperation::Connect;
        w.person = hose;
        w.length = 20;
        w.port = 0;
        sim.execute(w);
        run(sim, 2);
        REQUIRE(sim.hose_of(hose));
        sim.execute(cmd::AerialOrder{truck, hose, kSystemPlayer, "feed"});
        REQUIRE(sim.hose_of(truck));
        CHECK_FALSE(sim.water_tank(truck));
        sim.execute(cmd::AerialOrder{truck, crate, kSystemPlayer, "monitor"});
        CHECK_FALSE(a.fire);
        w.operation = WaterOperation::Operate;
        w.person = operator_id;
        w.position = pos(sim, operator_id);
        sim.execute(w);
        run(sim, 1);
        REQUIRE(sim.water_tank(engine)->attendant == operator_id);
        sim.execute(cmd::AerialOrder{truck, crate, kSystemPlayer, "monitor"});
        sim.tick();
        Snapshot out;
        sim.write_snapshot(out);
        CAPTURE(pressure);
        REQUIRE(!out.agent_jets.empty());
        const auto& jet = out.agent_jets.front();
        CHECK(jet.nozzle == a.nozzle);
        CHECK(jet.hits_fire == (pressure == 10));
        CHECK(sim.water_tank(engine)->litres < 2000);
        sim.execute(cmd::AerialOrder{truck, {}, kSystemPlayer, "unfeed"});
        sim.tick();
        CHECK_FALSE(sim.hose_of(truck));
        CHECK_FALSE(a.fire);
        CHECK_FALSE(sim.water_tank(engine)->ports.front().holder);
    }
}

TEST_CASE("functional child prototypes: disabling a child stops its door, equipment, siren and command independently per vehicle") {
    SimSetup setup;
    model::UnitPrototype veh;
    veh.type = 8;
    veh.passengers = 2;
    veh.commands = {"MoveTo"};
    model::UnitChild comp;
    comp.name = "comp";
    comp.instantiate = true;
    comp.carries = model::kEquipFireExtinguisher;
    comp.commands = {"UseComp"};
    comp.siren = "mod:Audio/FX/siren_comp.wav";
    veh.children.push_back(comp);
    model::UnitDoor door;
    door.position = {50, 20, 0};
    door.use = model::DoorUse::Equipment;
    door.name = "comp/shutter";
    door.attachment = "comp";
    veh.doors.push_back(door);
    setup.units.emplace("veh.oeproto.toml", veh);

    Simulation sim(setup);
    const auto a = spawn(sim, ObjectKind::Vehicle, "veh.oeproto.toml", {0, 0, 0});
    const auto b = spawn(sim, ObjectKind::Vehicle, "veh.oeproto.toml", {400, 0, 0});

    // Both vehicles start with active compartment equipment and siren.
    CHECK((sim.carried_equipment(a) & model::kEquipFireExtinguisher) != 0);
    CHECK((sim.carried_equipment(b) & model::kEquipFireExtinguisher) != 0);
    CHECK(sim.siren_sound(a) == "mod:Audio/FX/siren_comp.wav");

    auto has_cmd = [&](ObjectId id, std::string_view name) {
        const auto slot = sim.world().slot(id);
        if (slot == World::kNoSlot) return false;
        const auto& cmds = sim.world().commands(slot);
        return std::any_of(cmds.begin(), cmds.end(), [&](const ObjectCommand& oc) { return oc.name == name; });
    };

    // An attached child's commands are there from the start; one assigned by hand stays
    // when the child goes.
    CHECK(has_cmd(a, "UseComp"));
    CHECK(has_cmd(b, "UseComp"));
    sim.execute(cmd::AssignCommand{b, "UseComp"});
    sim.execute(cmd::SetChildEnabled{b, "comp", false});
    CHECK(has_cmd(b, "UseComp"));
    sim.execute(cmd::SetChildEnabled{b, "comp", true});

    // Open compartment door and start siren on vehicle A.
    sim.execute(cmd::PlayDoorAnimation{a, "comp/shutter", true, 0.5f, kNoObject});
    sim.execute(cmd::PlaySound{"mod:Audio/FX/siren_comp.wav", {}, true, true, 0.0f, a});
    sim.execute(cmd::SetChildEnabled{a, "comp", true});
    sim.tick();
    CHECK(sim.world().anim_state(a).doors.contains("comp/shutter"));
    CHECK(has_cmd(a, "UseComp"));
    CHECK(sim.sounds().size() == 1);

    // Disabling compartment on A stops its door, equipment, siren and command; B is untouched.
    sim.execute(cmd::SetChildEnabled{a, "comp", false});
    sim.tick();
    CHECK((sim.carried_equipment(a) & model::kEquipFireExtinguisher) == 0);
    CHECK(sim.siren_sound(a).empty());
    CHECK_FALSE(sim.world().anim_state(a).doors.contains("comp/shutter"));
    CHECK_FALSE(has_cmd(a, "UseComp"));
    CHECK(sim.sounds().empty());

    // Trying to open the disabled compartment's door is rejected.
    sim.execute(cmd::PlayDoorAnimation{a, "comp/shutter", true, 0.5f, kNoObject});
    sim.tick();
    CHECK_FALSE(sim.world().anim_state(a).doors.contains("comp/shutter"));

    // Vehicle B still has its compartment active.
    CHECK((sim.carried_equipment(b) & model::kEquipFireExtinguisher) != 0);
    CHECK(sim.siren_sound(b) == "mod:Audio/FX/siren_comp.wav");
    sim.execute(cmd::PlayDoorAnimation{b, "comp/shutter", true, 0.5f, kNoObject});
    sim.tick();
    CHECK(sim.world().anim_state(b).doors.contains("comp/shutter"));
}

TEST_CASE("sim equipment: idle firefighters spray by themselves until a player stops them") {
    SimSetup s = setup();
    s.fire.params.fire_extinguish_time_scale = 0.001f; // the fire outlasts the test
    Simulation sim(s);
    const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {600, 0, 0});
    const ObjectId ff = spawn(sim, ObjectKind::Person, "", {450, 0, 0});
    sim.execute(cmd::SetCommandable{ff, true});
    sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
    sim.execute(cmd::Ignite{crate, {}, 0});
    const auto spraying = [&] {
        const Mover* m = sim.world().mover(ff);
        return !m->actions.empty() && m->actions.front().type == Action::Type::Extinguish;
    };
    run(sim, 2);
    CHECK(spraying()); // on by default, with no order
    sim.execute(CommandMessage{kHostPlayer, cmd::ClearActions{ff}});
    run(sim, 2);
    REQUIRE(sim.fire().is_burning(crate));
    CHECK_FALSE(spraying());
    sim.execute(cmd::Wait{ff, 0.5f});
    run(sim, 3);
    CHECK(spraying());
}

TEST_CASE("equipment: the shears callback distinguishes the freed person from the wreck") {
    Simulation sim(setup());
    const auto ff = spawn(sim, ObjectKind::Person, "ff", {100, 0, 0});
    const auto wreck = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto patient = spawn(sim, ObjectKind::Person, "person", {});
    sim.execute(cmd::InjurePerson{patient, InjuryReason::Energy});
    sim.execute(cmd::SetEnclosedPerson{wreck, patient});
    sim.execute(cmd::SetHidden{wreck, true});
    const float life = sim.persons().find(patient)->life;
    run(sim, 1);
    CHECK(sim.persons().find(patient)->life == life);
    CHECK(sim.mission_counter("Injured Persons") == 0);
    sim.execute(cmd::SetHidden{wreck, false});
    run(sim, 1);
    CHECK(sim.persons().find(patient)->life < life);
    CHECK(sim.mission_counter("Injured Persons") == 1);
    sim.execute(cmd::SetEquipment{ff, model::kEquipShears});
    bool reported = false;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind == MissionCall::Kind::PostAction && call.name == "EActionUseEquipment") {
            CHECK(call.params[0] == static_cast<int>(wreck.value));
            CHECK(call.params[3] == static_cast<int>(patient.value));
            reported = true;
        }
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::UseEquipment{ff, wreck, 0, {}, 0.1f});
    run(sim, 0.5f);
    CHECK(reported);
    CHECK_FALSE(sim.world().mover(wreck)->enclosed_person);
}

TEST_CASE("sim equipment: a jump pad evacuates a civilian assigned to the upper floor") {
    auto options = setup();
    options.compat.deployed_jumppad = "cushion";
    options.units["house"].jumppad_target = Vec3{400, 0, -300};
    Simulation sim(options);
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house", {100, 100, 300});
    const auto ff = spawn(sim, ObjectKind::Person, "rescuer", {1800, 100, 0});
    const auto victim = spawn(sim, ObjectKind::Person, "victim", {100, 100, 300});
    cmd::SetPersonBehaviour inside;
    inside.person = victim;
    inside.what = cmd::BehaviourSetting::EnteredHouse;
    inside.house = house;
    sim.execute(inside);
    sim.execute(cmd::SetEquipment{ff, model::kEquipJumppad});
    sim.execute(cmd::UseEquipment{ff, house, 0, {}, 1});
    run(sim, 2);
    REQUIRE(sim.world().mover(victim)->house == house);
    CHECK_FALSE(sim.house_jumppad(house));
    CHECK(sim.equipment(ff) == model::kEquipJumppad);
    const auto pad = sim.jumppad_target(house);
    REQUIRE(pad);
    int uses = 0, inflations = 0;
    sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != MissionCall::Kind::PostAction) return 0;
        if (call.name == "EActionUseEquipment") {
            ++uses;
            CHECK(call.object == ff);
            CHECK(call.params[2] == model::kEquipJumppad);
        } else if (call.name == "EActionJumppadBlowup") {
            ++inflations;
            CHECK(sim.jumppad(call.object));
            CHECK(call.params[0] == static_cast<int>(house.value));
        }
        return 0;
    });
    sim.execute(cmd::SetMissionActive{true});
    sim.execute(cmd::SetPosition{ff, *pad});
    sim.execute(cmd::UseEquipment{ff, house, 0, {}, 1});
    run(sim, 0.5f);
    CHECK(sim.world().mover(victim)->house == house);
    run(sim, 1);
    REQUIRE(sim.house_jumppad(house));
    const auto id = sim.house_jumppad(house)->object;
    REQUIRE(sim.world().exists(id));
    CHECK(sim.world().prototype(sim.world().slot(id)) == "cushion");
    CHECK(pos(sim, id) == *pad);
    CHECK(sim.equipment(ff) == 0);
    CHECK(uses == 1);
    CHECK(inflations == 0);
    CHECK(sim.world().mover(victim)->house == house);
    run(sim, 5);
    CHECK(sim.world().exists(ff));
    CHECK(inflations == 1);
    CHECK_FALSE(sim.world().mover(victim)->house);
    CHECK(pos(sim, victim) == *pad);
}

TEST_CASE("sim equipment: jump pad deployment, interrupted pickup and cleanup") {
    auto options = setup();
    options.compat.deployed_jumppad = "pad";
    options.units["pad"].jumppad = true;
    options.units["house"].jumppad_target = Vec3{};
    Simulation sim(options);
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house", {});
    const auto ff = spawn(sim, ObjectKind::Person, "rescuer", {});
    const auto other = spawn(sim, ObjectKind::Person, "rescuer", {});
    for (auto person : {ff, other}) {
        sim.execute(cmd::SetEquipment{person, model::kEquipJumppad});
        sim.execute(cmd::UseEquipment{person, house, 0, {}});
    }
    run(sim, 1.5f);
    REQUIRE(sim.house_jumppad(house));
    const ObjectId pad = sim.house_jumppad(house)->object;
    CHECK(sim.mission_counter("Installed Jumppads") == 1);
    CHECK(sim.equipment(ff) == 0);
    CHECK(sim.equipment(other) == model::kEquipJumppad);
    cmd::PushOrder pickup;
    pickup.object = ff;
    pickup.kind = OrderKind::PickUp;
    pickup.target = pad;
    sim.execute(pickup);
    run(sim, 4);
    REQUIRE(sim.jumppad(pad));
    CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
    CHECK(sim.equipment(ff) == 0);
    SUBCASE("removing either side clears the link") {
        sim.execute(cmd::Remove{pad});
        CHECK_FALSE(sim.house_jumppad(house));
        sim.execute(cmd::UseEquipment{other, house, 0, {}});
        run(sim, 1.5f);
        REQUIRE(sim.house_jumppad(house));
        const auto replacement = sim.house_jumppad(house)->object;
        CHECK(replacement != pad);
        sim.execute(cmd::Remove{house});
        CHECK_FALSE(sim.world().exists(replacement));
    }
    SUBCASE("only the firefighter completing pickup gets the pad") {
        sim.execute(cmd::SetPosition{ff, {500, 0, 0}});
        sim.execute(pickup);
        run(sim, 0.5f);
        REQUIRE(sim.jumppad(pad));
        CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
        sim.execute(cmd::SetPosition{ff, {}});
        sim.execute(pickup);
        run(sim, 0.5f);
        REQUIRE(sim.jumppad(pad));
        CHECK(sim.jumppad(pad)->state == JumpPad::State::Deinstalling);
        sim.execute(cmd::ClearActions{ff});
        sim.tick();
        REQUIRE(sim.jumppad(pad));
        CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
        CHECK(sim.world().anim_state(pad).animation.empty());
        sim.execute(cmd::SetEquipment{other, 0});
        sim.execute(pickup);
        pickup.object = other;
        sim.execute(pickup);
        run(sim, 4);
        CHECK(sim.equipment(ff) == model::kEquipJumppad);
        CHECK(sim.equipment(other) == 0);
        CHECK_FALSE(sim.world().exists(pad));
    }
    CHECK_FALSE(sim.house_jumppad(house));
    CHECK(sim.mission_counter("Installed Jumppads") == 0);
}

TEST_CASE("sim equipment: jump pads placed on a map or spawned without a house can be picked up") {
    auto options = setup();
    options.units["pad"].jumppad = true;
    model::Map map;
    auto& placed = map.objects.emplace_back();
    placed.id = 7;
    placed.prototype = "pad";
    const ObjectId first{placed.id};
    Simulation sim(map, options);
    REQUIRE(sim.jumppad(first));
    CHECK(sim.jumppad(first)->state == JumpPad::State::Installed);
    CHECK_FALSE(sim.house_jumppad(kNoObject));
    const auto second = spawn(sim, ObjectKind::Object, "pad", {});
    REQUIRE(sim.jumppad(second));
    CHECK(sim.mission_counter("Installed Jumppads") == 2);
    sim.execute(cmd::ChangePrototype{first, "crate"});
    CHECK_FALSE(sim.jumppad(first));
    CHECK(sim.mission_counter("Installed Jumppads") == 1);
    sim.execute(cmd::ChangePrototype{first, "pad"});
    sim.execute(cmd::ChangePrototype{first, "pad"});
    CHECK(sim.mission_counter("Installed Jumppads") == 2);
    const auto ff = spawn(sim, ObjectKind::Person, "rescuer", {});
    cmd::PushOrder pickup;
    pickup.object = ff;
    pickup.kind = OrderKind::PickUp;
    pickup.target = first;
    sim.execute(cmd::Wait{first, 1});
    sim.execute(pickup);
    run(sim, 0.5f);
    REQUIRE(sim.jumppad(first));
    CHECK(sim.jumppad(first)->state == JumpPad::State::Installed);
    run(sim, 1);
    sim.execute(pickup);
    run(sim, 0.5f);
    REQUIRE(sim.jumppad(first));
    CHECK(sim.jumppad(first)->state == JumpPad::State::Deinstalling);
    sim.execute(cmd::ChangePrototype{first, "crate"});
    sim.tick();
    CHECK(sim.world().anim_state(first).animation.empty());
    CHECK(sim.world().mover(ff)->carried_objects.empty());
    CHECK(sim.equipment(ff) == 0);
    sim.execute(cmd::ChangePrototype{first, "pad"});
    sim.execute(pickup);
    run(sim, 4);
    CHECK(sim.equipment(ff) == model::kEquipJumppad);
    CHECK_FALSE(sim.world().exists(first));
    CHECK(sim.jumppad(second));
    CHECK(sim.mission_counter("Installed Jumppads") == 1);
}

TEST_CASE("sim equipment: jump pad placement tests the rotated shape and waits for clearance") {
    auto options = setup();
    options.compat.deployed_jumppad = "pad";
    options.units["house"].jumppad_target = Vec3{};
    options.units["house"].jumppad_heading = kPi / 2;
    auto& profile = options.jump_pad;
    profile.put_down = 0.1;
    profile.inflate = 0.15;
    profile.packed_model = "folded";
    auto& shape = profile.shapes.emplace_back();
    shape.centre = {40, 0, 30};
    shape.half = {60, 15, 25};
    model::Map map;
    auto& wall = map.objects.emplace_back();
    wall.id = 23;
    wall.position = {30, 80, 20};
    wall.prototype = "wall";
    options.collision["wall"].emplace_back().half = {5, 5, 5};
    Simulation sim(map, options);
    const auto house = spawn(sim, ObjectKind::OpenHouse, "house", {});
    const Vec3 at{30, 0, 0};
    const auto ff = spawn(sim, ObjectKind::Person, "rescuer", at);
    sim.execute(cmd::SetEquipment{ff, model::kEquipJumppad});
    const cmd::UseEquipment deploy{ff, house, 0, {}, 20};
    sim.execute(deploy);
    sim.tick();
    CHECK(sim.world().mover(ff)->actions.empty());
    CHECK(sim.equipment(ff) == model::kEquipJumppad);
    sim.execute(cmd::SetHidden{ObjectId{23}, true});
    const auto bystander = spawn(sim, ObjectKind::Person, "civilian", {30, 80, 0});
    sim.execute(deploy);
    sim.tick();
    CHECK(sim.world().mover(ff)->actions.empty());
    CHECK_FALSE(sim.house_jumppad(house));
    sim.execute(cmd::SetPosition{bystander, {30, 80, 100}});
    sim.execute(deploy);
    sim.tick();
    sim.tick();
    CHECK_FALSE(sim.house_jumppad(house));
    sim.tick();
    REQUIRE(sim.house_jumppad(house));
    const auto pad = sim.house_jumppad(house)->object;
    CHECK(pos(sim, pad) == at);
    CHECK(sim.world().model(sim.world().slot(pad)) == "folded");
    SUBCASE("a new obstruction lets the installer recover the packed pad") {
        sim.execute(cmd::SetPosition{bystander, {30, 80, 0}});
        run(sim, 1);
        CHECK(sim.world().anim_state(pad).animation.empty());
        cmd::PushOrder pickup;
        pickup.object = ff;
        pickup.kind = OrderKind::PickUp;
        pickup.target = pad;
        sim.execute(pickup);
        run(sim, 1);
        CHECK_FALSE(sim.world().exists(pad));
        CHECK_FALSE(sim.house_jumppad(house));
        CHECK(sim.equipment(ff) == model::kEquipJumppad);
        return;
    }
    sim.tick();
    CHECK(sim.world().anim_state(pad).animation == "blowup");
    sim.tick();
    sim.tick();
    CHECK(sim.jumppad(pad)->state == JumpPad::State::Installing);
    sim.tick();
    CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
    CHECK(sim.world().model(sim.world().slot(pad)).empty());
    CHECK(sim.world().anim_state(pad).animation.empty());
}

TEST_CASE("sim equipment: jump pad pickup checks both heights and completes three clips") {
    auto options = setup();
    options.units["pad"].jumppad = true;
    auto& profile = options.jump_pad;
    profile.person_height = 80;
    profile.pad_height = 40;
    profile.pack = 0.15;
    profile.put_down = 0.1;
    profile.lift = 0.1;
    Simulation sim(options);
    const auto pad = spawn(sim, ObjectKind::Object, "pad", {0, 0, 200});
    const auto ff = spawn(sim, ObjectKind::Person, "rescuer", {0, 0, 320});
    cmd::PushOrder pickup;
    pickup.object = ff;
    pickup.kind = OrderKind::PickUp;
    pickup.target = pad;
    sim.execute(pickup);
    sim.tick();
    CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
    SUBCASE("an order that stays out of reach is given up") {
        for (int i = 0; i < static_cast<int>(6 / sim.dt()); ++i) sim.tick();
        CHECK(sim.world().mover(ff)->actions.empty());
        CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
        return;
    }
    sim.execute(cmd::SetPosition{ff, {0, 0, 80}});
    sim.tick();
    CHECK(sim.jumppad(pad)->state == JumpPad::State::Installed);
    sim.execute(cmd::SetPosition{ff, {0, 0, 81}});
    sim.tick();
    CHECK(sim.jumppad(pad)->state == JumpPad::State::Deinstalling);
    CHECK(sim.world().anim_state(pad).animation == "packup");
    sim.tick();
    sim.tick();
    const auto phase = [&] {
        const auto& actions = sim.world().mover(ff)->actions;
        return actions.empty() ? 0 : static_cast<int>(actions.front().phase);
    };
    CHECK(phase() == 1);
    sim.tick();
    CHECK(phase() == 2);
    sim.tick();
    CHECK(sim.equipment(ff) == 0);
    sim.tick();
    CHECK_FALSE(sim.world().exists(pad));
    CHECK(sim.equipment(ff) == model::kEquipJumppad);
    CHECK(phase() == 3);
    sim.tick();
    CHECK(phase() == 3);
    sim.tick();
    CHECK(sim.world().mover(ff)->actions.empty());
}

TEST_CASE("sim equipment: repair stops at capacity and preserves the original equipment") {
    Simulation sim(setup());
    const auto car = spawn(sim, ObjectKind::Vehicle, "gtf.e4p", {});
    const auto worker = spawn(sim, ObjectKind::Person, "mechanic", {});
    const float reach = sim.world().radius_xy(sim.world().slot(car)) +
                        sim.world().radius_xy(sim.world().slot(worker)) + 100;
    sim.execute(cmd::SetEquipment{worker, model::kEquipThwCase});
    sim.execute(cmd::SetFireValue{car, {}, FireValue::MaxEnergy, 200});
    sim.execute(cmd::SetFireValue{car, {}, FireValue::Energy, 100});
    cmd::PushOrder repair;
    repair.object = worker;
    repair.kind = OrderKind::Repair;
    repair.target = car;
    sim.execute(cmd::SetPosition{worker, {reach + 1, 0, 0}});
    sim.execute(repair);
    sim.tick();
    CHECK(sim.fire().energy(car) == 100);
    CHECK(sim.world().mover(worker)->actions.empty());
    sim.execute(cmd::SetPosition{worker, {reach, 0, 0}});
    sim.execute(repair);
    sim.tick();
    const auto clip = [&]() -> std::string {
        const auto& q = sim.world().mover(worker)->actions;
        return q.empty() ? "" : sim.animation_name(q.front().path);
    };
    REQUIRE(clip() == "putobj");
    CHECK(sim.fire().energy(car) == 102.5f);
    CHECK(sim.equipment(worker) == model::kEquipThwCase);
    const auto second = spawn(sim, ObjectKind::Person, "mechanic", {});
    repair.object = second;
    sim.execute(repair);
    for (int i = 0; i < 13; ++i) sim.tick();
    CHECK(sim.fire().energy(car) == 135);
    CHECK(clip() == "putobj_b");
    CHECK(sim.equipment(worker) == 0);
    CHECK(sim.world().mover(second)->actions.empty());
    SUBCASE("interrupting returns the case without undoing energy") {
        sim.execute(cmd::ClearActions{worker});
        run(sim, 2);
        CHECK(sim.fire().energy(car) == 135);
        CHECK(sim.equipment(worker) == model::kEquipThwCase);
    }
    SUBCASE("cleanup adds no energy above the maximum") {
        for (int i = 14; i < 40; ++i) sim.tick();
        CHECK(clip() == "useobjmidloop");
        CHECK(sim.fire().energy(car) == 200);
        sim.tick();
        CHECK(sim.fire().energy(car) == 200);
        CHECK(clip() == "putobj");
        for (int i = 0; i < 13; ++i) sim.tick();
        CHECK(clip() == "putobj_b");
        CHECK(sim.equipment(worker) == model::kEquipThwCase);
        REQUIRE(run_until_idle(sim, worker, 1));
        const float final_energy = sim.fire().energy(car);
        CHECK(final_energy == 200);
        run(sim, 1);
        CHECK(sim.fire().energy(car) == final_energy);
    }
}

// Fire: physical combustion, spread, smoke, damage, agents and hazards (docs/fire.md).
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output, float burn, float growth, float cooling,
                             float resistance = 0.0f, bool explodes = false, float force = 0.0f, float radius = 0.0f,
                             std::optional<FireClass> declared_class = std::nullopt) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ignition;
    m.heat_output = output;
    m.burn_time = burn;
    m.growth_time = growth;
    m.cooling = cooling;
    m.heat_resistance = resistance;
    m.explodes = explodes;
    m.force = force;
    m.force_radius = radius;
    m.fire_class = declared_class;
    return m;
}

const model::FireMaterials& test_materials() {
    static const model::FireMaterials m{{
        material("WoodCrate", 2000, 1000, 60, 10, 20),
        material("HouseInterior", 2000, 3000, 120, 20, 100, 50),
        material("HouseSmall", 20000, 3000, 120, 20, 100, 50),
        material("HouseVerySmall", 10000, 2000, 100, 15, 100, 30),
        material("LegacyKitchen", 2000, 2000, 120, 5, 10),
        material("LegacyPetrol", 500, 5000, 30, 3, 10),
        material("LegacyGas", 1000, 3000, 60, 5, 10),
        material("LegacyElectricalCabinet", 5000, 2000, 60, 10, 20),
        material("Kitchen", 2000, 2000, 120, 5, 10, 0.0f, false, 0.0f, 0.0f, FireClass::CookingOil),
        material("Petrol", 500, 5000, 30, 3, 10, 0.0f, false, 0.0f, 0.0f, FireClass::Liquid),
        material("GasTank", 2000, 4000, 60, 5, 10, 0, true, 4000, 900, FireClass::Gas),
        material("Gas", 1000, 3000, 60, 5, 10, 0, false, 3000, 600, FireClass::Gas),
        material("ElectricalCabinet", 5000, 2000, 60, 10, 20, 0.0f, false, 0.0f, 0.0f, FireClass::Electrical),
        material("MetalMagnesium", 10000, 4000, 120, 20, 10, 0.0f, false, 0.0f, 0.0f, FireClass::Metal),
        material("CarExplosive", 50000, 2000, 1, 1, 100, 150, true, 3500, 700),
        material("Concrete", 1000000, 0, 100, 100, 100, 1000),
        material("Train", 999999, 0, 100, 100, 100, 99999),
        material("Person", 1, 1, 1, 1, 0, 50),
        material("Firefighter", 1, 1, 1, 1, 0, 1200),
        material("TreeLarge", 2500, 800, 270, 60, 40),
    }};
    return m;
}

model::FirePrototype single_child_proto(const char* material_name, float inner = 60.0f, float outer = 600.0f,
                                        bool inside = false) {
    model::FirePrototype p;
    model::FireChildSpec c;
    c.name = "FireObject";
    c.inner_radius = inner;
    c.outer_radius = outer;
    c.material = material_name;
    c.inside = inside;
    p.children.push_back(c);
    return p;
}

model::FirePrototype open_house_proto() {
    model::FirePrototype p;
    model::FireChildSpec in;
    in.name = "Inside";
    in.position = {0, 0, 0};
    in.inner_radius = 150.0f;
    in.outer_radius = 300.0f;
    in.material = "HouseInterior";
    in.inside = true;
    p.children.push_back(in);

    model::FireChildSpec out;
    out.name = "Outside";
    out.position = {170.0f, 0, 0}; // touches Inside across wall (d=170 < 150+340)
    out.inner_radius = 340.0f;
    out.outer_radius = 600.0f;
    out.material = "HouseSmall";
    out.inside = false;
    p.children.push_back(out);
    return p;
}

struct FireWorld {
    Simulation sim;

    explicit FireWorld(const SimSetup& config) : sim(config) {}

    explicit FireWorld(FireParams params = {}, const model::FireMaterials* mats = nullptr,
                       const model::FireMaterials* base_mats = nullptr)
        : sim(setup(params, mats, base_mats)) {}

    static SimSetup setup(const FireParams& params, const model::FireMaterials* mats = nullptr,
                          const model::FireMaterials* base_mats = nullptr) {
        SimSetup s;
        s.fire.materials = mats ? mats : &test_materials();
        s.fire.base_materials = base_mats;
        s.fire.prototypes["crate.e4p"] = single_child_proto("WoodCrate");
        s.fire.prototypes["legacy_fryer.e4p"] = single_child_proto("LegacyKitchen");
        s.fire.prototypes["legacy_petrol.e4p"] = single_child_proto("LegacyPetrol", 120.0f);
        s.fire.prototypes["legacy_gas.e4p"] = single_child_proto("LegacyGas");
        s.fire.prototypes["legacy_elec.e4p"] = single_child_proto("LegacyElectricalCabinet", 60.0f, 300.0f, true);
        s.fire.prototypes["fryer.e4p"] = single_child_proto("Kitchen");
        s.fire.prototypes["petrol.e4p"] = single_child_proto("Petrol", 120.0f);
        s.fire.prototypes["gas.e4p"] = single_child_proto("Gas");
        s.fire.prototypes["gastank.e4p"] = single_child_proto("GasTank");
        s.fire.prototypes["elec.e4p"] = single_child_proto("ElectricalCabinet", 60.0f, 300.0f, true);
        s.fire.prototypes["metal.e4p"] = single_child_proto("MetalMagnesium");
        s.fire.prototypes["concrete.e4p"] = single_child_proto("Concrete");
        s.fire.prototypes["train.e4p"].material = "Train";
        s.fire.prototypes["smallhouse.e4p"] = single_child_proto("HouseVerySmall", 196.0f, 350.0f);
        s.fire.prototypes["openhouse.e4p"] = open_house_proto();
        s.fire.prototypes["car.e4p"].material = "CarExplosive";
        s.fire.prototypes["person.e4p"].material = "Person";
        s.fire.prototypes["firefighter.e4p"].material = "Firefighter";
        s.fire.params = params;
        return s;
    }

    ObjectId spawn(ObjectKind kind, const char* proto, Vec3 at) {
        const ObjectId id = sim.world().next_id();
        sim.execute(cmd::Spawn{kind, proto, "", at, 0, kNoPlayer});
        return id;
    }

    void run(float seconds) {
        const int ticks = static_cast<int>(std::lround(seconds / sim.dt()));
        for (int i = 0; i < ticks; ++i) {
            sim.tick();
        }
    }

    template <class Pred> float run_until(Pred pred, float seconds) {
        for (float t = 0; t < seconds; t += sim.dt()) {
            if (pred()) {
                return t;
            }
            sim.tick();
        }
        return -1.0f;
    }

    const FireSystem& fire() const { return sim.fire(); }
};

template <class E, class Pred> bool has_event(const std::vector<Event>& events, Pred pred) {
    for (const auto& ev : events) {
        if (const auto* e = std::get_if<E>(&ev); e && pred(*e)) {
            return true;
        }
    }
    return false;
}

template <class E> bool has_any_event(const std::vector<Event>& events) {
    return has_event<E>(events, [](const E&) { return true; });
}

} // namespace

TEST_CASE("fire: an opening mission cutscene holds fire until the player gets control") {
    FireWorld w;
    const auto crate = w.spawn(ObjectKind::Object, "crate.e4p", {});
    w.sim.execute(cmd::Ignite{crate, {}, 0});
    w.sim.set_mission_handler([](const MissionCall&) { return 0; });
    w.sim.execute(cmd::SetMissionActive{true});
    w.sim.execute(cmd::SetMissionCutscene{true});
    w.sim.execute(cmd::StartMissionTimer{"intro", 1, false, false});
    const float initial = w.fire().heat_release(crate);
    w.run(5);
    CHECK_FALSE(w.sim.is_mission_timer_started("intro"));
    REQUIRE(w.fire().is_burning(crate));
    CHECK(w.fire().heat_release(crate) == initial);

    w.sim.execute(cmd::SetMissionCutscene{false});
    w.run(2);
    const float resumed = w.fire().heat_release(crate);
    CHECK(resumed > initial);
    w.sim.execute(cmd::SetMissionCutscene{true});
    w.run(2);
    CHECK(w.fire().heat_release(crate) > resumed);
}

TEST_CASE("fire: scripted vehicle smoke gives time to cool before ignition") {
    FireWorld w;
    const auto car = w.spawn(ObjectKind::Vehicle, "car.e4p", {600, 0, 0});
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Smoking, 1});
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::SmokeLevelDuration, 2});
    REQUIRE(w.fire().is_smoking(car));
    SUBCASE("a repeated smoke command does not postpone ignition or restart it after suppression") {
        w.run(1);
        w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Smoking, 1});
        w.run(0.95f);
        CHECK_FALSE(w.fire().is_burning(car));
        w.run(0.05f);
        REQUIRE(w.fire().is_burning(car));
        w.sim.execute(cmd::StopBurning{car, {}});
        w.run(3);
        CHECK_FALSE(w.fire().is_smoking(car));
    }
    SUBCASE("cooling cancels pending ignition") {
        const auto ff = w.spawn(ObjectKind::Person, "firefighter.e4p", {300, 0, 0});
        w.sim.execute(cmd::SetEquipment{ff, model::kEquipFireExtinguisher});
        w.sim.execute(cmd::CoolAction{ff, car, Agent::WaterSpray, ExtinguishMode::Hand, 20, ActionInsert::NewList});
        w.run(0.5f);
        CHECK(w.fire().is_smoking(car));
        w.run(1);
        CHECK_FALSE(w.fire().is_smoking(car));
        w.run(2);
        CHECK_FALSE(w.fire().is_burning(car));
    }
    SUBCASE("zero duration leaves smoke under script control") {
        w.sim.execute(cmd::SetFireValue{car, {}, FireValue::SmokeLevelDuration, 0});
        w.run(3);
        CHECK(w.fire().is_smoking(car));
        CHECK_FALSE(w.fire().is_burning(car));
        w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Smoking, 0});
        w.sim.execute(cmd::SetFireValue{car, {}, FireValue::SmokeLevelDuration, 1});
        w.run(2);
        CHECK_FALSE(w.fire().is_smoking(car));
    }
}

TEST_CASE("fire: ExtinguishAll stops exposure even partway through a spread pass") {
    for (bool distant : {false, true}) {
        CAPTURE(distant);
        auto config = FireWorld::setup({});
        config.lod.enabled = distant;
        FireWorld w(config);
        const auto crate = w.spawn(ObjectKind::Object, "crate.e4p", {});
        const auto person = w.spawn(ObjectKind::Person, "person.e4p", {100, 0, 0});
        if (distant) {
            w.sim.submit({PlayerId{1}, cmd::ReportCamera{{50000, 0, 400}, {0, 0, -1}}});
        }
        w.sim.execute(cmd::SetFireValue{crate, {}, FireValue::HeatRelease, 2});
        w.run(0.30f); // one full spread pass and the first slice of the next
        if (distant) REQUIRE(w.sim.stats().lod.fire_tier_count[2] > 0);
        const float smoke = w.fire().smoke_fed(person);
        const float heat = w.fire().heat_dose(person);
        REQUIRE(smoke > 0);
        REQUIRE(heat > 0);

        w.sim.execute(cmd::ExtinguishAll{});
        CHECK(w.fire().smoke_fed(person) == smoke);
        CHECK(w.fire().heat_dose(person) == heat);
        w.run(0.5f);
        CHECK(w.fire().smoke_fed(person) < smoke);
        CHECK(w.fire().heat_dose(person) < heat);
    }
}

TEST_CASE("fire: ExtinguishAll leaves scripted smoke alone and does not rearm a gas fire") {
    FireParams params;
    params.agents_enabled = 1;
    params.gas_cloud_delay = 0.25f;
    FireWorld w(params);
    const auto car = w.spawn(ObjectKind::Vehicle, "car.e4p", {3000, 0, 0});
    const auto gas = w.spawn(ObjectKind::Object, "gas.e4p", {});
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Smoking, 1});
    w.sim.execute(cmd::Ignite{gas, {}});
    w.sim.tick();
    REQUIRE(w.fire().is_burning(gas));

    w.sim.execute(cmd::ExtinguishAll{});
    w.run(1);
    CHECK_FALSE(w.fire().is_burning(gas));
    Snapshot s;
    w.sim.write_snapshot(s);
    REQUIRE(s.fire_emitters.size() == 1);
    CHECK(s.fire_emitters.front().object == car);
    CHECK(s.fire_emitters.front().intensity == 0);
    CHECK(s.fire_emitters.front().smoke > 0);
}

TEST_CASE("fire: a bigger model holds more fuel") {
    model::Map map;
    for (int i = 0; i < 2; ++i) {
        model::MapObject o;
        o.id = static_cast<std::uint32_t>(i + 1);
        o.kind = model::MapObjectKind::Object;
        o.prototype = "tree.e4p";
        o.position = {static_cast<float>(i) * 5000.0f, 0, 0};
        const float half = i == 0 ? 200.0f : 500.0f; // bounding radius 300 and 750
        o.bounds = Aabb{{-half, -half, 0}, {half, half, half}};
        map.objects.push_back(o);
    }
    SimSetup setup = FireWorld::setup({});
    setup.fire.prototypes["tree.e4p"] = single_child_proto("TreeLarge");
    Simulation sim(map, setup);
    const auto fuel = [&](std::uint32_t id) {
        const auto info = sim.fire().fire(sim.fire().fire_child(ObjectId{id}, 0));
        REQUIRE(info);
        CHECK(info->category == FireCategory::Tree);
        return info->start_fuel_mj;
    };
    CHECK(fuel(2) > 3.5f * fuel(1));
}

TEST_CASE("fire: a material swap changes one point without replacing it or restarting its fire") {
    for (const bool original : {false, true}) {
        CAPTURE(original);
        auto config = FireWorld::setup({});
        config.fire.original = original;
        FireWorld w(config);
        const auto house = w.spawn(ObjectKind::OpenHouse, "openhouse.e4p", {});
        const auto first = w.fire().fire_child(house, 0);
        const auto second = w.fire().fire_child(house, 1);
        const auto other = w.spawn(ObjectKind::OpenHouse, "openhouse.e4p", {2000, 0, 0});
        w.sim.execute(cmd::SetFireValue{house, first, FireValue::Fuel, 0.45f});
        w.sim.execute(cmd::Ignite{house, first, 0});
        const auto before = w.fire().fire(first);
        REQUIRE(before);
        REQUIRE(before->burning);
        w.sim.execute(cmd::SetFireMaterial{house, first, "cOnCrEtE"});
        const auto after = w.fire().fire(first);
        REQUIRE(after);
        CHECK(after->material == "Concrete");
        CHECK(after->inside);
        CHECK(after->burning);
        CHECK(after->fuel == doctest::Approx(before->fuel));
        CHECK(after->intensity == doctest::Approx(before->intensity));
        CHECK(w.fire().fire(second)->material == "HouseSmall");
        CHECK(w.fire().fire(w.fire().fire_child(other, 0))->material == "HouseInterior");

        w.sim.execute(cmd::StopBurning{house, first});
        w.sim.execute(cmd::SetFireMaterial{house, first, "unknown"});
        w.sim.execute(cmd::SetFireMaterial{other, first, "WoodCrate"});
        w.sim.execute(cmd::SetFireMaterial{house, {}, "WoodCrate"});
        w.sim.execute(CommandMessage{PlayerId{1}, cmd::SetFireMaterial{house, first, "WoodCrate"}});
        CHECK(w.fire().fire(first)->material == "Concrete");
        w.sim.execute(cmd::Ignite{house, first, 1.0e8f});
        w.sim.execute(cmd::Ignite{house, first, 0});
        w.sim.execute(cmd::Ignite{house, second, 0});
        w.run(2);
        CHECK_FALSE(w.fire().fire(first)->burning);
        CHECK(w.fire().fire(second)->burning);
        w.sim.execute(cmd::SetFireMaterial{house, first, "WoodCrate"});
        w.sim.execute(cmd::Ignite{house, first, 0});
        CHECK(w.fire().fire(first)->burning);
    }
}

TEST_CASE("fire: a replacement inherits its material class unless the point has an explicit class") {
    auto config = FireWorld::setup({});
    config.fire.prototypes["openhouse.e4p"].children[1].fire_class = FireClass::Gas;
    FireWorld w(config);
    const auto house = w.spawn(ObjectKind::OpenHouse, "openhouse.e4p", {});
    const auto first = w.fire().fire_child(house, 0);
    const auto second = w.fire().fire_child(house, 1);
    w.sim.execute(cmd::SetFireMaterial{house, first, "Petrol"});
    CHECK(w.fire().fire(first)->declared_class == FireClass::Liquid);
    w.sim.execute(cmd::SetFireMaterial{house, first, "Kitchen"});
    CHECK(w.fire().fire(first)->declared_class == FireClass::CookingOil);
    w.sim.execute(cmd::SetFireValue{house, first, FireValue::Class, static_cast<float>(FireClass::CookingOil)});
    w.sim.execute(cmd::SetFireMaterial{house, first, "Petrol"});
    CHECK(w.fire().fire(first)->declared_class == FireClass::CookingOil);
    w.sim.execute(cmd::SetFireMaterial{house, second, "Petrol"});
    CHECK(w.fire().fire(second)->declared_class == FireClass::Gas);
}

TEST_CASE("fire: burn status weights fire points equally and persists after refuelling") {
    FireParams params;
    params.burnt_out_fuel_fraction = 0.001f;
    FireWorld w(params);
    const auto house = w.spawn(ObjectKind::OpenHouse, "openhouse.e4p", {});
    const auto first = w.fire().fire_child(house, 0);
    const auto second = w.fire().fire_child(house, 1);
    REQUIRE(w.fire().fire(first)->start_fuel_mj != w.fire().fire(second)->start_fuel_mj);
    const auto fuel = [&](FireId point, float fraction) {
        w.sim.execute(cmd::SetFireValue{house, point, FireValue::Fuel, fraction});
        w.sim.tick();
        return w.fire().burn_status(house);
    };
    CHECK(fuel(first, 0.0f) == BurnStatus::Normal);
    CHECK(fuel(second, 0.8f) == BurnStatus::HalfBurned);
    CHECK(fuel(second, 0.0102f) == BurnStatus::HalfBurned);
    CHECK(fuel(second, 0.01f) == BurnStatus::FullBurned);
    CHECK(fuel(second, 1.0f) == BurnStatus::FullBurned);
}

TEST_CASE("fire: full damage can precede flame extinction and scripts can restore the model") {
    FireParams params;
    params.burnt_out_fuel_fraction = 0.001f;
    FireWorld w(params);
    const auto crate = w.spawn(ObjectKind::Object, "crate.e4p", {});
    w.sim.execute(cmd::Ignite{crate, {}, 0});
    w.sim.execute(cmd::SetFireValue{crate, {}, FireValue::Fuel, 0.004f});
    w.sim.tick();
    CHECK(w.fire().burn_status(crate) == BurnStatus::HalfBurned);
    w.sim.tick();
    CHECK(w.fire().is_burning(crate));
    CHECK(w.fire().burn_status(crate) == BurnStatus::FullBurned);
    w.sim.execute(cmd::SetFireValue{crate, {}, FireValue::HeatRelease, 0});
    w.sim.tick();
    CHECK_FALSE(w.fire().is_burning(crate));
    CHECK(w.fire().burn_status(crate) == BurnStatus::FullBurned);
    w.sim.execute(cmd::SetFireValue{crate, {}, FireValue::BurnStatus, static_cast<float>(BurnStatus::Normal)});
    std::vector<BurnAmount> amounts;
    w.fire().write_burn_amounts(amounts);
    CHECK(amounts.empty());
}

TEST_CASE("fire: sudden exhaustion advances a stage per tick even after the last flame goes out") {
    FireWorld w;
    const auto crate = w.spawn(ObjectKind::Object, "crate.e4p", {});
    w.sim.execute(cmd::SetFireValue{crate, {}, FireValue::Fuel, 0});
    w.sim.tick();
    CHECK_FALSE(w.fire().is_burning(crate));
    CHECK(w.fire().burn_status(crate) == BurnStatus::HalfBurned);
    w.sim.tick();
    CHECK(w.fire().burn_status(crate) == BurnStatus::FullBurned);
}

TEST_CASE("fire: original heat falloff uses the receiving point's inner radius") {
    const model::FireMaterials materials{{material("WoodCrate", 10000, 1000, 60, 10, 0)}};
    auto setup = FireWorld::setup({}, &materials);
    setup.fire.original = true;
    setup.fire.prototypes["source"] = single_child_proto("WoodCrate", 5, 100);
    setup.fire.prototypes["small"] = single_child_proto("WoodCrate", 10, 100);
    setup.fire.prototypes["large"] = single_child_proto("WoodCrate", 40, 100);
    setup.fire.prototypes["interior"] = single_child_proto("WoodCrate", 40, 100, true);
    Simulation sim(setup);
    const auto spawn = [&](const char* proto, float x) {
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, proto, "", {x, 0, 0}, 0, kNoPlayer});
        return id;
    };
    const auto source = spawn("source", 0);
    const auto small = spawn("small", -60);
    const auto large = spawn("large", 60);
    const auto interior = spawn("interior", 55);
    sim.execute(cmd::Ignite{source, {}});
    for (int i = 0; i < 40; ++i) sim.tick();
    const float received = sim.fire().temperature(small);
    REQUIRE(received > 0);
    CHECK(sim.fire().temperature(interior) == 0);
    CHECK(sim.fire().temperature(large) == doctest::Approx(received * 0.64f / 0.25f));

    // The source is still hot, but it must not accelerate an already burning neighbour.
    sim.execute(cmd::Ignite{large, {}});
    sim.tick();
    CHECK(sim.fire().temperature(large) == doctest::Approx(100.0f * sim.dt()));
}

TEST_CASE("fire: original fire points respect their heat range for people too") {
    auto setup = FireWorld::setup({});
    setup.fire.original = true;
    setup.fire.prototypes["small"] = single_child_proto("LegacyKitchen", 30, 80);
    Simulation sim(setup);
    const auto source = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "small", "", {}, 0, kNoPlayer});
    const auto near_person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "person.e4p", "", {20, 0, 0}, 0, kNoPlayer});
    const auto far_person = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "person.e4p", "", {140, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Ignite{source, {}});
    for (int i = 0; i < 120; ++i) sim.tick();
    CHECK(sim.fire().heat_dose(near_person) > 0);
    CHECK(sim.fire().heat_dose(far_person) == 0);
    CHECK(sim.fire().smoke_fed(far_person) > 0);
}

TEST_CASE("fire: ambient heat uses current fire resistance without stacking it with gear") {
    for (bool original : {false, true}) {
        auto setup = FireWorld::setup({});
        setup.fire.original = original;
        auto& kit = setup.units["firefighter.e4p"].person.emplace();
        kit.resistance[static_cast<std::size_t>(InjuryReason::Fire)] = 3000;
        Simulation sim(setup);
        const auto source = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {}, 0, kNoPlayer});
        const auto a = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "firefighter.e4p", "", {60, 0, 0}, 0, kNoPlayer});
        const auto b = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "firefighter.e4p", "", {-60, 0, 0}, 0, kNoPlayer});
        sim.execute(cmd::SetPersonResistance{b, InjuryReason::Fire, 0});
        sim.execute(cmd::SetFireValue{source, {}, FireValue::HeatRelease, 1});
        for (int i = 0; i < 20; ++i) sim.tick();
        const float first_a = sim.fire().heat_dose(a);
        const float first_b = sim.fire().heat_dose(b);
        REQUIRE(first_b > 0);
        if (!original) {
            CHECK(first_a == doctest::Approx(first_b)); // physical model remains material-based
            continue;
        }
        CHECK(first_a == doctest::Approx(first_b * std::sqrt(1200.f / 3000))); // same 1200 material

        // Change protection mid-exposure. A value below the material does not weaken the kit.
        sim.execute(cmd::SetPersonResistance{a, InjuryReason::Fire, 250});
        sim.execute(cmd::SetPersonResistance{b, InjuryReason::Fire, 6000});
        for (int i = 0; i < 20; ++i) sim.tick();
        const float added_a = sim.fire().heat_dose(a) - first_a;
        REQUIRE(added_a > 0);
        CHECK(sim.fire().heat_dose(b) - first_b == doctest::Approx(added_a * std::sqrt(1200.f / 6000)));
        for (int i = 0; i < 400 && !sim.fire().injured(a); ++i) sim.tick();
        REQUIRE(sim.fire().injured(a));
        REQUIRE(sim.persons().find(b));
        CHECK_FALSE(sim.persons().find(b)->injured);
    }
}

TEST_CASE("fire: a stronger material still helps with the same high fire resistance") {
    auto setup = FireWorld::setup({});
    setup.fire.original = true;
    setup.fire.params.spread_interval = 0.05f; // refresh the exposure field every tick during cooldown
    FireWorld w(setup);
    const auto fire = w.spawn(ObjectKind::Object, "crate.e4p", {});
    const auto light = w.spawn(ObjectKind::Person, "person.e4p", {60, 0, 0});
    const auto heavy = w.spawn(ObjectKind::Person, "firefighter.e4p", {-60, 0, 0});
    for (const auto id : {light, heavy}) {
        w.sim.execute(cmd::SetPersonResistance{id, InjuryReason::Fire, 3000});
    }
    w.sim.execute(cmd::SetFireValue{fire, {}, FireValue::HeatRelease, 1});
    w.run(1);
    const float before = w.fire().heat_dose(heavy);
    REQUIRE(before > 0);
    CHECK(before / 1200 < w.fire().heat_dose(light) / 290);
    w.sim.execute(cmd::ExtinguishAll{});
    w.sim.execute(cmd::SetPersonResistance{heavy, InjuryReason::Fire, 0});
    CHECK(w.fire().heat_dose(heavy) == before);
    w.run(1);
    CHECK(w.fire().heat_dose(heavy) < before);
    CHECK(w.fire().heat_dose(heavy) > 0);
}

TEST_CASE("fire: personal fire resistance is not a mask or immunity to scripted heat") {
    auto setup = FireWorld::setup({});
    setup.fire.original = true;
    FireWorld w(setup);
    const auto source = w.spawn(ObjectKind::Object, "crate.e4p", {});
    const auto id = w.spawn(ObjectKind::Person, "person.e4p", {60, 0, 0});
    const auto control = w.spawn(ObjectKind::Person, "person.e4p", {-60, 0, 0});
    w.sim.execute(cmd::SetPersonResistance{id, InjuryReason::Fire, 999999});
    w.sim.execute(cmd::SetFireValue{source, {}, FireValue::HeatRelease, 1});
    w.run(1);
    CHECK(w.fire().heat_dose(id) > 0);
    CHECK(w.fire().smoke_fed(id) > 0);

    // Burning clothes still contribute their full dose next to the crate.
    const auto isolated = w.spawn(ObjectKind::Person, "person.e4p", {3000, 0, 0});
    const float prior = w.fire().heat_dose(id);
    const float prior_control = w.fire().heat_dose(control);
    w.sim.execute(cmd::Ignite{id, {}});
    w.sim.execute(cmd::Ignite{control, {}});
    w.sim.execute(cmd::Ignite{isolated, {}});
    w.sim.tick();
    const float direct = w.fire().heat_dose(isolated);
    const float mixed = w.fire().heat_dose(control) - prior_control;
    REQUIRE(direct > 0);
    REQUIRE(mixed > direct);
    const float expected = direct + (mixed - direct) * std::sqrt(290.f / 999999);
    CHECK(w.fire().heat_dose(id) - prior == doctest::Approx(expected));
    REQUIRE_FALSE(w.fire().injured(id));
    w.sim.execute(cmd::ReceivePersonEnergy{id, false, 290});
    CHECK(w.fire().injured(id));
}

TEST_CASE("fire: repeated gear swaps cannot recharge old damage during cooldown") {
    for (bool original : {false, true}) {
        auto setup = FireWorld::setup({});
        setup.fire.original = original;
        setup.units["person.e4p"].person.emplace();
        setup.units["firefighter.e4p"].person.emplace();
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "person.e4p", "", {}, 0, kNoPlayer});
        sim.execute(cmd::ReceivePersonEnergy{id, false, 200});
        sim.tick();
        REQUIRE(sim.persons().find(id));
        const float health = sim.persons().find(id)->health;
        REQUIRE(health > 0);
        REQUIRE(health < sim.persons().find(id)->max_health);
        for (int cycle = 0; cycle < 3; ++cycle) {
            for (const auto* kit : {"firefighter.e4p", "person.e4p"}) {
                sim.execute(cmd::ChangePrototype{id, kit});
                sim.tick();
                CHECK_FALSE(sim.persons().find(id)->injured);
                CHECK(sim.persons().find(id)->health == doctest::Approx(health));
            }
        }
        CHECK(sim.fire().heat_dose(id) > 0);
        CHECK(sim.fire().heat_dose(id) < 200);
    }
}

TEST_CASE("fire: changing gear updates heat protection without replacing the person or clearing exposure") {
    for (bool original : {false, true}) {
        auto setup = FireWorld::setup({});
        setup.fire.original = original;
        setup.units["person.e4p"].person.emplace();
        setup.units["firefighter.e4p"].person.emplace();
        Simulation sim(setup);
        const auto id = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Person, "person.e4p", "", {}, 0, kNoPlayer});
        const auto body = sim.fire().own_fire(id);
        sim.execute(cmd::ReceivePersonEnergy{id, false, 80});
        sim.execute(cmd::ChangePrototype{id, "Firefighter.e4p"});
        REQUIRE(sim.fire().own_fire(id) == body);
        REQUIRE(sim.fire().fire(body));
        CHECK(sim.fire().fire(body)->material == "Firefighter");
        CHECK(sim.fire().heat_dose(id) / 1200 == doctest::Approx(80.f / 290));
        sim.execute(cmd::ReceivePersonEnergy{id, false, 230});
        sim.tick();
        CHECK_FALSE(sim.fire().injured(id));
        const float fraction = sim.fire().heat_dose(id) / 1200;
        sim.execute(cmd::ChangePrototype{id, "person.e4p"});
        CHECK(sim.fire().fire(body)->material == "Person");
        CHECK(sim.fire().heat_dose(id) / 290 == doctest::Approx(fraction));
        sim.execute(cmd::ReceivePersonEnergy{id, false, 1});
        CHECK_FALSE(sim.fire().injured(id));
        sim.execute(cmd::ReceivePersonEnergy{id, false, 160});
        CHECK(sim.fire().injured(id));
        sim.execute(cmd::ChangePrototype{id, "firefighter.e4p"});
        CHECK(sim.fire().injured(id));
    }
}

TEST_CASE("fire: a mask swap stops new smoke intake without clearing prior exposure") {
    auto setup = FireWorld::setup({});
    setup.fire.original = true;
    setup.fire.prototypes["small"] = single_child_proto("LegacyKitchen", 30, 80);
    Simulation sim(setup);
    const auto source = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "small", "", {}, 0, kNoPlayer});
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "person.e4p", "", {140, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Ignite{source, {}});
    for (int i = 0; i < 80; ++i) sim.tick();
    const float prior = sim.fire().smoke_fed(id);
    REQUIRE(prior > 0);
    sim.execute(cmd::ChangePrototype{id, "firefighter.e4p"});
    CHECK(sim.fire().smoke_fed(id) == prior);
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(sim.fire().smoke_fed(id) < prior);
    sim.execute(cmd::ChangePrototype{id, "person.e4p"});
    for (int i = 0; i < 20; ++i) sim.tick();
    CHECK(sim.fire().smoke_fed(id) > prior);
}

TEST_CASE("fire: changing a vehicle body keeps its energy and uses the new material") {
    FireWorld w;
    const auto car = w.spawn(ObjectKind::Vehicle, "car.e4p", {});
    const auto body = w.fire().own_fire(car);
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Energy, 63});
    w.sim.execute(cmd::ChangePrototype{car, "train.e4p"});
    REQUIRE(w.fire().own_fire(car) == body);
    REQUIRE(w.fire().fire(body));
    CHECK(w.fire().fire(body)->material == "Train");
    CHECK(w.fire().energy(car) == doctest::Approx(63));
    w.sim.execute(cmd::Ignite{car, {}, 0});
    CHECK_FALSE(w.fire().is_burning(car));
    w.sim.execute(cmd::ChangePrototype{car, "missing.e4p"});
    CHECK(w.fire().fire(body)->material == "Train");
}

TEST_CASE("fire: a burning vehicle retains relative fire intensity and scripted fuel across a body swap") {
    auto setup = FireWorld::setup({});
    setup.fire.prototypes["paint"].material = "CarExplosive";
    setup.fire.prototypes["missing"].material = "UnknownMaterial";
    setup.fire.prototypes["truck"].material = "WoodCrate";
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {}, 0, kNoPlayer});
    const auto body = sim.fire().own_fire(id);
    sim.execute(cmd::Ignite{id, {}, 0});
    sim.execute(cmd::SetFireValue{id, {}, FireValue::Fuel, 1.5f});
    sim.execute(cmd::SetFireValue{id, {}, FireValue::Class, static_cast<float>(FireClass::Liquid)});
    sim.execute(cmd::ChangePrototype{id, "paint"});
    sim.execute(cmd::ChangePrototype{id, "missing"});
    const auto before = sim.fire().fire(body);
    REQUIRE(before);
    REQUIRE(before->burning);
    CHECK(before->material == "CarExplosive");
    CHECK(before->fire_class == FireClass::Liquid);
    sim.execute(cmd::ChangePrototype{id, "truck"});
    const auto after = sim.fire().fire(body);
    REQUIRE(after);
    CHECK(after->material == "WoodCrate");
    CHECK(after->fire_class == FireClass::Liquid);
    CHECK(after->burning);
    CHECK(after->intensity == doctest::Approx(before->intensity));
    CHECK(after->fuel_mj == doctest::Approx(1.5f * after->start_fuel_mj));
}

TEST_CASE("fire: mission counts exclude burning people and vehicles") {
    FireWorld w;
    const auto object = w.spawn(ObjectKind::Object, "crate.e4p", {});
    const auto house = w.spawn(ObjectKind::OpenHouse, "openhouse.e4p", {1000, 0, 0});
    const auto vehicle = w.spawn(ObjectKind::Vehicle, "car.e4p", {2000, 0, 0});
    const auto person = w.spawn(ObjectKind::Person, "person.e4p", {3000, 0, 0});
    for (const auto id : {object, house, vehicle, person}) {
        w.sim.execute(cmd::Ignite{id, {}});
        REQUIRE(w.fire().is_burning(id));
    }
    CHECK(w.sim.mission_counter("Burning Objects") == 1);
    CHECK(w.sim.mission_counter("Burning Houses") == 1);
    w.sim.execute(cmd::StopBurning{object, {}});
    CHECK(w.sim.mission_counter("Burning Objects") == 0);
}

TEST_CASE("fire: original one-second vehicle bodies resist radiant ignition without becoming immune") {
    const auto exposure = [](bool original, float resistance, float outer, bool wait_for_ignition = false) {
        const model::FireMaterials materials{{
            material("WoodCrate", 2000, 1000, 120, 10, 20),
            material("Car", 32000, 7000, 1, 3, 450, resistance),
        }};
        auto setup = FireWorld::setup({}, &materials, &materials);
        setup.fire.original = original;
        setup.fire.prototypes["source"] = single_child_proto("WoodCrate", 40, outer);
        setup.fire.prototypes["car.e4p"].material = "Car";
        FireWorld w(setup);
        const auto source = w.spawn(ObjectKind::Object, "source", {});
        const auto car = w.spawn(ObjectKind::Vehicle, "car.e4p", {110, 0, 0});
        w.sim.execute(cmd::SetFireValue{source, {}, FireValue::HeatRelease, 3});
        w.run(1);
        const float dose = w.fire().ignition_dose(car);
        REQUIRE(dose > 0);
        REQUIRE_FALSE(w.fire().is_burning(car));
        if (wait_for_ignition) {
            REQUIRE(w.run_until([&] { return w.fire().is_burning(car); }, 100) >= 0);
            w.run(5);
            CHECK(w.fire().is_burning(car)); // still uses the physical burn duration
        }
        return dose;
    };
    const float bare = exposure(true, 0, 600);
    const float light = exposure(true, 150, 600);
    const float medium = exposure(true, 2000, 600);
    const float heavy = exposure(true, 49999, 600);
    const float extreme = exposure(true, 999999, 600, true);
    CHECK(bare > light);
    CHECK(light > medium);
    CHECK(medium > heavy);
    CHECK(heavy > extreme);
    // At the same radiant flux, less of a short-range source's material heat reaches the body.
    const float short_range = exposure(true, 2000, 80);
    CHECK(short_range < medium);
    const float realistic = exposure(false, 0, 600);
    const float realistic_heavy = exposure(false, 49999, 600);
    CHECK(realistic == doctest::Approx(realistic_heavy));
}

TEST_CASE("fire: a timed vehicle fire spends only the energy for the fuel burned without protection") {
    const model::FireMaterials materials{{material("CustomBody", 10000, 2000, 30, 1, 50)}};
    auto setup = FireWorld::setup({}, &materials, &materials);
    setup.fire.original = true;
    setup.fire.prototypes["truck"].material = "CustomBody";
    FireWorld w(setup);
    const auto truck = w.spawn(ObjectKind::Vehicle, "truck", {});
    const auto body = w.fire().own_fire(truck);
    const float full = w.fire().max_energy(truck);
    w.sim.execute(cmd::Ignite{truck, body, 0});
    w.run(10);
    const auto burning = w.fire().fire(body);
    REQUIRE(burning);
    REQUIRE(burning->fuel > 0.5f);
    REQUIRE(burning->fuel < 0.9f);
    CHECK(w.fire().energy(truck) == doctest::Approx(full * burning->fuel).epsilon(0.0001));
    CHECK_FALSE(w.fire().exploded(truck));

    const auto before = w.fire().energy(truck);
    w.sim.execute(cmd::SetFireValue{truck, {}, FireValue::IgnoreEnergy, 1});
    w.run(2);
    CHECK(w.fire().energy(truck) == before);
    const auto protected_fuel = w.fire().fire(body)->fuel;
    CHECK(protected_fuel < burning->fuel);
    w.sim.execute(cmd::SetFireValue{truck, {}, FireValue::IgnoreEnergy, -1});
    w.run(2);
    const float spent = protected_fuel - w.fire().fire(body)->fuel;
    CHECK(w.fire().energy(truck) == doctest::Approx(before - full * spent).epsilon(0.0001));
    w.sim.execute(cmd::StopBurning{truck, body});
    const float after = w.fire().energy(truck);
    w.run(2);
    CHECK(w.fire().energy(truck) == after);
}

TEST_CASE("fire: a longer charge time does not make a one-second vehicle body burn out immediately") {
    const model::FireMaterials materials{{material("Car", 32000, 7000, 1, 3, 450, 90)}};
    auto setup = FireWorld::setup({}, &materials);
    setup.fire.original = true;
    setup.fire.prototypes["car.e4p"].material = "Car";
    Simulation sim(setup);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Ignite{car, {}, 0});
    for (int i = 0; i < 100; ++i) sim.tick();
    CHECK(sim.fire().is_burning(car));
    CHECK(sim.fire().energy(car) < sim.fire().max_energy(car));
}

TEST_CASE("fire: an extinguished legacy vehicle body stays out without re-igniting") {
    const model::FireMaterials materials{{material("Car", 130000, 35000, 1, 1, 200, 150)}};
    auto setup = FireWorld::setup({}, &materials);
    setup.fire.original = true;
    setup.fire.params.reignite_delay = 1.0f;
    setup.fire.prototypes["car.e4p"].material = "Car";
    Simulation sim(setup);
    const auto car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {}, 0, kNoPlayer});
    sim.execute(cmd::Ignite{car, {}, 0});
    for (int i = 0; i < 300; ++i) sim.tick(); // build up heat / residual_heat
    REQUIRE(sim.fire().is_burning(car));

    for (int i = 0; i < 600 && sim.fire().is_burning(car); ++i) {
        sim.execute(cmd::Extinguish{car, {}, Agent::WaterSpray, 1.0f, {}});
        sim.tick();
    }
    REQUIRE_FALSE(sim.fire().is_burning(car));
    CHECK_FALSE(sim.fire().is_smouldering(car));

    for (int i = 0; i < 200; ++i) sim.tick(); // well past reignite_delay (1s)
    CHECK_FALSE(sim.fire().is_burning(car));
}

TEST_CASE("fire: a hand line works through fast charging original fire points") {
    const model::FireMaterials materials{{material("Hall", 400000, 3000, 360, 120, 400)}};
    auto setup = FireWorld::setup({}, &materials);
    setup.fire.original = true;
    auto hall = single_child_proto("Hall");
    auto second = hall.children.front();
    second.position = {200, 0, 0};
    hall.children.push_back(second);
    setup.fire.prototypes["hall"] = hall;
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::House, "hall", "", {}, 0, kNoPlayer});
    const auto ff = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "", "", {300, 0, 0}, 0, kHostPlayer});
    const auto far_point = sim.fire().fire_child(id, 0), near_point = sim.fire().fire_child(id, 1);
    REQUIRE(far_point);
    REQUIRE(near_point);
    for (const auto point : {far_point, near_point}) {
        sim.execute(cmd::Ignite{id, point, 0});
        sim.execute(cmd::SetFireValue{id, point, FireValue::Temperature, 10});
    }
    const auto spray = [&](float energy) {
        const float amount = energy * sim.fire().params().legacy_flow_per_energy * sim.dt();
        sim.execute(cmd::Extinguish{id, {}, Agent::WaterSpray, amount, ff});
        sim.tick();
    };
    spray(5); // a weak stream is insufficient
    CHECK(sim.fire().fire(near_point)->temperature > 10);
    CHECK(sim.fire().fire(near_point)->temperature < sim.fire().fire(far_point)->temperature);
    for (int i = 0; i < 15; ++i) spray(20);
    CHECK_FALSE(sim.fire().fire(near_point)->burning);
    CHECK(sim.fire().fire(far_point)->burning);
    for (int i = 0; i < 40; ++i) spray(20);
    CHECK_FALSE(sim.fire().is_burning(id));
}

TEST_CASE("fire: original material charge, fuel, stage and extinguishing") {
    const model::FireMaterials materials{{material("TreeLarge", 2500, 350, 270, 60, 40, 10)}};
    auto setup = FireWorld::setup({}, &materials);
    setup.fire.original = true;
    setup.fire.prototypes["tree.e4p"] = single_child_proto("TreeLarge");
    Simulation sim(setup);
    const auto id = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Object, "tree.e4p", "", {}, 0, kNoPlayer});
    const auto point = sim.fire().fire_child(id, 0);
    sim.execute(cmd::SetFireValue{id, point, FireValue::Temperature, 100});
    sim.tick();
    CHECK_FALSE(sim.fire().is_burning(id));
    CHECK(sim.fire().temperature(id) == doctest::Approx(100 - 40 * sim.dt()));
    sim.execute(cmd::Ignite{id, point, 0});
    CHECK(sim.fire().temperature(id) == 0);
    sim.execute(cmd::SetFireValue{id, point, FireValue::Temperature, 100});
    sim.tick();
    const float temp = 100.0f + 350.0f * sim.dt() / 60.0f;
    CHECK(sim.fire().temperature(id) == doctest::Approx(temp));
    CHECK(sim.fire().fire(point)->fuel == doctest::Approx(1 - sim.dt() * temp / (350 * 270)));
    std::vector<FireEmitter> emitters;
    sim.fire().write_emitters(emitters);
    REQUIRE(emitters.size() == 1);
    CHECK(emitters.front().effect_index == 1);
    CHECK_FALSE(emitters.front().large);
    sim.execute(cmd::SetFireValue{id, point, FireValue::Large, 1});
    sim.fire().write_emitters(emitters);
    CHECK(emitters.front().large);
    CHECK(sim.fire().temperature(id) == doctest::Approx(temp));
    sim.execute(cmd::SetFireValue{id, point, FireValue::Temperature, 315});
    sim.tick();
    sim.fire().write_emitters(emitters);
    REQUIRE(emitters.size() == 1);
    CHECK(emitters.front().large);
    sim.execute(cmd::Extinguish{id, point, Agent::WaterSpray, 100, {}});
    sim.tick();
    CHECK_FALSE(sim.fire().is_burning(id));
    CHECK_FALSE(sim.fire().is_smouldering(id));
    CHECK(sim.fire().fire(point)->temperature == doctest::Approx(-30000));
    sim.execute(cmd::StopBurning{id, point});
    CHECK(sim.fire().fire(point)->temperature == -3000);
    sim.tick();
    CHECK(sim.fire().fire(point)->temperature == doctest::Approx(-3000 + 10 * sim.dt()));
    sim.execute(cmd::SetFireValue{id, point, FireValue::Temperature, 0});
    sim.execute(cmd::Ignite{id, point, 2510});
    CHECK(sim.fire().temperature(id) == doctest::Approx(10));
    sim.execute(cmd::SetFireValue{id, point, FireValue::Temperature, 350});
    sim.execute(cmd::SetFireValue{id, point, FireValue::Fuel, 0.0001f});
    sim.tick();
    CHECK_FALSE(sim.fire().is_burning(id));
    CHECK(sim.fire().fire(point)->fuel == 0);
}

TEST_CASE("fire: growth, indoor flashover, wall spread and collapse") {
    FireParams p;
    p.burn_ignites_all = 0.0f; // ignite only Inside child first
    FireWorld w(p);
    const ObjectId house = w.spawn(ObjectKind::OpenHouse, "openhouse.e4p", {0, 0, 0});

    w.sim.execute(cmd::Ignite{house, {}, 0});
    CHECK(w.fire().is_burning_inside(house));
    CHECK_FALSE(w.fire().is_burning_outside(house));
    CHECK(w.fire().category(house) == FireCategory::Room);

    // Interior room reaches flashover (7.5 MW peak at 300/1.5 = 200 s, starts at 1%).
    bool saw_flashover = false;
    const float t_flash = w.run_until(
        [&] {
            if (has_any_event<event::Flashover>(w.sim.events())) {
                saw_flashover = true;
            }
            return saw_flashover;
        },
        210.0f);
    CHECK(t_flash > 100.0f);
    CHECK(w.fire().heat_release(house) >= 7.4f);

    // Wall factor (60 * 0.25 = 15 kW/m^2 > 12.5 critical) eventually spreads to outside child.
    const float t_out = w.run_until([&] { return w.fire().is_burning_outside(house); }, 500.0f);
    CHECK(t_out >= 0.0f);
    CHECK(w.fire().is_completely_burning(house));

    // Speed burnout up to confirm full burnout -> Collapse event.
    w.sim.execute(cmd::SetFireParam{"fire_burnout_time_scale", 100.0f});
    bool collapsed = false;
    const float t_col = w.run_until(
        [&] {
            if (has_event<event::Collapsed>(w.sim.events(), [&](const auto& c) { return c.object == house; })) {
                collapsed = true;
            }
            return collapsed;
        },
        400.0f);
    CHECK(t_col >= 0.0f);
    CHECK(w.fire().burn_status(house) == BurnStatus::FullBurned);
    CHECK_FALSE(w.fire().is_burning(house));
}

TEST_CASE("fire: detached house radiation threshold and wind") {
    // summerhouse01 (Building: 10 MW, critical 12.5 kW/m^2, inner=196 -> 3.14 m).
    // At 6.0 m (375 wu), d_eff = 6.0 - 0.5*3.14 = 4.43 m => q = 3000/(4*pi*4.43^2) ~ 12.16 < 12.5 kW/m^2.
    FireWorld calm;
    const ObjectId a = calm.spawn(ObjectKind::House, "smallhouse.e4p", {0, 0, 0});
    const ObjectId b = calm.spawn(ObjectKind::House, "smallhouse.e4p", {375, 0, 0});
    calm.sim.execute(cmd::Ignite{a, {}, 0});
    calm.sim.execute(cmd::SetFireValue{a, {}, FireValue::HeatRelease, 10.0f});
    calm.run(120.0f);
    CHECK_FALSE(calm.fire().is_burning(b));

    // 5 m/s wind (18 km/h) toward b boosts flux by 1 + 0.03*18 = 1.54x -> ~18.7 > 12.5 kW/m^2 -> b ignites.
    FireWorld windy;
    const ObjectId wa = windy.spawn(ObjectKind::House, "smallhouse.e4p", {0, 0, 0});
    const ObjectId wb = windy.spawn(ObjectKind::House, "smallhouse.e4p", {375, 0, 0});
    const ObjectId wc = windy.spawn(ObjectKind::House, "smallhouse.e4p", {-375, 0, 0}); // upwind
    windy.sim.execute(cmd::SetWind{{1, 0, 0}, 5.0f});
    windy.sim.execute(cmd::Ignite{wa, {}, 0});
    windy.sim.execute(cmd::SetFireValue{wa, {}, FireValue::HeatRelease, 10.0f});
    CHECK(windy.run_until([&] { return windy.fire().is_burning(wb); }, 300.0f) >= 0.0f);
    CHECK_FALSE(windy.fire().is_burning(wc));
}

TEST_CASE("fire: extended building materials allow explicit ignition only on house children") {
    const model::FireMaterials mod{{material("HouseVerySmall", 1500000, 3000, 600, 30, 100, 80)}};
    for (bool original : {false, true}) {
        CAPTURE(original);
        auto setup = FireWorld::setup({}, &mod, &test_materials());
        setup.fire.original = original;
        setup.fire.prototypes["body.e4p"].material = "HouseVerySmall";
        FireWorld w(setup);

        const auto house = w.spawn(ObjectKind::House, "smallhouse.e4p", {});
        const auto point = w.fire().fire_child(house, std::size_t{0});
        REQUIRE(point);
        w.sim.execute(cmd::Ignite{house, point, 2000000});
        CHECK_FALSE(w.fire().is_burning(house));
        w.sim.execute(cmd::Ignite{house, {}, 0});
        CHECK(w.fire().is_burning(house));

        const auto open = w.spawn(ObjectKind::OpenHouse, "smallhouse.e4p", {});
        const auto child = w.fire().fire_child(open, std::size_t{0});
        REQUIRE(child);
        w.sim.execute(cmd::SetFireValue{open, child, FireValue::Active, 0});
        w.sim.execute(cmd::Ignite{open, child, 0});
        CHECK_FALSE(w.fire().is_burning(open));
        w.sim.execute(cmd::SetFireValue{open, child, FireValue::Active, 1});
        w.sim.execute(cmd::Ignite{open, child, 0});
        CHECK(w.fire().is_burning(open));

        // A prop may use the very same prototype. The owner of the point decides.
        const auto prop = w.spawn(ObjectKind::Object, "smallhouse.e4p", {});
        const auto body = w.spawn(ObjectKind::House, "body.e4p", {});
        REQUIRE(w.fire().num_active_fire_children(prop) == 1);
        REQUIRE(w.fire().own_fire(body));
        w.sim.execute(cmd::Ignite{prop, {}, 0});
        w.sim.execute(cmd::Ignite{body, {}, 0});
        CHECK_FALSE(w.fire().is_burning(prop));
        CHECK_FALSE(w.fire().is_burning(body));
    }
}

TEST_CASE("fire: extended building ignition requires a burnable base and sustained nonexplosive fuel") {
    model::FireMaterials base{{material("HouseVerySmall", 10000, 2000, 100, 15, 100, 30)}};
    model::FireMaterials mod{{material("HouseVerySmall", 1500000, 3000, 600, 30, 100, 80)}};
    auto& m = mod.materials.front();
    SUBCASE("no matching base material") { base.materials.clear(); }
    SUBCASE("fireproof base") { base.materials.front().ignition_heat = m.ignition_heat; }
    SUBCASE("explosive base") { base.materials.front().explodes = true; }
    SUBCASE("unchanged burn time") { m.burn_time = base.materials.front().burn_time; }
    SUBCASE("no growth") { m.growth_time = 0; }
    SUBCASE("no usable heat output") { m.heat_output = 1; }
    SUBCASE("explosive override") { m.explodes = true; }
    SUBCASE("fireproof resistance") { m.heat_resistance = FireParams{}.fireproof_heat_resistance; }

    FireWorld w({}, &mod, &base);
    const auto house = w.spawn(ObjectKind::House, "smallhouse.e4p", {});
    REQUIRE(w.fire().num_active_fire_children(house) == 1);
    w.sim.execute(cmd::Ignite{house, {}, 0});
    CHECK_FALSE(w.fire().is_burning(house));
}

TEST_CASE("fire: fireproof materials and mod/base ratios") {
    FireWorld fp;
    const ObjectId crate = fp.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId concrete = fp.spawn(ObjectKind::Object, "concrete.e4p", {60, 0, 0});
    const ObjectId train = fp.spawn(ObjectKind::Vehicle, "train.e4p", {60, 60, 0});
    fp.sim.execute(cmd::Ignite{crate, {}, 0});
    fp.sim.execute(cmd::Ignite{concrete, {}, 50000});
    fp.sim.execute(cmd::Ignite{train, {}, 50000});
    fp.run(10.0f);
    CHECK(fp.fire().is_burning(crate));
    CHECK_FALSE(fp.fire().is_burning(concrete));
    CHECK_FALSE(fp.fire().is_burning(train));
    // Burn() does not light them either...
    fp.sim.execute(cmd::Ignite{concrete, {}, 0});
    CHECK_FALSE(fp.fire().is_burning(concrete));

    // ...except a material made to be lit that way (mission 1's wood pile).
    model::FireMaterials heap_mats = test_materials();
    heap_mats.materials.push_back(material("heapm01", 10000000, 300, 180, 45, 0));
    SimSetup heap_setup = FireWorld::setup({}, &heap_mats);
    heap_setup.fire.prototypes["heap.e4p"] = single_child_proto("heapm01");
    Simulation heap_sim(heap_setup);
    const ObjectId heap = heap_sim.world().next_id();
    heap_sim.execute(cmd::Spawn{ObjectKind::Object, "heap.e4p", "", {}, 0, kNoPlayer});
    heap_sim.execute(cmd::Ignite{heap, {}, 50000});
    CHECK_FALSE(heap_sim.fire().is_burning(heap));
    heap_sim.execute(cmd::Ignite{heap, {}, 0});
    CHECK(heap_sim.fire().is_burning(heap));

    // Mod ratio clamping [0.25, 4.0]: mod chargetime 100x base 10 -> 4.0x growth time.
    model::FireMaterials mod_mats = test_materials();
    for (auto& m : mod_mats.materials) {
        if (m.name == "WoodCrate") {
            m.growth_time = 1000.0f; // 100x base 10 -> clamped at 4.0x
            m.burn_time = 120.0f;    // 2.0x base 60
        }
    }
    FireWorld base_w({}, &test_materials(), &test_materials());
    FireWorld mod_w({}, &mod_mats, &test_materials());
    const ObjectId b_c = base_w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId m_c = mod_w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    base_w.sim.execute(cmd::Ignite{b_c, {}, 0});
    mod_w.sim.execute(cmd::Ignite{m_c, {}, 0});
    base_w.run(30.0f);
    mod_w.run(30.0f);
    CHECK(base_w.fire().heat_release(b_c) > mod_w.fire().heat_release(m_c) * 2.0f);
    const auto m_info = mod_w.fire().fire(mod_w.fire().fire_child(m_c, std::size_t{0}));
    REQUIRE(m_info);
    CHECK(m_info->start_fuel_mj == doctest::Approx(200.0f * 2.0f));
}

TEST_CASE("fire: legacy water-only mode vs full agent matrix and hazards") {
    SUBCASE("agents_enabled = 0: every agent acts like water on Class A without hazards") {
        FireParams p;
        p.agents_enabled = 0.0f;
        p.reignite_delay = 1.0f;
        FireWorld w(p);
        const ObjectId fryer = w.spawn(ObjectKind::Object, "fryer.e4p", {0, 0, 0});
        const ObjectId elec = w.spawn(ObjectKind::Object, "elec.e4p", {2000, 0, 0});
        const ObjectId metal = w.spawn(ObjectKind::Object, "metal.e4p", {4000, 0, 0});
        const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {2100, 0, 0});
        w.sim.execute(cmd::Ignite{fryer, {}, 0});
        w.sim.execute(cmd::Ignite{elec, {}, 0});
        w.sim.execute(cmd::Ignite{metal, {}, 0});
        w.run(5.0f);

        bool flared = false;
        bool exploded = false;
        bool shocked = false;
        for (int i = 0; i < 1200; ++i) {
            w.sim.execute(cmd::Extinguish{fryer, {}, Agent::WaterSpray, 0.5f, {}});
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::CO2, 0.5f, ff});
            w.sim.execute(cmd::Extinguish{metal, {}, Agent::WaterJet, 0.5f, {}});
            w.sim.tick();
            if (has_any_event<event::FlaredUp>(w.sim.events())) {
                flared = true;
            }
            if (has_any_event<event::Exploded>(w.sim.events())) {
                exploded = true;
            }
            if (has_any_event<event::Injured>(w.sim.events())) {
                shocked = true;
            }
            if (!w.fire().is_burning(fryer) && !w.fire().is_smouldering(fryer) &&
                !w.fire().is_burning(elec) && !w.fire().is_smouldering(elec) &&
                !w.fire().is_burning(metal) && !w.fire().is_smouldering(metal)) {
                break;
            }
        }
        w.run(2.0f);
        CHECK_FALSE(flared);
        CHECK_FALSE(exploded);
        CHECK_FALSE(shocked);
        CHECK_FALSE(w.fire().is_burning(fryer));
        CHECK_FALSE(w.fire().is_burning(elec));
        CHECK_FALSE(w.fire().is_burning(metal));
    }

    SUBCASE("old-mod defaults (no declared class) are put out by water even when agents_enabled = 1") {
        FireParams p;
        p.agents_enabled = 1.0f;
        p.gas_cloud_delay = 1.0f;
        p.reignite_delay = 1.0f;
        FireWorld w(p);
        const ObjectId kitchen = w.spawn(ObjectKind::Object, "legacy_fryer.e4p", {0, 0, 0});
        const ObjectId elec = w.spawn(ObjectKind::Object, "legacy_elec.e4p", {2000, 0, 0});
        const ObjectId petrol = w.spawn(ObjectKind::Object, "legacy_petrol.e4p", {4000, 0, 0});
        const ObjectId gas = w.spawn(ObjectKind::Object, "legacy_gas.e4p", {6000, 0, 0});
        const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {2100, 0, 0});

        // Inferred categories still drive visuals/smoke/physics, while declared_class stays unset.
        CHECK(w.fire().category(kitchen) == FireCategory::Fryer);
        CHECK(w.fire().category(elec) == FireCategory::Electrical);
        CHECK_FALSE(w.fire().fire(w.fire().fire_child(kitchen, std::size_t{0}))->declared_class.has_value());

        w.sim.execute(cmd::Ignite{kitchen, {}, 0});
        w.sim.execute(cmd::Ignite{elec, {}, 0});
        w.sim.execute(cmd::Ignite{petrol, {}, 0});
        w.sim.execute(cmd::Ignite{gas, {}, 0});
        w.run(2.0f);

        bool flared = false;
        bool exploded = false;
        bool shocked = false;
        for (int i = 0; i < 1200; ++i) {
            w.sim.execute(cmd::Extinguish{kitchen, {}, Agent::WaterSpray, 0.5f, ff});
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::WaterSpray, 0.5f, ff});
            w.sim.execute(cmd::Extinguish{petrol, {}, Agent::WaterSpray, 1.5f, {}});
            w.sim.execute(cmd::Extinguish{gas, {}, Agent::WaterSpray, 0.5f, {}});
            w.sim.tick();
            if (has_any_event<event::FlaredUp>(w.sim.events())) {
                flared = true;
            }
            if (has_any_event<event::Exploded>(w.sim.events())) {
                exploded = true;
            }
            if (has_any_event<event::Injured>(w.sim.events())) {
                shocked = true;
            }
            if (!w.fire().is_burning(kitchen) && !w.fire().is_burning(elec) && !w.fire().is_burning(petrol) &&
                !w.fire().is_burning(gas)) {
                break;
            }
        }
        w.run(2.0f);
        CHECK_FALSE(flared);
        CHECK_FALSE(exploded);
        CHECK_FALSE(shocked);
        CHECK_FALSE(w.fire().is_burning(kitchen));
        CHECK_FALSE(w.fire().is_burning(elec));
        CHECK_FALSE(w.fire().is_burning(petrol));
        CHECK_FALSE(w.fire().is_burning(gas));
    }

    SUBCASE("non-cooling CO2 knockdown re-ignites without water overhaul") {
        FireParams p;
        p.agents_enabled = 1.0f;
        p.reignite_delay = 3.0f;
        FireWorld w(p);
        const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{crate, {}, 0});
        w.run(40.0f); // grow & build residual heat
        for (int i = 0; i < 40; ++i) {
            w.sim.execute(cmd::Extinguish{crate, {}, Agent::CO2, 1.0f, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(crate));
        CHECK(w.fire().is_smouldering(crate));
        CHECK(w.run_until([&] { return w.fire().is_burning(crate); }, 6.0f) >= 0.0f);

        // Now put out with WaterSpray and overhaul cool -> stays out.
        for (int i = 0; i < 400; ++i) {
            w.sim.execute(cmd::Extinguish{crate, {}, Agent::WaterSpray, 2.0f, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(crate));
        CHECK_FALSE(w.fire().is_smouldering(crate));
        w.run(6.0f);
        CHECK_FALSE(w.fire().is_burning(crate));
    }

    SUBCASE("cooking oil boil-over fireball: water fails vs wet chemical") {
        FireParams p;
        p.agents_enabled = 1.0f;
        FireWorld w(p);
        const ObjectId fryer = w.spawn(ObjectKind::Object, "fryer.e4p", {0, 0, 0});
        const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {100, 0, 0}); // 1.6 m away
        w.sim.execute(cmd::Ignite{fryer, {}, 0});
        bool flared = false;
        for (int i = 0; i < 60; ++i) {
            w.sim.execute(cmd::Extinguish{fryer, {}, Agent::WaterSpray, 5.0f, ff});
            w.sim.tick();
            if (has_any_event<event::FlaredUp>(w.sim.events())) {
                flared = true;
            }
        }
        CHECK(flared);
        CHECK(w.fire().is_burning(fryer)); // water must NOT put out cooking oil
        w.run(2.0f);
        CHECK(w.fire().heat_dose(ff) > 0.0f);

        for (int i = 0; i < 60; ++i) {
            w.sim.execute(cmd::Extinguish{fryer, {}, Agent::WetChemical, 2.0f, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(fryer));
    }

    SUBCASE("metal water reaction blasts vs powder D") {
        FireParams p;
        p.agents_enabled = 1.0f;
        FireWorld w(p);
        const ObjectId metal = w.spawn(ObjectKind::Object, "metal.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{metal, {}, 0});
        w.run(10.0f);
        const float before_q = w.fire().heat_release(metal);
        bool exploded = false;
        w.sim.execute(cmd::Extinguish{metal, {}, Agent::WaterJet, 20.0f, {}});
        w.sim.tick();
        if (has_any_event<event::Exploded>(w.sim.events())) {
            exploded = true;
        }
        CHECK(w.fire().heat_release(metal) > before_q);
        CHECK(exploded);

        for (int i = 0; i < 60; ++i) {
            w.sim.execute(cmd::Extinguish{metal, {}, Agent::PowderD, 5.0f, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(metal));
    }

    SUBCASE("petrol WaterJet spreads pool vs FoamB blanket") {
        FireParams p;
        p.agents_enabled = 1.0f;
        FireWorld w(p);
        const ObjectId petrol = w.spawn(ObjectKind::Object, "petrol.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{petrol, {}, 0});
        w.run(4.0f);
        const auto before = w.fire().fire(w.fire().fire_child(petrol, std::size_t{0}));
        REQUIRE(before);
        w.sim.execute(cmd::Extinguish{petrol, {}, Agent::WaterJet, 33.33f, {}});
        const auto after = w.fire().fire(w.fire().fire_child(petrol, std::size_t{0}));
        REQUIRE(after);
        CHECK(after->peak > before->peak);
        CHECK(after->inner_radius > before->inner_radius);

        for (int i = 0; i < 60; ++i) {
            w.sim.execute(cmd::Extinguish{petrol, {}, Agent::FoamB, 2.0f, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(petrol));
    }

    SUBCASE("live electrical: water fails & shocks close operator, CO2 + isolation puts it out") {
        FireParams p;
        p.agents_enabled = 1.0f;
        p.reignite_delay = 2.0f;
        FireWorld w(p);
        const ObjectId elec = w.spawn(ObjectKind::Object, "elec.e4p", {0, 0, 0});
        const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {300, 0, 0}); // 4.8 m < 10 m
        w.sim.execute(cmd::Ignite{elec, {}, 0});
        CHECK(w.fire().is_live(elec));
        // Neither WaterJet nor WaterSpray can extinguish a declared electrical fire.
        bool shocked = false;
        for (int i = 0; i < 60; ++i) {
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::WaterJet, 5.0f, ff});
            w.sim.tick();
            if (has_event<event::Injured>(w.sim.events(), [&](const auto& e) {
                    return e.object == ff && e.cause == InjuryCause::Shock;
                })) {
                shocked = true;
            }
        }
        CHECK(w.fire().is_burning(elec));
        CHECK(w.fire().life(ff) == 0.0f);
        CHECK(shocked);

        // CO2 indoors puts flame out, re-ignites while live, stays out once Live=0 and extinguished with CO2.
        const ObjectId masked_ff = w.spawn(ObjectKind::Person, "firefighter.e4p", {300, 100, 0});
        for (int i = 0; i < 20; ++i) {
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::CO2, 1.0f, masked_ff});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(elec));
        CHECK(w.fire().smoke_fed(masked_ff) == 0.0f); // breathing mask blocks CO2/smoke
        CHECK(w.run_until([&] { return w.fire().is_burning(elec); }, 4.0f) >= 0.0f);

        w.sim.execute(cmd::SetFireValue{elec, {}, FireValue::Live, 0.0f});
        CHECK_FALSE(w.fire().is_live(elec));
        // WaterSpray still cannot extinguish a declared electrical fire even after isolation.
        for (int i = 0; i < 60; ++i) {
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::WaterSpray, 5.0f, masked_ff});
            w.sim.tick();
        }
        CHECK(w.fire().is_burning(elec));

        // CO2 now extinguishes it permanently without re-ignition.
        for (int i = 0; i < 20; ++i) {
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::CO2, 1.0f, masked_ff});
            w.sim.tick();
        }
        w.run(4.0f);
        CHECK_FALSE(w.fire().is_burning(elec));
    }

    SUBCASE("opt-in via prototype, map entity and SetFireValue") {
        SimSetup s = FireWorld::setup({});
        auto proto_elec = single_child_proto("WoodCrate");
        proto_elec.fire_class = FireClass::Electrical;
        s.fire.prototypes["proto_elec.e4p"] = proto_elec;
        s.fire.map_fires.push_back({99, "map_grease", {2000, 0, 0}, 60.0f, 300.0f, "WoodCrate", FireClass::CookingOil});
        Simulation sim(std::move(s));

        const ObjectId pe = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "proto_elec.e4p", "", {0, 0, 0}, 0, kNoPlayer});
        const ObjectId crate = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Object, "crate.e4p", "", {4000, 0, 0}, 0, kNoPlayer});
        const FireId mf = sim.fire().map_fire("map_grease");
        REQUIRE(mf);

        sim.execute(cmd::Ignite{pe, {}, 0});
        sim.execute(cmd::Ignite{kNoObject, mf, 0});
        sim.execute(cmd::Ignite{crate, {}, 0});
        sim.execute(cmd::SetFireValue{crate, {}, FireValue::Class, static_cast<float>(FireClass::CookingOil)});

        for (int i = 0; i < 40; ++i) {
            sim.execute(cmd::Extinguish{pe, {}, Agent::WaterSpray, 5.0f, {}});
            sim.execute(cmd::Extinguish{kNoObject, mf, Agent::WaterSpray, 5.0f, {}});
            sim.execute(cmd::Extinguish{crate, {}, Agent::WaterSpray, 5.0f, {}});
            sim.tick();
        }
        CHECK(sim.fire().is_burning(pe));
        REQUIRE(sim.fire().fire(mf));
        CHECK(sim.fire().fire(mf)->burning);
        CHECK(sim.fire().is_burning(crate));
    }

    SUBCASE("live gas cloud explosion vs valve close and tank BLEVE vs cooling") {
        FireParams p;
        p.agents_enabled = 1.0f;
        p.gas_cloud_delay = 2.0f;
        p.gas_valve_close_time = 2.0f;
        p.bleve_time_100l = 6.0f;
        FireWorld w(p);

        const ObjectId gas = w.spawn(ObjectKind::Object, "gas.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{gas, {}, 0});
        for (int i = 0; i < 10; ++i) {
            w.sim.execute(cmd::Extinguish{gas, {}, Agent::Powder, 1.0f, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(gas));
        // Still live -> unburnt gas explodes & re-ignites.
        bool gas_boom = false;
        CHECK(w.run_until(
                  [&] {
                      if (has_any_event<event::Exploded>(w.sim.events())) {
                          gas_boom = true;
                      }
                      return gas_boom && w.fire().is_burning(gas);
                  },
                  4.0f) >= 0.0f);
        // Closing gas valve burns out cleanly.
        w.sim.execute(cmd::SetFireValue{gas, {}, FireValue::Live, 0.0f});
        CHECK(w.run_until([&] { return !w.fire().is_burning(gas); }, 4.0f) >= 0.0f);
        CHECK_FALSE(w.fire().is_burning(gas));

        // BLEVE tank heated by flame -> explodes; cooling reverses it.
        const ObjectId tank_cool = w.spawn(ObjectKind::Object, "gastank.e4p", {3000, 0, 0});
        const ObjectId tank_boom = w.spawn(ObjectKind::Object, "gastank.e4p", {6000, 0, 0});
        w.sim.execute(cmd::Ignite{tank_cool, {}, 0});
        w.sim.execute(cmd::Ignite{tank_boom, {}, 0});
        for (float t = 0; t < 6.0f; t += w.sim.dt()) {
            w.sim.execute(cmd::Extinguish{tank_cool, {}, Agent::WaterSpray, 0.1f, {}}); // > 1.667 L/s cooling
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().exploded(tank_cool));
        CHECK(w.fire().exploded(tank_boom));
    }
}

TEST_CASE("fire: vehicles never auto-explode and persons take thermal + smoke dose") {
    FireParams p;
    p.fire_burnout_time_scale = 200.0f;
    FireWorld w(p);
    const ObjectId car = w.spawn(ObjectKind::Vehicle, "car.e4p", {0, 0, 0});
    w.sim.execute(cmd::Ignite{car, {}, 0});
    CHECK(w.run_until([&] { return w.fire().burn_status(car) == BurnStatus::FullBurned; }, 60.0f) >= 0.0f);
    CHECK_FALSE(w.fire().exploded(car)); // no auto-explosion
    CHECK(w.fire().energy(car) == 0.0f);

    // Explicit Explode() still works on non-auto-exploding car2.
    const ObjectId car2 = w.spawn(ObjectKind::Vehicle, "car.e4p", {2000, 0, 0});
    w.sim.execute(cmd::Explode{car2, 0});
    CHECK(w.fire().exploded(car2));

    // Persons: thermal dose & smoke FED vs Firefighter SCBA mask & PushIgnoreEnergy.
    FireParams pp;
    FireWorld pw(pp);
    const ObjectId src = pw.spawn(ObjectKind::Object, "fryer.e4p", {5000, 0, 0});
    const ObjectId civ = pw.spawn(ObjectKind::Person, "person.e4p", {5120, 0, 0});         // 1.9 m from 1 MW
    const ObjectId scba = pw.spawn(ObjectKind::Person, "firefighter.e4p", {5120, 40, 0});   // masked
    const ObjectId immune = pw.spawn(ObjectKind::Person, "person.e4p", {5120, -40, 0});
    pw.sim.execute(cmd::SetFireValue{immune, {}, FireValue::IgnoreEnergy, 1.0f});
    pw.sim.execute(cmd::Ignite{src, {}, 0});
    pw.sim.execute(cmd::SetFireValue{src, {}, FireValue::HeatRelease, 1.0f});

    bool civ_endangered = false;
    bool civ_injured = false;
    pw.run_until(
        [&] {
            if (has_event<event::Endangered>(pw.sim.events(), [&](const auto& e) { return e.object == civ; })) {
                civ_endangered = true;
            }
            if (has_event<event::Injured>(pw.sim.events(), [&](const auto& e) { return e.object == civ; })) {
                civ_injured = true;
            }
            return civ_injured;
        },
        45.0f);
    CHECK(civ_endangered);
    CHECK(civ_injured);
    CHECK(pw.fire().smoke_fed(scba) == 0.0f); // masked
    CHECK(pw.fire().life(immune) == doctest::Approx(pp.person_max_life));

    // ReceivePersonEnergy heat + water cooling.
    const ObjectId recv = pw.spawn(ObjectKind::Person, "person.e4p", {-5000, 0, 0});
    pw.sim.execute(cmd::ReceivePersonEnergy{recv, false, 100.0f});
    CHECK(pw.fire().heat_dose(recv) == doctest::Approx(100.0f));
    pw.sim.execute(cmd::ReceivePersonEnergy{recv, true, 15.0f});
    CHECK(pw.fire().heat_dose(recv) < 100.0f);
}

TEST_CASE("fire: ExtinguishAction completes overhaul cooling with water") {
    FireWorld w;
    const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId ff = w.spawn(ObjectKind::Person, "firefighter.e4p", {80, 0, 0});
    w.sim.execute(cmd::Ignite{crate, {}, 0});
    w.run(25.0f);
    w.sim.execute(cmd::ExtinguishAction{ff, crate, {}, {}, Agent::WaterSpray, ExtinguishMode::Hand, 3.333f,
                                        ActionInsert::NewList});
    CHECK(w.run_until([&] {
              const auto* m = w.sim.world().mover(ff);
              return m && m->actions.empty() && !w.fire().is_burning(crate);
          },
          60.0f) >= 0.0f);
    CHECK_FALSE(w.fire().is_smouldering(crate));
}

TEST_CASE("fire: FireParams table, sections and text serialization") {
    FireParams p;
    CHECK(p.get("fire_growth_time_scale") == 1.5f);
    CHECK(p.get("cat.room.peak_mw") == 7.5f);
    CHECK(p.get("agent.wet_chemical.cooking_oil") == 8.0f);
    CHECK(p.get("agent.co2.cools") == 0.0f);
    CHECK_FALSE(p.get("nonexistent").has_value());
    CHECK_FALSE(p.set("fire_growth_time_scale", NAN));

    for (const auto& i : FireParams::table()) {
        INFO(i.name);
        CHECK(p.get(i.name).has_value());
    }

    FireParams q;
    const auto n = q.read_text(p.write_text());
    REQUIRE(n.ok());
    CHECK(*n == FireParams::table().size());

    const auto sections =
        q.read_text("# comment\nagents_enabled = 1\n[cat.car]\npeak_mw = 6.5\n[agent.foam_b]\nliquid = 4.0\n");
    REQUIRE(sections.ok());
    CHECK(q.agents_enabled == 1.0f);
    CHECK(q.categories[static_cast<std::size_t>(FireCategory::Car)].peak_mw == doctest::Approx(6.5f));
    CHECK(q.agents[static_cast<std::size_t>(Agent::FoamB)].power[static_cast<std::size_t>(FireClass::Liquid)] ==
          doctest::Approx(4.0f));
    CHECK_FALSE(q.read_text("fire_growth_time_scale = abc").ok());
}

TEST_CASE("SetFireParam live-updates category peak_mw and fuel_mj and Snapshot reports watched fires") {
    FireWorld w;
    const ObjectId car = w.spawn(ObjectKind::Vehicle, "car.e4p", {100, 100, 0});
    w.sim.execute(cmd::Ignite{car, kNoFire, 0.0f});
    w.sim.tick();

    const FireId fid = w.sim.fire().own_fire(car);
    REQUIRE(fid);
    const auto before = w.sim.fire().fire(fid);
    REQUIRE(before.has_value());
    // The test car's material decides its category; tune that category, whichever it is.
    const std::string cat = "cat." + std::string(model::fire_category_name(before->category));
    const float old_fuel = w.sim.fire().params().get(cat + ".fuel_mj").value_or(0.0f);
    REQUIRE(old_fuel > 0.0f);
    CHECK(before->peak == doctest::Approx(w.sim.fire().params().get(cat + ".peak_mw").value_or(0.0f)));

    w.sim.execute(cmd::SetFireParam{cat + ".peak_mw", 12.0f});
    w.sim.execute(cmd::SetFireParam{cat + ".fuel_mj", old_fuel * 4.0f});
    w.sim.tick();

    const auto after = w.sim.fire().fire(fid);
    REQUIRE(after.has_value());
    CHECK(after->peak == doctest::Approx(12.0f));
    CHECK(after->start_fuel_mj == doctest::Approx(before->start_fuel_mj * 4.0f)); // the material's ratio stays

    Snapshot snap;
    w.sim.write_snapshot(snap);
    CHECK(snap.fire_stats.fires == 1);
    CHECK(snap.fire_stats.burning == 1);
    CHECK(snap.watched_fires.empty());
    CHECK_FALSE(snap.fire_params.has_value());

    w.sim.watch(car);
    w.sim.request_fire_params();
    w.sim.write_snapshot(snap);
    REQUIRE(snap.watched_fires.size() == 1);
    CHECK(snap.watched_fires[0].id == fid);
    CHECK(snap.watched_fires[0].peak == doctest::Approx(12.0f));
    REQUIRE(snap.fire_params.has_value());
    CHECK(snap.fire_params->get(cat + ".peak_mw").value_or(0.0f) == doctest::Approx(12.0f));

    // Next snapshot clears fire_params automatically.
    w.sim.write_snapshot(snap);
    CHECK_FALSE(snap.fire_params.has_value());
}

TEST_CASE("fire: OnExplode runs once before campaign damage and can veto tank explosions") {
    FireParams params;
    params.agents_enabled = 1.0f;
    params.bleve_time_100l = 6.0f;
    FireWorld w(params);
    const auto tank = w.spawn(ObjectKind::Object, "gastank.e4p", {});
    const auto car = w.spawn(ObjectKind::Vehicle, "car.e4p", {5000, 0, 0});
    w.sim.execute(cmd::SetMissionActive{true});
    w.sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != MissionCall::Kind::Explode) return 0;
        CHECK_FALSE(w.fire().exploded(call.object));
        if (call.object == car) CHECK(w.fire().energy(car) > 0);
        return call.object == tank ? 1 : 0;
    });
    w.sim.execute(cmd::Explode{car});
    w.sim.execute(cmd::Ignite{tank, {}, 0});
    w.run(6.0f);
    CHECK(w.fire().exploded(car));
    CHECK_FALSE(w.fire().exploded(tank));
    CHECK(w.sim.mission_calls_made(MissionCall::Kind::Explode) == 2);
    w.sim.execute(cmd::ExplodeAt{{10000, 0, 0}});
    w.sim.tick();
    CHECK(has_any_event<event::Exploded>(w.sim.events()));
    CHECK(w.sim.mission_calls_made(MissionCall::Kind::Explode) == 2);
}

TEST_CASE("fire: OnExplode can suppress gas cloud ignition and metal blasts") {
    FireParams params;
    params.agents_enabled = 1.0f;
    params.gas_cloud_delay = 2.0f;
    FireWorld w(params);
    const auto gas = w.spawn(ObjectKind::Object, "gas.e4p", {});
    const auto metal = w.spawn(ObjectKind::Object, "metal.e4p", {4000, 0, 0});
    w.sim.execute(cmd::SetMissionActive{true});
    bool cloud = false, reaction = false;
    w.sim.set_mission_handler([&](const MissionCall& call) {
        if (call.kind != MissionCall::Kind::Explode) return 0;
        cloud |= call.object == gas;
        reaction |= call.object == metal;
        return 1;
    });
    w.sim.execute(cmd::Ignite{gas, {}, 0});
    w.sim.execute(cmd::Ignite{metal, {}, 0});
    for (int i = 0; i < 10; ++i) {
        w.sim.execute(cmd::Extinguish{gas, {}, Agent::Powder, 1.0f, {}});
        w.sim.tick();
    }
    REQUIRE_FALSE(w.fire().is_burning(gas));
    w.sim.execute(cmd::Extinguish{metal, {}, Agent::WaterJet, 20.0f, {}});
    for (int i = 0; i < 80; ++i) {
        w.sim.tick();
        CHECK_FALSE(has_any_event<event::Exploded>(w.sim.events()));
    }
    CHECK(cloud);
    CHECK(reaction);
    CHECK_FALSE(w.fire().is_burning(gas));
}

TEST_CASE("fire: a map starts only the specified placement and fire child") {
    model::Map map;
    model::MapObject house;
    house.prototype = "openhouse.e4p";
    house.kind = model::MapObjectKind::OpenHouse;
    house.id = 42;
    map.objects.push_back(house);
    house.id = 87;
    map.objects.push_back(house);
    for (bool original : {false, true}) {
        SimSetup setup = FireWorld::setup({});
        setup.fire.original = original;
        setup.initial_fires = {{0, 0, false, false}, {0, 9}, {1, 1}, {2, 0}};
        Simulation sim(map, setup);
        const auto& fire = sim.fire();
        CHECK_FALSE(fire.is_burning(ObjectId{42}));
        const auto disabled = fire.fire_child(ObjectId{42}, 0);
        REQUIRE(fire.fire(disabled));
        CHECK_FALSE(fire.fire(disabled)->active);
        sim.execute(cmd::Ignite{ObjectId{42}, disabled});
        CHECK_FALSE(fire.is_burning(ObjectId{42}));
        sim.execute(cmd::SetFireValue{ObjectId{42}, disabled, FireValue::Active, 1});
        sim.execute(cmd::Ignite{ObjectId{42}, disabled});
        CHECK(fire.is_burning(ObjectId{42}));
        const auto inside = fire.fire(fire.fire_child(ObjectId{87}, 0));
        const auto outside = fire.fire(fire.fire_child(ObjectId{87}, 1));
        REQUIRE(inside);
        REQUIRE(outside);
        CHECK_FALSE(inside->burning);
        CHECK(outside->burning);
    }
}

TEST_CASE("fire: Freeplay keeps a staged fire dormant until the incident prop is first revealed") {
    model::Map map;
    auto& prop = map.objects.emplace_back();
    prop.id = 42;
    prop.name = "ccard_12";
    prop.prototype = "openhouse.e4p";
    prop.kind = model::MapObjectKind::OpenHouse;
    const ObjectId id{42};
    for (bool original : {false, true}) {
        auto setup = FireWorld::setup({});
        setup.freeplay = true;
        setup.fire.original = original;
        setup.initial_fires = {{0, 0, false, false}, {0, 1}};
        Simulation sim(map, setup);
        sim.tick();
        CHECK_FALSE(sim.fire().is_burning(id));
        Snapshot snap;
        sim.write_snapshot(snap);
        CHECK(snap.fire_emitters.empty());

        sim.execute(cmd::SetHidden{id, false});
        CHECK_FALSE(sim.fire().fire(sim.fire().fire_child(id, 0))->active);
        CHECK(sim.fire().fire(sim.fire().fire_child(id, 1))->burning);
        sim.execute(cmd::ExtinguishAll{});
        sim.execute(cmd::SetHidden{id, true});
        sim.execute(cmd::SetHidden{id, false});
        CHECK_FALSE(sim.fire().is_burning(id));
    }
}

TEST_CASE("fire: energy assignment and destruction have distinct effects across ticks") {
    FireWorld w;
    const auto car = w.spawn(ObjectKind::Vehicle, "car.e4p", {});
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::DamageVehicle, 1});
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Energy, 0});
    w.sim.tick();
    CHECK_FALSE(w.fire().destroyed(car));
    CHECK(w.fire().energy(car) == 0);
    for (const auto& event : w.sim.events()) CHECK_FALSE(std::holds_alternative<event::Destroyed>(event));

    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::DestroyVehicle, 0});
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::DestroyVehicle, 0});
    w.sim.tick();
    CHECK(w.fire().destroyed(car));
    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::Energy, 125});
    CHECK(w.fire().destroyed(car));
    CHECK(w.fire().energy(car) == 125);
    int count = 0;
    for (const auto& event : w.sim.events()) {
        if (std::holds_alternative<event::Destroyed>(event)) ++count;
    }
    CHECK(count == 1);
}

TEST_CASE("fire: persons do not catch fire from external heat or blasts by default") {
    FireWorld w;
    const ObjectId src = w.spawn(ObjectKind::Object, "fryer.e4p", {0, 0, 0});
    const ObjectId ped = w.spawn(ObjectKind::Person, "person.e4p", {60, 0, 0});
    w.sim.execute(cmd::Ignite{src, {}, 0});
    w.sim.execute(cmd::Explode{src, 200.0f});
    w.sim.tick();
    CHECK_FALSE(w.fire().is_burning(ped));
}

TEST_CASE("fire: a destroyed vehicle stops moving, turns off lights and ejects injured passengers") {
    FireWorld w;
    const ObjectId car = w.spawn(ObjectKind::Vehicle, "car.e4p", {100, 100, 0});
    const ObjectId ped = w.spawn(ObjectKind::Person, "person.e4p", {100, 100, 0});
    w.sim.execute(cmd::SetLight{car, LightKind::Blue, 1});
    w.sim.execute(cmd::AddPassenger{car, ped});
    w.sim.execute(cmd::MoveTo{car, {500, 100, 0}});
    w.sim.tick();
    REQUIRE(w.sim.world().lights(car).blue);
    REQUIRE(w.sim.world().mover(ped)->vehicle == car);

    w.sim.execute(cmd::SetFireValue{car, {}, FireValue::DestroyVehicle, 0});
    w.sim.tick();

    CHECK(w.fire().destroyed(car));
    CHECK_FALSE(w.sim.world().lights(car).blue);
    const Mover* cm = w.sim.world().mover(car);
    REQUIRE(cm);
    CHECK(cm->actions.empty());
    CHECK(cm->passengers.empty());
    CHECK(cm->speed == 0.0f);
    const Mover* pm = w.sim.world().mover(ped);
    REQUIRE(pm);
    CHECK_FALSE(pm->vehicle);
    const PersonState* ps = w.sim.persons().find(ped);
    REQUIRE(ps);
    CHECK(ps->injured);
}

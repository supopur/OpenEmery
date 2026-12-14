// Fire: physical combustion, spread, smoke, damage, agents and hazards (docs/fire.md).
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output, float burn, float growth, float cooling,
                             float resistance = 0.0f, bool explodes = false, float force = 0.0f, float radius = 0.0f) {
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
    return m;
}

const model::FireMaterials& test_materials() {
    static const model::FireMaterials m{{
        material("WoodCrate", 2000, 1000, 60, 10, 20),
        material("HouseInterior", 2000, 3000, 120, 20, 100, 50),
        material("HouseSmall", 20000, 3000, 120, 20, 100, 50),
        material("HouseVerySmall", 10000, 2000, 100, 15, 100, 30),
        material("Kitchen", 2000, 2000, 120, 5, 10),
        material("Petrol", 500, 5000, 30, 3, 10),
        material("GasTank", 2000, 4000, 60, 5, 10, 0, true, 4000, 900),
        material("Gas", 1000, 3000, 60, 5, 10, 0, false, 3000, 600),
        material("ElectricalCabinet", 5000, 2000, 60, 10, 20),
        material("MetalMagnesium", 10000, 4000, 120, 20, 10),
        material("CarExplosive", 50000, 2000, 1, 1, 100, 150, true, 3500, 700),
        material("Concrete", 1000000, 0, 100, 100, 100, 1000),
        material("Train", 999999, 0, 100, 100, 100, 99999),
        material("Person", 1, 1, 1, 1, 0, 50),
        material("Firefighter", 1, 1, 1, 1, 0, 1200),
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

    explicit FireWorld(FireParams params = {}, const model::FireMaterials* mats = nullptr,
                       const model::FireMaterials* base_mats = nullptr)
        : sim(setup(params, mats, base_mats)) {}

    static SimSetup setup(const FireParams& params, const model::FireMaterials* mats = nullptr,
                          const model::FireMaterials* base_mats = nullptr) {
        SimSetup s;
        s.fire.materials = mats ? mats : &test_materials();
        s.fire.base_materials = base_mats;
        s.fire.prototypes["crate.e4p"] = single_child_proto("WoodCrate");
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
    SUBCASE("agents_enabled = 0: water works everywhere without hazards") {
        FireParams p;
        p.agents_enabled = 0.0f;
        FireWorld w(p);
        const ObjectId fryer = w.spawn(ObjectKind::Object, "fryer.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{fryer, {}, 0});
        bool flared = false;
        for (int i = 0; i < 600; ++i) {
            w.sim.execute(cmd::Extinguish{fryer, {}, Agent::WaterSpray, 0.5f, {}});
            w.sim.tick();
            if (has_any_event<event::FlaredUp>(w.sim.events())) {
                flared = true;
            }
            if (!w.fire().is_burning(fryer)) {
                break;
            }
        }
        CHECK_FALSE(flared);
        CHECK_FALSE(w.fire().is_burning(fryer));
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

    SUBCASE("cooking oil boil-over fireball vs wet chemical") {
        FireParams p;
        p.agents_enabled = 1.0f;
        FireWorld w(p);
        const ObjectId fryer = w.spawn(ObjectKind::Object, "fryer.e4p", {0, 0, 0});
        const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {100, 0, 0}); // 1.6 m away
        w.sim.execute(cmd::Ignite{fryer, {}, 0});
        w.sim.execute(cmd::Extinguish{fryer, {}, Agent::WaterSpray, 5.0f, ff});
        w.sim.tick();
        CHECK(has_any_event<event::FlaredUp>(w.sim.events()));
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

    SUBCASE("live electrical shocks close water user and stays out after isolation") {
        FireParams p;
        p.agents_enabled = 1.0f;
        p.reignite_delay = 2.0f;
        FireWorld w(p);
        const ObjectId elec = w.spawn(ObjectKind::Object, "elec.e4p", {0, 0, 0});
        const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {300, 0, 0}); // 4.8 m < 10 m
        w.sim.execute(cmd::Ignite{elec, {}, 0});
        CHECK(w.fire().is_live(elec));
        w.sim.execute(cmd::Extinguish{elec, {}, Agent::WaterJet, 5.0f, ff});
        w.sim.tick();
        CHECK(w.fire().life(ff) == 0.0f);
        CHECK(has_event<event::Injured>(w.sim.events(), [&](const auto& e) {
            return e.object == ff && e.cause == InjuryCause::Shock;
        }));

        // CO2 indoors puts flame out, re-ignites while live, stays out once Live=0 and cooled.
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
        for (int i = 0; i < 120; ++i) {
            w.sim.execute(cmd::Extinguish{elec, {}, Agent::WaterSpray, 2.0f, masked_ff});
            w.sim.tick();
        }
        w.run(4.0f);
        CHECK_FALSE(w.fire().is_burning(elec));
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

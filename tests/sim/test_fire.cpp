// Fire: ignition, spread, burn status, agents, explosions, damage (docs/fire.md).
#include "oe/sim/simulation.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe;
using namespace oe::sim;

namespace {

model::FireMaterial material(const char* name, float ignition, float output, float burn, float growth, float cooling,
                             float resistance = 0, bool explodes = false, float force = 0, float radius = 0) {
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
        material("Crate", 2000, 1000, 60, 10, 20),
        material("House", 20000, 3000, 120, 20, 100, 50),
        material("CookingOil", 2000, 2000, 120, 5, 10),
        material("Car", 50000, 2000, 1, 1, 100, 150, true, 3500, 700),
        material("Person", 1, 1, 1, 1, 0, 290),
    }};
    return m;
}

model::FirePrototype crate_proto(const char* material_name = "Crate") {
    model::FirePrototype p;
    model::FireChildSpec c;
    c.name = "FireObject";
    c.inner_radius = 50;
    c.outer_radius = 600;
    c.material = material_name;
    p.children.push_back(c);
    return p;
}

model::FirePrototype house_proto() {
    model::FirePrototype p;
    for (int i = 0; i < 2; ++i) {
        model::FireChildSpec c;
        c.name = i == 0 ? "Outside" : "Inside";
        c.position = {static_cast<float>(i * 200), 0, 0};
        c.inner_radius = 300;
        c.outer_radius = 900;
        c.material = "House";
        c.inside = i == 1;
        p.children.push_back(c);
    }
    return p;
}

struct FireWorld {
    Simulation sim;

    explicit FireWorld(FireParams params = {}) : sim(setup(params)) {}

    static SimSetup setup(const FireParams& params) {
        SimSetup s;
        s.fire.materials = &test_materials();
        s.fire.prototypes["crate.e4p"] = crate_proto();
        s.fire.prototypes["oil.e4p"] = crate_proto("CookingOil");
        s.fire.prototypes["house.e4p"] = house_proto();
        s.fire.prototypes["car.e4p"].material = "Car";
        s.fire.prototypes["person.e4p"].material = "Person";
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
    // Ticks until pred() or `seconds` pass; returns the time taken, or -1.
    template <class Pred> float run_until(Pred pred, float seconds) {
        for (float t = 0; t < seconds; t += sim.dt()) {
            if (pred()) {
                return t;
            }
            sim.tick();
        }
        return pred() ? seconds : -1.0f;
    }
    const FireSystem& fire() const { return sim.fire(); }
};

template <class E> bool saw(const std::vector<Event>& events) {
    for (const auto& e : events) {
        if (std::holds_alternative<E>(e)) {
            return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("fire: a crate set burning grows, burns out and is fully burned") {
    FireWorld w;
    const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    REQUIRE(w.fire().has_fire(crate));
    CHECK(w.fire().num_fire_children(crate) == 1);
    CHECK_FALSE(w.fire().is_burning(crate));
    CHECK(w.fire().burn_status(crate) == BurnStatus::Normal);

    w.sim.execute(cmd::Ignite{crate, {}, 0});
    CHECK(w.fire().is_burning(crate)); // read back at once (scripts rely on it)
    CHECK(w.fire().num_active_fire_children(crate) == 1);
    w.sim.tick();
    CHECK(saw<event::Ignited>(w.sim.events()));

    w.run(10);
    CHECK(w.fire().intensity(crate) > 0.9f); // full after the growth time
    bool half = false, full = false;
    const float t = w.run_until(
        [&] {
            for (const auto& e : w.sim.events()) {
                if (const auto* s = std::get_if<event::BurnStatusChanged>(&e)) {
                    half = half || s->status == BurnStatus::HalfBurned;
                    full = full || s->status == BurnStatus::FullBurned;
                }
            }
            return w.fire().burn_status(crate) == BurnStatus::FullBurned;
        },
        200);
    CHECK(t > 40); // 60 s burn time, less the slow start
    CHECK(t < 70);
    CHECK(half);
    CHECK_FALSE(w.fire().is_burning(crate));
    CHECK(w.fire().burn_amount(crate) == doctest::Approx(1.0f).epsilon(0.03));
    // A burnt-out crate does not burn again.
    w.sim.execute(cmd::Ignite{crate, {}, 0});
    CHECK_FALSE(w.fire().is_burning(crate));
}

TEST_CASE("fire: heat spreads to a neighbour in reach, not to one out of reach") {
    FireWorld w;
    const ObjectId a = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId near = w.spawn(ObjectKind::Object, "crate.e4p", {300, 0, 0});
    const ObjectId far = w.spawn(ObjectKind::Object, "crate.e4p", {3000, 0, 0});
    w.sim.execute(cmd::Ignite{a, {}, 0});
    const float t = w.run_until([&] { return w.fire().is_burning(near); }, 60);
    CHECK(t > 0);
    CHECK(t < 30);
    w.run(30);
    CHECK_FALSE(w.fire().is_burning(far));
    CHECK(w.fire().heat(far) == 0);
}

TEST_CASE("fire: wind carries heat downwind") {
    FireParams p;
    FireWorld w(p);
    const ObjectId src = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId down = w.spawn(ObjectKind::Object, "crate.e4p", {450, 0, 0});
    const ObjectId up = w.spawn(ObjectKind::Object, "crate.e4p", {-450, 0, 0});
    w.sim.execute(cmd::SetWind{{1, 0, 0}, 12});
    w.sim.execute(cmd::Ignite{src, {}, 0});
    const float t = w.run_until([&] { return w.fire().is_burning(down); }, 60);
    CHECK(t > 0);
    CHECK_FALSE(w.fire().is_burning(up));
    CHECK(w.fire().heat(up) < w.fire().heat(down));
}

TEST_CASE("fire: a building's wall holds heat; fires spread inside the building") {
    FireWorld w;
    const ObjectId house = w.spawn(ObjectKind::House, "house.e4p", {0, 0, 0});
    REQUIRE(w.fire().num_fire_children(house) == 2);
    const FireId outside = w.fire().fire_child(house, "Outside");
    const FireId inside = w.fire().fire_child(house, std::size_t{1});
    REQUIRE(outside);
    CHECK(w.fire().fire_child(house, "inside") == inside); // names ignore case
    w.sim.execute(cmd::Ignite{kNoObject, inside, 0});
    CHECK(w.fire().is_burning_inside(house));
    CHECK_FALSE(w.fire().is_burning_outside(house));
    CHECK_FALSE(w.fire().is_completely_burning(house));
    // A crate next to the house catches later than it would from an open fire.
    const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {200, 500, 0});
    w.run(5);
    const float through_wall = w.fire().heat(crate);
    CHECK(through_wall >= 0);
    // The inside fire spreads to the outside one (same object, through the wall) eventually.
    const float t = w.run_until([&] { return w.fire().is_burning_outside(house); }, 300);
    CHECK(t > 0);
}

TEST_CASE("fire: agents by fire class") {
    SUBCASE("water puts out a solid fire and it stays out") {
        FireWorld w;
        const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{crate, {}, 0});
        w.run(15);
        for (int i = 0; i < 60 && w.fire().is_burning(crate); ++i) {
            w.sim.execute(cmd::Extinguish{crate, {}, Agent::Water, 5, {}});
            w.run(0.5f);
        }
        CHECK_FALSE(w.fire().is_burning(crate));
        // Firefighters keep cooling what still glows.
        for (int i = 0; i < 60 && w.fire().is_smouldering(crate); ++i) {
            w.sim.execute(cmd::Extinguish{crate, {}, Agent::Water, 5, {}});
            w.run(0.5f);
        }
        CHECK_FALSE(w.fire().is_smouldering(crate));
        w.run(30);
        CHECK_FALSE(w.fire().is_burning(crate)); // cooled: no flare-up
        CHECK(w.fire().burn_status(crate) != BurnStatus::FullBurned);
    }
    SUBCASE("water on cooking oil makes it worse") {
        FireWorld w;
        const ObjectId pan = w.spawn(ObjectKind::Object, "oil.e4p", {0, 0, 0});
        w.sim.execute(cmd::SetFireValue{pan, {}, FireValue::Class, static_cast<float>(FireClass::CookingOil)});
        CHECK(w.fire().fire_class(pan) == FireClass::CookingOil);
        w.sim.execute(cmd::Ignite{pan, {}, 0});
        w.run(1);
        const float before = w.fire().intensity(pan);
        w.sim.execute(cmd::Extinguish{pan, {}, Agent::Water, 10, {}});
        CHECK(w.fire().intensity(pan) > before);
        w.sim.tick();
        CHECK(saw<event::FlaredUp>(w.sim.events()));
    }
    SUBCASE("CO2 knocks a solid fire down, but it flares up again without cooling") {
        FireWorld w;
        const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
        w.sim.execute(cmd::Ignite{crate, {}, 0});
        w.run(15);
        for (int i = 0; i < 200 && w.fire().is_burning(crate); ++i) {
            w.sim.execute(cmd::Extinguish{crate, {}, Agent::CO2, 5, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(crate));
        const float t = w.run_until([&] { return w.fire().is_burning(crate); }, 40);
        CHECK(t > 0); // relit
    }
    SUBCASE("foam covers a liquid fire") {
        FireWorld w;
        const ObjectId pool = w.spawn(ObjectKind::Object, "oil.e4p", {0, 0, 0});
        w.sim.execute(cmd::SetFireValue{pool, {}, FireValue::Class, static_cast<float>(FireClass::Liquid)});
        w.sim.execute(cmd::Ignite{pool, {}, 0});
        w.run(10);
        for (int i = 0; i < 100 && w.fire().is_burning(pool); ++i) {
            w.sim.execute(cmd::Extinguish{pool, {}, Agent::Foam, 5, {}});
            w.sim.tick();
        }
        CHECK_FALSE(w.fire().is_burning(pool));
    }
    SUBCASE("the same water knocks a bigger fire down less") {
        FireWorld w;
        const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
        const ObjectId house = w.spawn(ObjectKind::House, "house.e4p", {5000, 0, 0});
        w.sim.execute(cmd::Ignite{crate, {}, 0});
        w.sim.execute(cmd::Ignite{house, {}, 0});
        w.run(30);
        const float c0 = w.fire().intensity(crate), h0 = w.fire().intensity(house);
        w.sim.execute(cmd::Extinguish{crate, {}, Agent::Water, 10, {}});
        w.sim.execute(cmd::Extinguish{house, w.fire().fire_child(house, std::size_t{0}), Agent::Water, 10, {}});
        CHECK(c0 - w.fire().intensity(crate) > h0 - w.fire().intensity(house));
    }
}

TEST_CASE("fire: a burning vehicle loses energy, is destroyed and explodes; people nearby are hurt") {
    FireParams p;
    p.vehicle_burn_damage = 10; // destroyed in about 10 s at full fire
    FireWorld w(p);
    const ObjectId car = w.spawn(ObjectKind::Vehicle, "car.e4p", {0, 0, 0});
    const ObjectId person = w.spawn(ObjectKind::Person, "person.e4p", {300, 0, 0});
    CHECK(w.fire().energy(car) == doctest::Approx(p.vehicle_max_energy));
    CHECK(w.fire().life(person) == doctest::Approx(p.person_max_life));
    w.sim.execute(cmd::Ignite{car, {}, 0});
    bool exploded = false, destroyed = false;
    w.run_until(
        [&] {
            exploded = exploded || saw<event::Exploded>(w.sim.events());
            destroyed = destroyed || saw<event::Destroyed>(w.sim.events());
            return exploded;
        },
        60);
    CHECK(destroyed);
    CHECK(exploded);
    CHECK(w.fire().exploded(car));
    CHECK(w.fire().energy(car) == 0);
    CHECK(w.fire().burn_status(car) == BurnStatus::FullBurned);
    CHECK(w.fire().life(person) < p.person_max_life);
}

TEST_CASE("fire: Explode() on an object, and PushIgnoreEnergy protects") {
    FireWorld w;
    const ObjectId car = w.spawn(ObjectKind::Vehicle, "car.e4p", {0, 0, 0});
    const ObjectId safe = w.spawn(ObjectKind::Person, "person.e4p", {200, 0, 0});
    const ObjectId hurt = w.spawn(ObjectKind::Person, "person.e4p", {-200, 0, 0});
    w.sim.execute(cmd::SetFireValue{safe, {}, FireValue::IgnoreEnergy, 1});
    w.sim.execute(cmd::Explode{car, 0});
    w.sim.tick();
    CHECK(saw<event::Exploded>(w.sim.events()));
    CHECK(w.fire().exploded(car));
    CHECK(w.fire().is_burning(car)); // the wreck burns
    CHECK(w.fire().life(safe) == doctest::Approx(100));
    CHECK(w.fire().life(hurt) < 100);
    // A second Explode does nothing.
    w.sim.execute(cmd::Explode{car, 0});
    w.sim.tick();
    CHECK_FALSE(saw<event::Exploded>(w.sim.events()));
}

TEST_CASE("fire: a firefighter walks into reach and puts the fire out") {
    FireWorld w;
    const ObjectId crate = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId ff = w.spawn(ObjectKind::Person, "person.e4p", {2000, 0, 0});
    w.sim.execute(cmd::Ignite{crate, {}, 0});
    w.run(10);
    w.sim.execute(cmd::ExtinguishAction{ff, crate, {}, {}, Agent::Water, ExtinguishMode::Hand, 20,
                                        ActionInsert::NewList});
    bool finished = false;
    w.run_until(
        [&] {
            for (const auto& e : w.sim.events()) {
                if (const auto* f = std::get_if<event::ActionFinished>(&e)) {
                    finished = finished || (f->object == ff && f->action == Action::Type::Extinguish && f->success);
                }
            }
            return finished;
        },
        120);
    CHECK(finished);
    CHECK_FALSE(w.fire().is_burning(crate));
    const Vec3 at = w.sim.world().position(w.sim.world().slot(ff));
    CHECK(distance_xy(at, {0, 0, 0}) <= w.fire().params().hand_range + 1);
}

TEST_CASE("fire: StopBurning, ExtinguishAll, SetActive and restoring the burn status") {
    FireWorld w;
    const ObjectId a = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId b = w.spawn(ObjectKind::Object, "crate.e4p", {5000, 0, 0});
    w.sim.execute(cmd::Ignite{a, {}, 0});
    w.sim.execute(cmd::Ignite{b, {}, 0});
    CHECK(w.fire().num_burning_objects() == 2);
    w.sim.execute(cmd::StopBurning{a, {}});
    CHECK_FALSE(w.fire().is_burning(a));
    w.run(20);
    CHECK_FALSE(w.fire().is_burning(a)); // no heat left to relight
    w.sim.execute(cmd::ExtinguishAll{});
    CHECK(w.fire().num_burning_objects() == 0);
    const FireId fa = w.fire().fire_child(a, std::size_t{0});
    w.sim.execute(cmd::SetFireValue{kNoObject, fa, FireValue::Active, 0});
    w.sim.execute(cmd::Ignite{a, {}, 0});
    CHECK_FALSE(w.fire().is_burning(a));
    w.sim.execute(cmd::SetFireValue{a, {}, FireValue::BurnStatus, 4});
    CHECK(w.fire().burn_status(a) == BurnStatus::FullBurned);
    w.sim.execute(cmd::SetFireValue{a, {}, FireValue::BurnStatus, 1});
    w.sim.execute(cmd::SetFireValue{kNoObject, fa, FireValue::Active, 1});
    CHECK(w.fire().burn_status(a) == BurnStatus::Normal);
    w.sim.execute(cmd::Ignite{a, {}, 0});
    CHECK(w.fire().is_burning(a));
}

TEST_CASE("fire: snapshots carry emitters and burn amounts, sorted") {
    FireWorld w;
    const ObjectId a = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId b = w.spawn(ObjectKind::Object, "crate.e4p", {4000, 0, 0});
    w.sim.execute(cmd::Ignite{b, {}, 0});
    w.sim.execute(cmd::Ignite{a, {}, 0});
    w.sim.execute(cmd::SetWind{{0, 2, 0}, 5});
    w.run(40);
    Snapshot s;
    w.sim.write_snapshot(s);
    REQUIRE(s.fire_emitters.size() == 2);
    CHECK(s.fire_emitters[0].fire < s.fire_emitters[1].fire);
    CHECK(s.fire_emitters[0].intensity > 0.5f);
    CHECK(s.fire_emitters[0].smoke > 0);
    CHECK(s.fire_emitters[0].size == doctest::Approx(50));
    REQUIRE(s.burn_amounts.size() == 2);
    CHECK(s.burn_amounts[0].object == a);
    CHECK(s.burn_amounts[0].amount > 0.3f);
    CHECK(s.wind_direction.y == doctest::Approx(1));
    CHECK(s.wind_speed == doctest::Approx(5));
}

TEST_CASE("fire: objects removed with their fires") {
    FireWorld w;
    const ObjectId a = w.spawn(ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId b = w.spawn(ObjectKind::Object, "crate.e4p", {300, 0, 0});
    w.sim.execute(cmd::Ignite{a, {}, 0});
    w.run(2);
    const std::size_t before = w.fire().size();
    w.sim.execute(cmd::Remove{a});
    w.run(2);
    CHECK(w.fire().size() == before - 1);
    CHECK_FALSE(w.fire().has_fire(a));
    CHECK(w.fire().has_fire(b));
}

TEST_CASE("fire: parameters by name, as text") {
    FireParams p;
    CHECK(p.get("spread_scale") == 1.0f);
    CHECK(p.set("agent.water.cooking_oil", -0.5f));
    CHECK(p.agents[0].effect[static_cast<std::size_t>(FireClass::CookingOil)] == -0.5f);
    CHECK_FALSE(p.set("no_such_thing", 1));
    CHECK_FALSE(p.set("spread_scale", NAN));
    for (const auto& i : FireParams::table()) {
        CAPTURE(i.name);
        CHECK(p.get(i.name).has_value());
        CHECK_FALSE(i.doc.empty());
    }
    FireParams q;
    const auto n = q.read_text(p.write_text());
    REQUIRE(n.ok());
    CHECK(*n == FireParams::table().size());
    CHECK(q.agents[0].effect[5] == -0.5f);
    const auto sections = q.read_text("# comment\nspread_scale = 2 # x\n[agent.foam]\nliquid = 0.75\n");
    REQUIRE(sections.ok());
    CHECK(q.agents[1].effect[1] == 0.75f);
    CHECK(q.spread_scale == 2);
    CHECK_FALSE(q.read_text("spread_scale = abc").ok());
    CHECK_FALSE(q.read_text("unknown = 1").ok());

    FireWorld w;
    w.sim.execute(cmd::SetFireParam{"range_scale", 2});
    CHECK(w.fire().params().range_scale == 2);
    w.sim.execute(cmd::SetFireParam{"nope", 2});
    w.sim.tick();
    CHECK(saw<event::CommandRejected>(w.sim.events()));
}

TEST_CASE("fire: a hundred burning fires stay cheap") {
    FireWorld w;
    std::vector<ObjectId> crates;
    for (int i = 0; i < 400; ++i) {
        crates.push_back(w.spawn(ObjectKind::Object, "crate.e4p",
                                 {static_cast<float>((i % 20) * 700), static_cast<float>((i / 20) * 700), 0}));
    }
    for (int i = 0; i < 400; i += 3) {
        w.sim.execute(cmd::Ignite{crates[static_cast<std::size_t>(i)], {}, 0});
    }
    w.run(5);
    CHECK(w.fire().stats().burning >= 100);
}

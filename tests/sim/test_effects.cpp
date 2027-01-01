// Effects scripts place (effects.cpp, docs/sim.md "Script effects"): how long they last, what
// ends them, the limit and what is refused.
#include "oe/sim/simulation.hpp"
#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <limits>
#include <variant>

using namespace oe;
using namespace oe::sim;

namespace {

constexpr auto kSmoke = static_cast<std::uint8_t>(model::PlacedKind::Smoke);
constexpr auto kLight = static_cast<std::uint8_t>(model::PlacedKind::Light);

cmd::PlaceEffect smoke(ObjectId object = {}, float seconds = 0) {
    cmd::PlaceEffect c;
    c.kind = kSmoke;
    c.object = object;
    c.position = {10, 0, 5};
    c.seconds = seconds;
    return c;
}

struct Yard {
    Simulation sim{SimSetup{}};
    ObjectId car;
    Yard() {
        car = sim.world().next_id();
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "", {100, 200, 0}, 0, kNoPlayer});
        sim.tick();
    }
    std::size_t drawn() const {
        Snapshot snapshot;
        sim.write_snapshot(snapshot);
        return snapshot.effects.size();
    }
};

} // namespace

TEST_CASE("map particle switches match a prefix or both ends of a template name") {
    auto map = test::flat_map();
    for (const char* name : {"Cloud2", "Event_1_FX", "event_1", "other_fx", "event_1_fx_more"}) {
        auto& object = map.objects.emplace_back();
        object.id = static_cast<std::uint32_t>(map.objects.size());
        object.name = name;
    }
    SimSetup setup;
    setup.compat.lists["quiet_particles"] = {"cloud", "event_*_fx"};
    Simulation sim(map, setup);
    CHECK_FALSE(sim.particles_on(ObjectId{1}));
    CHECK_FALSE(sim.particles_on(ObjectId{2}));
    for (auto id : {3u, 4u, 5u}) CHECK(sim.particles_on(ObjectId{id}));
    sim.execute(cmd::SwitchParticles{ObjectId{2}, true});
    CHECK(sim.particles_on(ObjectId{2}));
}

TEST_CASE("particle objects run until a script stops them") {
    Yard y;
    const auto switches = [&] {
        Snapshot snapshot;
        y.sim.write_snapshot(snapshot);
        return snapshot.particle_switches;
    };
    CHECK(y.sim.particles_on(y.car));
    CHECK(switches().empty());
    y.sim.execute(cmd::SwitchParticles{y.car, false});
    CHECK_FALSE(y.sim.particles_on(y.car));
    REQUIRE(switches().size() == 1);
    CHECK_FALSE(switches()[0].on);
    y.sim.execute(cmd::SwitchParticles{y.car, true});
    CHECK(y.sim.particles_on(y.car));
    y.sim.execute(cmd::Remove{y.car});
    y.sim.tick();
    CHECK(switches().empty());
}

TEST_CASE("script effects: an unused simulation has none, a timed one ends by itself") {
    Yard y;
    CHECK(y.drawn() == 0);
    y.sim.execute(smoke({}, 0.5f));
    const std::uint32_t timed = y.sim.last_effect();
    y.sim.execute(smoke());
    const std::uint32_t lasting = y.sim.last_effect();
    REQUIRE(y.sim.effect(timed));
    CHECK(y.drawn() == 2);
    for (int i = 0; i < static_cast<int>(1.0f / y.sim.dt()); ++i) {
        y.sim.tick();
    }
    CHECK_FALSE(y.sim.effect(timed));
    CHECK(y.sim.effect(lasting));
    CHECK(y.drawn() == 1);
    y.sim.execute(cmd::StopEffect{lasting, {}});
    CHECK(y.drawn() == 0);
}

TEST_CASE("script effects: an attached one follows, hides and goes with its object") {
    Yard y;
    y.sim.execute(smoke(y.car));
    const std::uint32_t id = y.sim.last_effect();
    REQUIRE(y.sim.effect(id));
    const Vec3 at = y.sim.effect_position(*y.sim.effect(id));
    CHECK(at.x == doctest::Approx(110));
    CHECK(at.y == doctest::Approx(200));
    y.sim.execute(cmd::SetHidden{y.car, true});
    CHECK(y.drawn() == 0);
    CHECK(y.sim.effect(id));
    y.sim.execute(cmd::SetHidden{y.car, false});
    CHECK(y.drawn() == 1);
    y.sim.execute(cmd::Remove{y.car});
    y.sim.tick();
    CHECK_FALSE(y.sim.effect(id));
    CHECK(y.drawn() == 0);
}

TEST_CASE("script effects: changes, the limit and refusals") {
    Yard y;
    y.sim.execute(smoke(y.car));
    const std::uint32_t id = y.sim.last_effect();
    y.sim.execute(cmd::ChangeEffect{id, 0, {1, 2, 3}});
    REQUIRE(y.sim.effect(id));
    CHECK_FALSE(y.sim.effect(id)->object);
    y.sim.execute(cmd::ChangeEffect{id, 1, {0.25f, 0, 0}});
    CHECK(y.sim.effect(id)->strength == doctest::Approx(0.25f));
    y.sim.execute(cmd::ChangeEffect{id, 2, {0.1f, 0.5f, 1}});
    CHECK(y.sim.effect(id)->tinted);
    CHECK(y.sim.effect(id)->color.y == doctest::Approx(0.5f));
    y.sim.execute(cmd::ChangeEffect{id, 1, {2, 0, 0}});
    CHECK(y.sim.effect(id)->strength == doctest::Approx(0.25f));

    const std::uint32_t before = y.sim.last_effect();
    cmd::PlaceEffect bad = smoke();
    bad.position.x = std::numeric_limits<float>::quiet_NaN();
    y.sim.execute(bad);
    bad = smoke();
    bad.kind = 99;
    y.sim.execute(bad);
    bad = smoke(ObjectId{9999});
    y.sim.execute(bad);
    bad = smoke();
    bad.kind = kLight;
    bad.color = {2, 0, 0};
    y.sim.execute(bad);
    y.sim.execute(CommandMessage{PlayerId{1}, smoke()});
    CHECK(y.sim.last_effect() == before);
    CHECK(y.drawn() == 1);

    for (std::size_t i = 0; i < kMaxEffects + 5; ++i) {
        y.sim.execute(smoke());
    }
    CHECK(y.drawn() == kMaxEffects);
}

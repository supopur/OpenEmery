// Weather: blending values, wetness and snow of the ground, wind for the fire model, and rain slowing
// outdoor fires only (oe/sim/weather.hpp, docs/sim.md "Weather", docs/fire.md "Rain").
#include "oe/sim/simulation.hpp"
#include "oe/sim/weather.hpp"
#include "sim_test_maps.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>

using namespace oe;
using namespace oe::sim;

namespace {

constexpr float kTick = 0.05f; // 20 ticks a second

void run(Simulation& sim, float seconds) {
    const int ticks = static_cast<int>(std::lround(seconds / sim.dt()));
    for (int i = 0; i < ticks; ++i) {
        sim.tick();
    }
}

// A weather alone over 4000 x 4000 units: 8 x 8 cells.
struct Alone {
    Weather weather;
    Alone() { weather.init(WeatherParams{}, 0, 0, 4000, 4000, {}, kTick); }
    void run(float seconds) {
        const int ticks = static_cast<int>(std::lround(seconds / kTick));
        for (int i = 0; i < ticks; ++i) {
            weather.update(kTick);
        }
    }
    void set(std::uint8_t channels, WeatherValues v, float seconds = 0) { weather.set_target(channels, v, seconds); }
};

WeatherValues rain_of(float rain) {
    WeatherValues v;
    v.rain = rain;
    return v;
}
WeatherValues snow_of(float snow) {
    WeatherValues v;
    v.snow = snow;
    return v;
}

std::size_t rejections(Simulation& sim) {
    sim.tick();
    return static_cast<std::size_t>(
        std::count_if(sim.events().begin(), sim.events().end(),
                      [](const Event& e) { return std::holds_alternative<event::CommandRejected>(e); }));
}

// --- Fire --------------------------------------------------------------------------

model::FireMaterial material(const char* name, float ignition, float output, float burn, float growth, float cooling,
                             float resistance = 0.0f) {
    model::FireMaterial m;
    m.name = name;
    m.ignition_heat = ignition;
    m.heat_output = output;
    m.burn_time = burn;
    m.growth_time = growth;
    m.cooling = cooling;
    m.heat_resistance = resistance;
    return m;
}

const model::FireMaterials& materials() {
    static const model::FireMaterials m{{
        material("WoodCrate", 2000, 1000, 60, 10, 20),
        material("HouseInterior", 2000, 3000, 120, 20, 100, 50),
        material("HouseSmall", 20000, 3000, 120, 20, 100, 50),
        material("HouseVerySmall", 10000, 2000, 100, 15, 100, 30),
    }};
    return m;
}

model::FireChildSpec child(const char* name, const char* material_name, float inner, float outer, bool inside,
                           Vec3 at = {}) {
    model::FireChildSpec c;
    c.name = name;
    c.position = at;
    c.inner_radius = inner;
    c.outer_radius = outer;
    c.material = material_name;
    c.inside = inside;
    return c;
}

SimSetup fire_setup() {
    SimSetup s;
    s.fire.materials = &materials();
    s.fire.prototypes["crate.e4p"].children.push_back(child("FireObject", "WoodCrate", 60, 600, false));
    s.fire.prototypes["smallhouse.e4p"].children.push_back(child("FireObject", "HouseVerySmall", 196, 350, false));
    // A room inside and the roof and walls outside (what a burning house is made of).
    s.fire.prototypes["openhouse.e4p"].children.push_back(child("Inside", "HouseInterior", 150, 300, true));
    s.fire.prototypes["openhouse.e4p"].children.push_back(child("Outside", "HouseSmall", 340, 600, false, {170, 0, 0}));
    s.fire.params.burn_ignites_all = 0.0f; // Ignite sets the first child burning only
    return s;
}

ObjectId spawn(Simulation& sim, ObjectKind kind, const char* proto, Vec3 at) {
    const ObjectId id = sim.world().next_id();
    sim.execute(cmd::Spawn{kind, proto, "", at, 0, kNoPlayer});
    return id;
}

} // namespace

TEST_CASE("weather: a new world is clear and has a grid over the standard map") {
    Simulation sim(SimSetup{});
    const Weather& w = sim.current_weather();
    CHECK(w.now() == WeatherValues{});
    CHECK(w.target() == WeatherValues{});
    CHECK(w.width() == 66); // 32768 units in cells of 500
    CHECK(w.height() == 66);
    CHECK_FALSE(w.wet_possible());
    Snapshot snap;
    sim.write_snapshot(snap);
    REQUIRE(snap.weather_grids);
    CHECK(snap.weather_grids->width == 66);
    CHECK(snap.weather_grids->wet.size() == 66u * 66u);
    CHECK(snap.weather_grids->wetness_at(0, 0) == 0.0f);
}

TEST_CASE("weather: a map starts with its environment, a legacy map clear") {
    model::Map map = test::flat_map(); // 4096 units: 9 cells
    map.environment.rain = 0.6f;
    map.environment.snow = 0.25f;
    map.environment.storm_intensity = 0.9f;
    Simulation sim(map, SimSetup{});
    const WeatherValues& now = sim.current_weather().now();
    CHECK(now.rain == doctest::Approx(0.6f));
    CHECK(now.snow == doctest::Approx(0.25f));
    CHECK(now.storm == doctest::Approx(0.9f));
    CHECK(now.wind_speed() == 0.0f);
    CHECK(sim.current_weather().width() == 9);
    CHECK(sim.current_weather().height() == 9);

    Simulation clear(test::flat_map(), SimSetup{}); // what a map read from .e4m has
    CHECK(clear.current_weather().now() == WeatherValues{});
}

TEST_CASE("weather: values blend to their targets, channels apart") {
    Simulation sim(SimSetup{});
    WeatherValues v;
    v.rain = 0.8f;
    v.wind_x = 3;
    v.wind_y = 4;
    sim.execute(cmd::SetWeatherTarget{kWeatherRain | kWeatherWind, v, 10.0f});
    CHECK(sim.current_weather().target().rain == doctest::Approx(0.8f));
    CHECK(sim.current_weather().now().rain == 0.0f);
    run(sim, 5.0f);
    CHECK(sim.current_weather().now().rain == doctest::Approx(0.4f).epsilon(0.02));
    CHECK(sim.current_weather().now().wind_speed() == doctest::Approx(2.5f).epsilon(0.02));
    run(sim, 6.0f);
    CHECK(sim.current_weather().now().rain == doctest::Approx(0.8f));
    CHECK(sim.current_weather().now().wind_speed() == doctest::Approx(5.0f));
    CHECK(sim.current_weather().now().snow == 0.0f); // not asked
    CHECK(sim.current_weather().now().storm == 0.0f);

    // The channels that are not named go on as they are, and 0 seconds is at once.
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(1.0f), 0.0f});
    CHECK(sim.current_weather().now().snow == 1.0f);
    CHECK(sim.current_weather().now().rain == doctest::Approx(0.8f));
}

TEST_CASE("weather: the wind is the fire model's wind") {
    Simulation sim(SimSetup{});
    WeatherValues v;
    v.wind_x = 3;
    v.wind_y = 4;
    sim.execute(cmd::SetWeatherTarget{kWeatherWind, v, 0.0f});
    CHECK(sim.fire().wind_speed() == doctest::Approx(5.0f));
    CHECK(sim.fire().wind_direction().x == doctest::Approx(0.6f));
    CHECK(sim.fire().wind_direction().y == doctest::Approx(0.8f));

    // The fire's own command moves the weather's wind, so there is one wind.
    sim.execute(cmd::SetWind{{0, 2, 0}, 7.0f});
    CHECK(sim.current_weather().now().wind_x == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(sim.current_weather().now().wind_y == doctest::Approx(7.0f));
    CHECK(sim.fire().wind_speed() == doctest::Approx(7.0f));
    Snapshot snap;
    sim.write_snapshot(snap);
    CHECK(snap.wind_speed == doctest::Approx(7.0f));
    CHECK(snap.weather_now.wind_y == doctest::Approx(7.0f));

    // While it blends, the fire sees the wind of the moment.
    sim.execute(cmd::SetWeatherTarget{kWeatherWind, WeatherValues{}, 4.0f});
    run(sim, 2.0f);
    CHECK(sim.fire().wind_speed() == doctest::Approx(3.5f).epsilon(0.03));
}

TEST_CASE("weather: only the game sets it, and only numbers") {
    Simulation sim(SimSetup{});
    sim.submit(CommandMessage{PlayerId{1}, cmd::SetWeatherTarget{kWeatherRain, rain_of(1.0f), 0.0f}});
    CHECK(rejections(sim) == 1);
    CHECK(sim.current_weather().now().rain == 0.0f);

    sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(std::numeric_limits<float>::quiet_NaN()), 0.0f});
    CHECK(rejections(sim) == 1);
    CHECK(sim.current_weather().now().rain == 0.0f);

    // Out of range values are brought into range.
    WeatherValues big;
    big.rain = 5;
    big.snow = -2;
    big.wind_x = 1000;
    sim.execute(cmd::SetWeatherTarget{kWeatherAll, big, 0.0f});
    CHECK(sim.current_weather().now().rain == 1.0f);
    CHECK(sim.current_weather().now().snow == 0.0f);
    CHECK(sim.current_weather().now().wind_speed() == doctest::Approx(kMaxWindSpeed));
}

TEST_CASE("weather: rain wets the ground over minutes and it dries slowly") {
    Alone a;
    Weather& w = a.weather;
    a.set(kWeatherRain, rain_of(1.0f));
    a.run(60);
    CHECK(w.wetness_at(100, 100) == doctest::Approx(0.5f).epsilon(0.03)); // 120 s for dry to soaked
    a.run(70);
    CHECK(w.wetness_at(100, 100) == 1.0f);
    CHECK(w.wetness_at(3900, 3900) == 1.0f); // everywhere
    REQUIRE(w.view());
    CHECK(w.view()->wetness_at(100, 100) == doctest::Approx(1.0f).epsilon(0.01));

    a.set(kWeatherRain, rain_of(0.0f));
    a.run(450);
    CHECK(w.wetness_at(100, 100) == doctest::Approx(0.5f).epsilon(0.03)); // 900 s for soaked to dry
    CHECK(w.wet_possible());
    a.run(500);
    CHECK(w.wetness_at(100, 100) == 0.0f);
    a.run(10);
    CHECK_FALSE(w.wet_possible());
}

TEST_CASE("weather: light rain leaves the ground damp, not soaked") {
    Alone a;
    a.set(kWeatherRain, rain_of(0.2f));
    a.run(1500);
    CHECK(a.weather.wetness_at(100, 100) == doctest::Approx(0.7f)); // rain_wet_base + rain
}

TEST_CASE("weather: snow builds up under snowfall and melts slowly once it stops") {
    Alone a;
    Weather& w = a.weather;
    a.set(kWeatherSnow, snow_of(1.0f));
    a.run(150);
    CHECK(w.snow_at(100, 100) == doctest::Approx(0.5f).epsilon(0.03)); // 300 s to cover
    a.run(160);
    CHECK(w.snow_at(100, 100) == 1.0f);

    // A light fall keeps it; nothing falling melts it away in 1200 s.
    a.set(kWeatherSnow, snow_of(0.3f));
    a.run(600);
    CHECK(w.snow_at(100, 100) == 1.0f);
    a.set(kWeatherSnow, snow_of(0.0f));
    a.run(600);
    CHECK(w.snow_at(100, 100) == doctest::Approx(0.5f).epsilon(0.03));

    // Rain melts it much faster.
    a.set(kWeatherRain, rain_of(1.0f));
    a.run(100);
    CHECK(w.snow_at(100, 100) == 0.0f);
}

TEST_CASE("weather: water from a hose wets the ground where it lands") {
    Alone a;
    Weather& w = a.weather;
    w.wet_area(1750, 1750, 200, 300.0f); // one cell, one cell's worth
    CHECK(w.wetness_at(1750, 1750) == 1.0f);
    CHECK(w.wetness_at(100, 100) == 0.0f);
    CHECK(w.wet_possible());

    // A larger splash shares its litres among the cells it touches.
    Alone b;
    b.weather.wet_area(2000, 2000, 600, 150.0f);
    float total = 0;
    for (int cy = 0; cy < 8; ++cy) {
        for (int cx = 0; cx < 8; ++cx) {
            total += b.weather.wetness_at(250.0f + 500.0f * static_cast<float>(cx),
                                          250.0f + 500.0f * static_cast<float>(cy));
        }
    }
    CHECK(total == doctest::Approx(0.5f).epsilon(0.01));

    // It dries like rain water.
    a.run(1000);
    CHECK(w.wetness_at(1750, 1750) == 0.0f);
    a.run(10);
    CHECK_FALSE(w.wet_possible());
}

TEST_CASE("weather: the clients' copy changes only when the ground did, and only now and then") {
    Simulation sim(SimSetup{});
    Snapshot a, b;
    sim.write_snapshot(a);
    run(sim, 3.0f);
    sim.write_snapshot(b);
    CHECK(a.weather_grids == b.weather_grids); // the same object while nothing changes

    sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(1.0f), 0.0f});
    run(sim, 10.0f);
    Snapshot c;
    sim.write_snapshot(c);
    CHECK(c.weather_grids != b.weather_grids);
    CHECK(c.weather_grids->wetness_at(0, 0) > 0.0f);
    CHECK(c.weather_now.rain == 1.0f);
    CHECK(c.weather_target.rain == 1.0f);
    CHECK(c.weather_grids->wetness_at(0, 0) <= sim.current_weather().wetness_at(0, 0) + 0.02f);
}

// --- Fire ---------------------------------------------------------------------------

TEST_CASE("weather: rain slows the growth of a fire outdoors") {
    const auto heat_after = [](float rain) {
        Simulation sim(fire_setup());
        const ObjectId crate = spawn(sim, ObjectKind::Object, "crate.e4p", {0, 0, 0});
        sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(rain), 0.0f});
        sim.execute(cmd::Ignite{crate, {}, 0});
        run(sim, 60.0f);
        REQUIRE(sim.fire().is_burning(crate));
        return sim.fire().heat_release(crate);
    };
    const float dry = heat_after(0.0f), drizzle = heat_after(0.3f), downpour = heat_after(1.0f);
    CHECK(dry > 0.05f);
    CHECK(drizzle < dry);
    CHECK(downpour < drizzle);
    CHECK(downpour < 0.7f * dry);
}

TEST_CASE("weather: rain does not slow a fire in a building's rooms") {
    const auto room_heat = [](float rain) {
        Simulation sim(fire_setup());
        const ObjectId house = spawn(sim, ObjectKind::OpenHouse, "openhouse.e4p", {0, 0, 0});
        sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(rain), 0.0f});
        sim.execute(cmd::Ignite{house, {}, 0}); // the room, not the roof
        run(sim, 60.0f);
        REQUIRE(sim.fire().is_burning_inside(house));
        REQUIRE_FALSE(sim.fire().is_burning_outside(house));
        return sim.fire().heat_release(house);
    };
    const float dry = room_heat(0.0f);
    CHECK(dry > 0.0f);
    CHECK(room_heat(1.0f) == doctest::Approx(dry));
}

TEST_CASE("weather: rain keeps a fire from spreading to what stands in the open") {
    // The pair of the fire tests: 6 m apart, a 5 m/s wind towards the second house makes it ignite.
    const auto next_house_burns = [](float rain) {
        Simulation sim(fire_setup());
        const ObjectId a = spawn(sim, ObjectKind::House, "smallhouse.e4p", {0, 0, 0});
        const ObjectId b = spawn(sim, ObjectKind::House, "smallhouse.e4p", {375, 0, 0});
        sim.execute(cmd::SetWind{{1, 0, 0}, 5.0f});
        sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(rain), 0.0f});
        sim.execute(cmd::Ignite{a, {}, 0});
        sim.execute(cmd::SetFireValue{a, {}, FireValue::HeatRelease, 10.0f});
        run(sim, 300.0f);
        return sim.fire().is_burning(b);
    };
    CHECK(next_house_burns(0.0f));
    CHECK_FALSE(next_house_burns(1.0f));
}

TEST_CASE("weather: the ground is still wet when the rain stops, and the fire model goes on reading it") {
    Simulation sim(fire_setup());
    sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(1.0f), 0.0f});
    run(sim, 150.0f); // soaked
    sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(0.0f), 0.0f});
    run(sim, 5.0f);
    CHECK(sim.current_weather().wetness_at(0, 0) > 0.9f);
    CHECK(sim.current_weather().wet_possible()); // so the fire model keeps reading it
}

TEST_CASE("weather: the rain values are fire parameters") {
    FireParams p;
    CHECK(p.get("rain_spread_slow").value() == doctest::Approx(0.7f));
    CHECK(p.get("rain_growth_slow").value() == doctest::Approx(0.6f));
    CHECK(p.get("rain_direct_share").value() == doctest::Approx(0.8f));
    CHECK(p.set("rain_growth_slow", 0.0f));
    Simulation sim(fire_setup());
    sim.execute(cmd::SetFireParam{"rain_spread_slow", 0.25f});
    CHECK(sim.fire().params().rain_spread_slow == doctest::Approx(0.25f));

    // With no slowing, rain changes nothing.
    SimSetup setup = fire_setup();
    setup.fire.params.rain_growth_slow = 0.0f;
    Simulation a(setup), b(setup);
    const ObjectId ca = spawn(a, ObjectKind::Object, "crate.e4p", {0, 0, 0});
    const ObjectId cb = spawn(b, ObjectKind::Object, "crate.e4p", {0, 0, 0});
    b.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(1.0f), 0.0f});
    a.execute(cmd::Ignite{ca, {}, 0});
    b.execute(cmd::Ignite{cb, {}, 0});
    run(a, 40.0f);
    run(b, 40.0f);
    CHECK(b.fire().heat_release(cb) == doctest::Approx(a.fire().heat_release(ca)));
}

// --- Snow on vehicle roofs -----------------------------------------------------------

namespace {

float roof_snow(Simulation& sim, ObjectId id) {
    Snapshot snap;
    sim.write_snapshot(snap);
    for (const VehicleSnow& v : snap.vehicle_snow) {
        if (v.id == id) {
            return static_cast<float>(v.amount) / 255.0f;
        }
    }
    return 0.0f;
}

ObjectId park(Simulation& sim, const char* name, Vec3 at) {
    sim.submit(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", name, at, 0, kNoPlayer});
    sim.tick();
    return sim.world().find_by_name(name);
}

} // namespace

TEST_CASE("weather: a vehicle that stands still in snow collects it on its roof, after a while") {
    Simulation sim(SimSetup{});
    const ObjectId car = park(sim, "PARKED", {0, 0, 0});
    REQUIRE(car);
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(1.0f), 0.0f});
    run(sim, 10.0f); // not yet "standing for a while"
    CHECK(roof_snow(sim, car) == 0.0f);
    run(sim, 60.0f);
    const float after_70 = roof_snow(sim, car);
    CHECK(after_70 > 0.1f);
    run(sim, 120.0f);
    CHECK(roof_snow(sim, car) > after_70);
    run(sim, 200.0f);
    CHECK(roof_snow(sim, car) == doctest::Approx(1.0f).epsilon(0.01)); // a full roof, and no more
}

TEST_CASE("weather: lighter snowfall builds the roof more slowly, and a dry day builds none") {
    const auto after = [](float snow) {
        Simulation sim(SimSetup{});
        const ObjectId car = park(sim, "PARKED", {0, 0, 0});
        sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(snow), 0.0f});
        run(sim, 80.0f);
        return roof_snow(sim, car);
    };
    const float heavy = after(1.0f), light = after(0.4f);
    CHECK(heavy > light);
    CHECK(light > 0.0f);
    CHECK(after(0.0f) == 0.0f);
    CHECK(after(0.03f) == 0.0f); // below the snowfall that lays anything (snow_melt_below)
}

TEST_CASE("weather: snow melts off a vehicle that drives, and a driving one collects none") {
    Simulation sim(SimSetup{});
    const ObjectId car = park(sim, "CAR", {0, 0, 0});
    REQUIRE(car);
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(1.0f), 0.0f});
    run(sim, 200.0f);
    const float full = roof_snow(sim, car);
    REQUIRE(full > 0.9f);
    sim.submit(cmd::MoveTo{car, {16000, 0, 0}}); // too far to arrive within the test
    run(sim, 4.0f);
    const float driven = roof_snow(sim, car);
    CHECK(driven < full);
    run(sim, 4.0f);
    CHECK(roof_snow(sim, car) < driven);
}

TEST_CASE("weather: snow melts off a burning vehicle and leaves the roofs of the others") {
    SimSetup setup = fire_setup();
    setup.fire.prototypes["car.e4p"].children.push_back(child("FireObject", "WoodCrate", 60, 600, false));
    Simulation sim(setup);
    const ObjectId burning = park(sim, "BURNS", {0, 0, 0});
    const ObjectId other = park(sim, "OTHER", {3000, 0, 0});
    REQUIRE(burning);
    REQUIRE(other);
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(1.0f), 0.0f});
    run(sim, 200.0f);
    REQUIRE(roof_snow(sim, burning) > 0.9f);
    sim.execute(cmd::Ignite{burning, {}, 0});
    run(sim, 20.0f);
    REQUIRE(sim.fire().is_burning(burning));
    CHECK(roof_snow(sim, burning) < 0.2f);
    CHECK(roof_snow(sim, other) > 0.9f);
}

TEST_CASE("weather: snow melts off a roof once the snowfall stops, as slowly as the ground's") {
    Simulation sim(SimSetup{});
    const ObjectId car = park(sim, "PARKED", {0, 0, 0});
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(1.0f), 0.0f});
    run(sim, 200.0f);
    REQUIRE(roof_snow(sim, car) > 0.9f);
    sim.execute(cmd::SetWeatherTarget{kWeatherSnow, snow_of(0.0f), 0.0f});
    run(sim, 300.0f);
    const float later = roof_snow(sim, car);
    CHECK(later < 0.95f);
    CHECK(later > 0.5f); // 1200 s to melt away entirely
    sim.execute(cmd::SetWeatherTarget{kWeatherRain, rain_of(1.0f), 0.0f}); // rain melts it much faster
    run(sim, 120.0f);
    CHECK(roof_snow(sim, car) < later - 0.3f);
}

// OpenEmery's OEWeather (rain, snow, storm and wind) from a script against a bound
// oe::sim::Simulation. Calls every function of api/openemery/weather.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int Set()
{
    OEWeather::SetRain(0.5);
    OEWeather::SetSnow(0.25, 0.0);
    OEWeather::SetStorm(1.0);
    OEWeather::SetWind(5.0, 90.0);
    int mask = 0;
    if (OEWeather::GetRain() > 0.49 && OEWeather::GetRain() < 0.51) mask |= 1;
    if (OEWeather::GetSnow() > 0.24 && OEWeather::GetSnow() < 0.26) mask |= 2;
    if (OEWeather::GetStorm() > 0.99) mask |= 4;
    float speed = OEWeather::GetWindSpeed();
    float direction = OEWeather::GetWindDirection();
    if (speed > 4.99 && speed < 5.01 && direction > 89.9 && direction < 90.1) mask |= 8;
    return mask;
}

void Atmosphere() {
    Weather::SetFogColor(1, 51);
    Weather::SetFogColor(3, 10);
    Weather::SetFogIntensity(0.75f);
    Weather::SetFogVisible(true);
    Weather::SetHail(true);
    Weather::SetFlashNow();
}
void Blend() { OEWeather::SetRain(1.0, 10.0); }
int Rain100() { return (int) (OEWeather::GetRain() * 100.0 + 0.5); }

int Calm()
{
    OEWeather::SetWind(0.0, 123.0);
    int mask = 0;
    if (OEWeather::GetWindSpeed() < 0.001 && OEWeather::GetWindDirection() == 0.0) mask |= 1;
    OEWeather::SetWind(-3.0, 0.0);          // a negative speed is none
    if (OEWeather::GetWindSpeed() < 0.001) mask |= 2;
    OEWeather::SetRain(7.0);                // too much is the most
    OEWeather::SetSnow(-1.0);               // too little is none
    if (OEWeather::GetRain() == 1.0 && OEWeather::GetSnow() == 0.0) mask |= 4;
    return mask;
}

int Ground()
{
    int mask = 0;
    if (OEWeather::GetWetness(0.0, 0.0) > 0.05) mask |= 1;
    if (OEWeather::GetSnowCover(0.0, 0.0) > 0.05) mask |= 2;
    if (OEWeather::GetWetness(99999.0, -99999.0) > 0.05) mask |= 4; // off the map: the nearest cell
    return mask;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: OEWeather sets and reads the weather") {
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("weather_test.script", kScript);
    REQUIRE_MESSAGE(sid, sid.error().message);

    REQUIRE(host.call_function(*sid, "Atmosphere"));
    CHECK(sim.weather().fog_green == doctest::Approx(0.2));
    CHECK(sim.weather().fog == doctest::Approx(0.75));
    CHECK(sim.weather().hail);
    CHECK(sim.weather().flash_until > sim.time());
    // Sim/Weather's Clear preset must reset both layers in the next client snapshot.
    sim.execute(cmd::SetWeatherTarget{kWeatherAll, {}, 5.0f});
    CHECK(sim.weather().fog == doctest::Approx(0.75));
    sim.execute(cmd::SetAtmosphere{});
    Snapshot cleared;
    sim.write_snapshot(cleared);
    CHECK(cleared.weather.fog == 0.0f);
    CHECK_FALSE(cleared.weather.hail);
    CHECK(call_int(host, *sid, "Set") == 15);
    CHECK(sim.current_weather().now().rain == doctest::Approx(0.5f));
    CHECK(sim.fire().wind_speed() == doctest::Approx(5.0f)); // the fire model's wind

    // A time to blend: from 0.5 to 1 in 10 s.
    REQUIRE(host.call_function(*sid, "Blend"));
    CHECK(sim.current_weather().target().rain == 1.0f);
    CHECK(call_int(host, *sid, "Rain100") == 50);
    for (int i = 0; i < 100; ++i) { // 5 s
        sim.tick();
    }
    CHECK(call_int(host, *sid, "Rain100") == 75);

    CHECK(call_int(host, *sid, "Calm") == 7);

    // The ground, after rain and snow (the cells under the origin).
    WeatherValues falling;
    falling.rain = 1.0f;
    falling.snow = 1.0f;
    sim.execute(cmd::SetWeatherTarget{kWeatherRain | kWeatherSnow, falling, 0.0f});
    for (int i = 0; i < 30 * 20; ++i) { // 30 s
        sim.tick();
    }
    CHECK(call_int(host, *sid, "Ground") == 7);
    host.set_simulation(nullptr);
}

TEST_CASE("script: legacy intensity sets channel visibility and a flash has its own lifetime") {
    Simulation sim(SimSetup{});
    vfs::Vfs vfs;
    auto host = LegacyScriptHost::create(vfs);
    REQUIRE(host);
    (*host)->set_simulation(&sim);
    auto sid = (*host)->load_source("visibility.script", R"(
int Channels()
{
    Weather::SetRainIntensity(2.f);
    Weather::SetSnowIntensity(-1.f);
    Weather::SetFogIntensity(0.01f);
    Weather::SetFlashIntensity(0.011f);
    Weather::SetStormIntensity(0.5f);
    if (!Weather::IsRainVisible() || Weather::GetRainIntensity() != 1.f) return -1;
    if (Weather::IsSnowVisible() || Weather::GetSnowIntensity() != 0.f) return -2;
    if (Weather::IsFogVisible() || !Weather::IsFlashVisible() || !Weather::IsStormVisible()) return -3;
    Weather::SetStormVisible(false);
    if (Weather::GetStormIntensity() != 0.5f || Weather::IsStormVisible()) return -4;
    Weather::SetFlashNow();
    Weather::SetFlashVisible(false);
    if (Weather::IsFlashing()) return -5;
    Weather::SetFlashNow();
    return Weather::IsFlashVisible() && Weather::IsFlashing() ? 1 : -6;
}
int Flashing() { return Weather::IsFlashing() ? 1 : 0; }
)");
    REQUIRE(sid);
    CHECK(call_int(**host, *sid, "Channels") == 1);
    for (int i = 0; i < 4; ++i) sim.tick();
    CHECK(call_int(**host, *sid, "Flashing") == 1);
    sim.tick();
    CHECK(call_int(**host, *sid, "Flashing") == 0);
    CHECK(sim.current_weather().now().storm > 0);
}

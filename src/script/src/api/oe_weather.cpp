// OpenEmery OEWeather namespace (api/openemery/weather.json): rain, snow, storm and wind of the
// weather, and the wetness and snow of the ground (docs/modding/openemery-api.md, docs/sim.md
// "Weather"). Every Set* is a cmd::SetWeatherTarget, so it reaches every client; the Get* read the
// values as they are now, which a blend has not reached yet.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace oe::legacy_api {
namespace {

// One channel to this value over `seconds`.
void set(std::uint8_t channel, const sim::WeatherValues& values, float seconds) {
    if (!bridge::simulation() || !std::isfinite(seconds)) {
        return;
    }
    bridge::execute(sim::cmd::SetWeatherTarget{channel, values, seconds});
}

const sim::Weather* weather() {
    const sim::Simulation* s = bridge::simulation();
    return s ? &s->current_weather() : nullptr;
}

} // namespace

namespace OEWeather {

void SetRain(float intensity, float seconds) {
    sim::WeatherValues v;
    v.rain = intensity;
    set(sim::kWeatherRain, v, seconds);
}

void SetSnow(float intensity, float seconds) {
    sim::WeatherValues v;
    v.snow = intensity;
    set(sim::kWeatherSnow, v, seconds);
}

void SetStorm(float intensity, float seconds) {
    sim::WeatherValues v;
    v.storm = intensity;
    set(sim::kWeatherStorm, v, seconds);
}

void SetWind(float speed, float direction, float seconds) {
    if (!std::isfinite(speed) || !std::isfinite(direction)) {
        return;
    }
    const float rad = direction * (std::numbers::pi_v<float> / 180.0f);
    const float length = std::max(0.0f, speed);
    sim::WeatherValues v;
    v.wind_x = std::cos(rad) * length;
    v.wind_y = std::sin(rad) * length;
    set(sim::kWeatherWind, v, seconds);
}

float GetRain() {
    const sim::Weather* w = weather();
    return w ? w->now().rain : 0.0f;
}

float GetSnow() {
    const sim::Weather* w = weather();
    return w ? w->now().snow : 0.0f;
}

float GetStorm() {
    const sim::Weather* w = weather();
    return w ? w->now().storm : 0.0f;
}

float GetWindSpeed() {
    const sim::Weather* w = weather();
    return w ? w->now().wind_speed() : 0.0f;
}

float GetWindDirection() {
    const sim::Weather* w = weather();
    if (!w || w->now().wind_speed() < 1e-4f) {
        return 0.0f;
    }
    float degrees = std::atan2(w->now().wind_y, w->now().wind_x) * (180.0f / std::numbers::pi_v<float>);
    if (degrees < 0.0f) {
        degrees += 360.0f;
    }
    return degrees;
}

float GetWetness(float x, float y) {
    const sim::Weather* w = weather();
    return w && std::isfinite(x) && std::isfinite(y) ? w->wetness_at(x, y) : 0.0f;
}

float GetSnowCover(float x, float y) {
    const sim::Weather* w = weather();
    return w && std::isfinite(x) && std::isfinite(y) ? w->snow_at(x, y) : 0.0f;
}

} // namespace OEWeather
} // namespace oe::legacy_api

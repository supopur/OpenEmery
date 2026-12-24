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

// The original's weather as Montana's transitions drive it. Rain and snow fall as the
// simulation's; the lightning ("flash") is its storm. Fog and hail also reach the client.
namespace Weather {
namespace {

void atmosphere() {
    const auto& l = bridge::legacy_weather();
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::SetAtmosphere{l.fog_on ? l.fog : 0.0f,
            {l.fog_color[0] / 255.f, l.fog_color[1] / 255.f, l.fog_color[2] / 255.f}, l.hail});
    }
}

float intensity(float value) {
    return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 0.f;
}

constexpr float kVisibleAbove = 0.01f;

float finite(float v) {
    return std::isfinite(v) ? v : 0.0f;
}

} // namespace

void SetRainIntensity(float value) {
    auto& controls = bridge::legacy_weather();
    controls.rain = intensity(value);
    SetRainVisible(controls.rain > kVisibleAbove);
}

float GetRainIntensity() {
    return bridge::legacy_weather().rain;
}

void SetRainVisible(bool on) {
    auto& controls = bridge::legacy_weather();
    controls.rain_on = on;
    OEWeather::SetRain(on ? controls.rain : 0.f, 0.3f);
}

bool IsRainVisible() {
    return bridge::legacy_weather().rain_on;
}

void SetSnowIntensity(float value) {
    auto& controls = bridge::legacy_weather();
    controls.snow = intensity(value);
    SetSnowVisible(controls.snow > kVisibleAbove);
}

float GetSnowIntensity() {
    return bridge::legacy_weather().snow;
}

void SetSnowVisible(bool on) {
    auto& controls = bridge::legacy_weather();
    controls.snow_on = on;
    OEWeather::SetSnow(on ? controls.snow : 0.f, 0.3f);
}

bool IsSnowVisible() {
    return bridge::legacy_weather().snow_on;
}

void SetFogColor(int channel, unsigned char value) {
    if (channel < 0 || channel >= 3) return;
    bridge::legacy_weather().fog_color[channel] = value;
    atmosphere();
}

unsigned char GetFogColor(int channel) {
    return channel >= 0 && channel < 3 ? bridge::legacy_weather().fog_color[channel] : 0;
}

void SetFlashNow() {
    SetFlashVisible(true);
    if (bridge::simulation()) bridge::execute(sim::cmd::FlashNow{});
}

void SetHail(bool enabled) {
    bridge::legacy_weather().hail = enabled;
    atmosphere();
}

bool GetHail() { return bridge::legacy_weather().hail; }

void SetFogIntensity(float value) {
    auto& controls = bridge::legacy_weather();
    controls.fog = intensity(value);
    SetFogVisible(controls.fog > kVisibleAbove);
}

float GetFogIntensity() {
    return bridge::legacy_weather().fog;
}

void SetFogVisible(bool on) {
    bridge::legacy_weather().fog_on = on;
    atmosphere();
}

bool IsFogVisible() {
    return bridge::legacy_weather().fog_on;
}

void SetStormIntensity(float value) {
    auto& controls = bridge::legacy_weather();
    controls.storm = intensity(value);
    SetStormVisible(controls.storm > kVisibleAbove);
}

float GetStormIntensity() {
    return bridge::legacy_weather().storm;
}

void SetStormVisible(bool on) {
    bridge::legacy_weather().storm_on = on;
}

bool IsStormVisible() {
    return bridge::legacy_weather().storm_on;
}

void SetFlashIntensity(float value) {
    auto& controls = bridge::legacy_weather();
    controls.flash = intensity(value);
    SetFlashVisible(controls.flash > kVisibleAbove);
}

float GetFlashIntensity() {
    return bridge::legacy_weather().flash;
}

void SetFlashVisible(bool on) {
    auto& controls = bridge::legacy_weather();
    controls.flash_on = on;
    OEWeather::SetStorm(on ? controls.flash : 0.f, 0.3f);
    if (!on && bridge::simulation()) bridge::execute(sim::cmd::FlashNow{false});
}

bool IsFlashVisible() {
    return bridge::legacy_weather().flash_on;
}

void SetStormSpeed(float value) {
    bridge::legacy_weather().storm_speed = finite(value);
}

float GetStormSpeed() {
    return bridge::legacy_weather().storm_speed;
}

} // namespace Weather
} // namespace oe::legacy_api

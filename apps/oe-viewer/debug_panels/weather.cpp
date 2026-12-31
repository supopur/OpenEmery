// Sim/Weather: rain, snow, storm and wind of the simulation's weather (docs/sim.md "Weather"), and what
// they have left on the ground. Clear also resets the legacy atmosphere. The values shown come from
// the replicated snapshot, so this shows what a client sees. Needs --sim.
#include "debug_hud.hpp"
#include "game_link.hpp"
#include "light_tuning.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/sim/commands.hpp"
#include "oe/sim/weather.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace oe::viewer {
namespace {

void help_marker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

// Degrees counter-clockwise from +X, 0..360, the direction the wind blows towards.
float direction_of(const sim::WeatherValues& v, float otherwise) {
    if (v.wind_speed() < 1e-4f) {
        return otherwise;
    }
    float degrees = std::atan2(v.wind_y, v.wind_x) * (180.0f / std::numbers::pi_v<float>);
    return degrees < 0.0f ? degrees + 360.0f : degrees;
}

struct Preset {
    const char* name;
    float rain, snow, storm, wind; // wind in m/s
    const char* tip;
    bool clear_atmosphere = false;
};

constexpr Preset kPresets[] = {
    {"Clear", 0.0f, 0.0f, 0.0f, 0.0f,
     "Clear fog and hail now. Rain, snow, storms and wind stop over the blend time.", true},
    {"Rain", 0.6f, 0.0f, 0.0f, 3.0f, "Steady rain: the ground gets wet over a couple of minutes."},
    {"Storm", 1.0f, 0.0f, 1.0f, 12.0f, "Heavy rain, lightning and thunder, strong wind."},
    {"Snow", 0.0f, 0.7f, 0.0f, 2.0f, "Snowfall: the ground turns white over a few minutes."},
};

void draw_weather_panel(DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextWrapped("Weather is simulation state: start oe-viewer with --sim.");
        return;
    }
    const GameLink::View view = game->view();
    const sim::Snapshot* snap = view.latest.get();
    if (!snap) {
        ImGui::TextUnformatted("Waiting for the first state...");
        return;
    }
    const sim::WeatherValues& now = snap->weather_now;
    const sim::WeatherValues& target = snap->weather_target;

    static float blend = 5.0f; // seconds
    static float last_direction = 0.0f;
    const auto send = [&](std::uint8_t channels, const sim::WeatherValues& values) {
        game->submit(sim::cmd::SetWeatherTarget{channels, values, blend});
    };

    ImGui::SetNextItemWidth(160.0f);
    ImGui::SliderFloat("Blend time (s)", &blend, 0.0f, 120.0f, "%.0f");
    help_marker("How long the next change takes to get there. 0 is at once.");

    ImGui::SeparatorText("Presets");
    for (const Preset& preset : kPresets) {
        if (ImGui::Button(preset.name)) {
            sim::WeatherValues v;
            v.rain = preset.rain;
            v.snow = preset.snow;
            v.storm = preset.storm;
            const float rad = direction_of(target, last_direction) * (std::numbers::pi_v<float> / 180.0f);
            v.wind_x = std::cos(rad) * preset.wind;
            v.wind_y = std::sin(rad) * preset.wind;
            send(sim::kWeatherAll, v);
            if (preset.clear_atmosphere) {
                // Free play fog is independent of rain, snow, storm and wind.
                game->submit(sim::cmd::SetAtmosphere{});
                if (ctx.extras) ctx.extras->fog = 0.0f;
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", preset.tip);
        }
        ImGui::SameLine();
    }
    ImGui::NewLine();

    ImGui::SeparatorText("Target");
    sim::WeatherValues v = target;
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderFloat("Rain", &v.rain, 0.0f, 1.0f, "%.2f")) {
        send(sim::kWeatherRain, v);
    }
    help_marker("Rain intensity, 0 to 1. It wets the ground and slows fires outdoors (docs/fire.md \"Rain\").");
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderFloat("Snow", &v.snow, 0.0f, 1.0f, "%.2f")) {
        send(sim::kWeatherSnow, v);
    }
    help_marker("Snowfall intensity, 0 to 1. It builds a cover on the ground; with none falling, the cover melts "
                "slowly, faster in rain.");
    ImGui::SetNextItemWidth(200.0f);
    if (ImGui::SliderFloat("Storm", &v.storm, 0.0f, 1.0f, "%.2f")) {
        send(sim::kWeatherStorm, v);
    }
    help_marker("Thunderstorm: darkness, lightning and thunder. Looks and sound only; it does nothing in the "
                "simulation. Set the rain yourself.");
    float speed = target.wind_speed();
    float direction = direction_of(target, last_direction);
    bool wind_changed = false;
    ImGui::SetNextItemWidth(200.0f);
    wind_changed |= ImGui::SliderFloat("Wind (m/s)", &speed, 0.0f, 30.0f, "%.1f");
    ImGui::SetNextItemWidth(200.0f);
    wind_changed |= ImGui::SliderFloat("Wind dir (deg)", &direction, 0.0f, 360.0f, "%.0f");
    help_marker("The direction the wind blows towards, counter-clockwise from +X. The fire model's wind is "
                "this wind.");
    if (wind_changed) {
        last_direction = direction;
        const float rad = direction * (std::numbers::pi_v<float> / 180.0f);
        v.wind_x = std::cos(rad) * speed;
        v.wind_y = std::sin(rad) * speed;
        send(sim::kWeatherWind, v);
    }

    ImGui::SeparatorText("Now");
    ImGui::Text("Rain %.2f  Snow %.2f  Storm %.2f", static_cast<double>(now.rain), static_cast<double>(now.snow),
                static_cast<double>(now.storm));
    ImGui::Text("Wind %.1f m/s towards %.0f deg", static_cast<double>(now.wind_speed()),
                static_cast<double>(direction_of(now, 0.0f)));

    ImGui::SeparatorText("Ground");
    const sim::WeatherGrids* grids = snap->weather_grids.get();
    if (!grids || grids->empty()) {
        ImGui::TextUnformatted("No grid.");
        return;
    }
    const Vec3 at = ctx.scene.camera.pivot;
    ImGui::Text("Under the camera: wet %.2f  snow %.2f", static_cast<double>(grids->wetness_at(at.x, at.y)),
                static_cast<double>(grids->snow_at(at.x, at.y)));
    help_marker("From the replicated grids, which clients get every few seconds. The viewer's wet look follows the "
                "wet value (--wet sets it by hand).");
    double wet = 0, snow = 0;
    for (const std::uint8_t b : grids->wet) {
        wet += b;
    }
    for (const std::uint8_t b : grids->snow) {
        snow += b;
    }
    const double cells = static_cast<double>(grids->wet.size());
    ImGui::Text("Whole map: wet %.2f  snow %.2f", wet / (cells * 255.0), snow / (cells * 255.0));
    ImGui::Text("%u x %u cells of %.0f units", grids->width, grids->height, static_cast<double>(grids->cell));
}

} // namespace

void add_weather_panels(DebugHud& hud) {
    hud.add_panel("Sim/Weather", draw_weather_panel, false);
}

} // namespace oe::viewer

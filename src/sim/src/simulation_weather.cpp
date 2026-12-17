// The simulation's part of the weather: the command, the tick, wind for the fire model, and the
// firefighting water that wets the ground (docs/sim.md "Weather"). The weather itself is weather.hpp.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

void Simulation::init_weather(float min_x, float min_y, float max_x, float max_y, const WeatherValues& start) {
    weather_.init(setup_.weather, min_x, min_y, max_x, max_y, start, base_dt_);
    sync_wind();
}

void Simulation::sync_wind() {
    if (weather_.take_wind_changed()) {
        const WeatherValues& now = weather_.now();
        fire_.set_wind(now.wind_direction(), now.wind_speed());
    }
}

bool Simulation::apply_weather(const CommandMessage& msg) {
    const auto* c = msg.command.get_if<cmd::SetWeatherTarget>();
    if (!c) {
        return false;
    }
    const auto reject = [&](const char* why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(msg.command.index()), why});
    };
    if (msg.issuer != kSystemPlayer) { // the game and its scripts only, never a client
        reject("only the game may do this");
        return true;
    }
    const WeatherValues& v = c->values;
    const float numbers[] = {v.rain, v.snow, v.storm, v.wind_x, v.wind_y, c->seconds};
    if (!std::all_of(std::begin(numbers), std::end(numbers), [](float n) { return std::isfinite(n); })) {
        reject("the weather values are not numbers");
        return true;
    }
    weather_.set_target(static_cast<std::uint8_t>(c->channels & kWeatherAll), v, c->seconds);
    sync_wind();
    return true;
}

void Simulation::update_weather() {
    weather_.update(base_dt_); // the tick, whatever the LOD tier of what ran last
    sync_wind();
    // Water from hoses, extinguishers and cannons lands where the jet is aimed. Foam and the
    // like wet it too; powder and gas do not.
    const FireParams& fp = fire_.params();
    for (const AgentJet& j : jets_) {
        const bool wet = fp.agents_enabled < 0.5f || fp.agents[static_cast<std::size_t>(j.agent)].cools >= 0.5f;
        if (wet && j.flow > 0.0f) {
            weather_.wet_area(j.target.x, j.target.y, weather_.params().splash_radius, j.flow * base_dt_);
        }
    }
    fire_.set_weather(&weather_);
}

} // namespace oe::sim

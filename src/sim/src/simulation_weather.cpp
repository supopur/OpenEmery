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
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()), why});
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
    update_vehicle_snow(base_dt_);
}

void Simulation::update_vehicle_snow(float dt) {
    const WeatherParams& p = weather_.params();
    const WeatherValues& now = weather_.now();
    const bool snowing = now.snow > p.snow_melt_below;
    if (!snowing && vehicle_snow_.empty()) {
        return; // nothing falls and nothing lies on a roof
    }
    vehicle_snow_clock_ += dt;
    if (vehicle_snow_clock_ < p.vehicle_update_seconds) {
        return;
    }
    const float step = vehicle_snow_clock_; // seconds since the last look
    vehicle_snow_clock_ = 0;
    const float thaw = step / std::max(p.snow_melt_seconds, 1.0f) * (1.0f + p.snow_melt_rain * now.rain);
    for (const Mover& m : world_.movers()) {
        if (world_.kind(m.slot) != ObjectKind::Vehicle || (world_.flags(m.slot) & kHidden)) {
            continue;
        }
        const auto found = vehicle_snow_.find(m.id.value);
        if (found == vehicle_snow_.end() && !snowing) {
            continue; // a bare roof in dry weather needs no entry
        }
        VehicleSnowState& v = found != vehicle_snow_.end() ? found->second : vehicle_snow_[m.id.value];
        const bool airborne = (world_.flags(m.slot) & kAirborne) != 0;
        const float speed = std::abs(m.speed);
        if (airborne || speed > p.vehicle_still_speed) {
            v.still_seconds = 0;
            v.amount -= std::max(speed, 1.0f) * step / std::max(p.vehicle_melt_distance, 1.0f);
        } else {
            v.still_seconds += step;
        }
        if (fire_.is_burning(m.id)) {
            v.amount -= step / std::max(p.vehicle_burn_seconds, 0.1f);
        }
        if (snowing) {
            if (v.still_seconds >= p.vehicle_still_seconds) {
                v.amount += now.snow * step / std::max(p.vehicle_snow_seconds, 1.0f);
            }
        } else {
            v.amount -= thaw;
        }
        v.amount = std::clamp(v.amount, 0.0f, 1.0f);
    }
    // Drop what is gone (a removed vehicle) and bare roofs once it no longer snows.
    for (auto it = vehicle_snow_.begin(); it != vehicle_snow_.end();) {
        if (!world_.exists(ObjectId{it->first}) || (!snowing && it->second.amount <= 0.0f)) {
            it = vehicle_snow_.erase(it);
        } else {
            ++it;
        }
    }
}

void Simulation::write_vehicle_snow(Snapshot& out) const {
    out.vehicle_snow.clear();
    for (const auto& [id, v] : vehicle_snow_) {
        const auto amount = static_cast<std::uint8_t>(std::lround(std::clamp(v.amount, 0.0f, 1.0f) * 255.0f));
        if (amount > 0) {
            out.vehicle_snow.push_back({ObjectId{id}, amount});
        }
    }
    std::sort(out.vehicle_snow.begin(), out.vehicle_snow.end(),
              [](const VehicleSnow& a, const VehicleSnow& b) { return a.id < b.id; });
}

} // namespace oe::sim

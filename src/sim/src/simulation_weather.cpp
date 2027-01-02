// The simulation's part of the weather: the command, the tick, wind for the fire model, and the
// firefighting water that wets the ground (docs/sim.md "Weather"). The weather itself is weather.hpp.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {

void Simulation::init_weather(float min_x, float min_y, float max_x, float max_y, const WeatherValues& start) {
    weather_.init(setup_.weather, min_x, min_y, max_x, max_y, start, base_dt_);
    // Keep an authored starting environment when the director first runs.
    auto& channels = freeplay_.climate_blend.startup_channels;
    if (start.rain > 0) channels |= kWeatherRain;
    if (start.storm > 0) channels |= kWeatherStorm;
    if (start.snow > 0) channels |= kWeatherSnow;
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
    auto& blend = freeplay_.climate_blend;
    if (freeplay_.weather.name.empty()) blend.startup_channels |= c->channels;
    if (c->channels & kWeatherSnow) blend.owns_snow = false;
    if (c->channels & (kWeatherRain | kWeatherStorm)) {
        // A manual preset may replace the rain while the old named forecast is still active.
        blend.retry_sounds = false;
        for (const auto& loop : blend.loops) apply({kSystemPlayer, cmd::StopSound{loop.id}});
        blend.loops.clear();
    }
    weather_.set_target(static_cast<std::uint8_t>(c->channels & kWeatherAll), v, c->seconds);
    sync_wind();
    return true;
}

void Simulation::start_climate(const model::FreeplayWeather& state) {
    auto& w = freeplay_.weather;
    auto& blend = freeplay_.climate_blend;
    // The named state drives event eligibility. Live precipitation blends from the
    // actual current values, even if a script or the next state interrupts a change.
    std::uint8_t channels = kWeatherRain | kWeatherStorm;
    if (state.snow || blend.owns_snow) channels |= kWeatherSnow;
    if (w.name.empty()) {
        // OnLoad may already have set individual channels before the first tick.
        channels &= ~blend.startup_channels;
    } else {
        blend.fog_override = false;
    }
    blend.owns_snow = (channels & kWeatherSnow) && state.snow.has_value();
    const auto target = clamp_weather({state.rain, state.snow.value_or(0), state.storm});
    w.name = state.name;
    w.rain = target.rain;
    w.storm = target.storm;
    w.storm_speed = state.storm_speed;
    w.flash = state.flash;
    w.change_seconds = std::isfinite(state.change_seconds) ? std::max(0.f, state.change_seconds) : 0.f;
    weather_.set_target(channels, target, w.change_seconds);

    blend.fog = std::isfinite(state.fog) ? std::clamp(state.fog, 0.f, 1.f) : 0.f;
    blend.color = {state.fog_red, state.fog_green, state.fog_blue};
    blend.remaining = w.change_seconds;
    if (channels & (kWeatherRain | kWeatherStorm)) {
        set_climate_sounds(state.sound, state.sound2);
    }
    if (blend.remaining < 1e-3f) blend_climate(blend.remaining);
}

void Simulation::set_climate_sounds(std::string_view first, std::string_view second) {
    auto& blend = freeplay_.climate_blend;
    blend.retry_sounds = false;
    const auto same_clip = [](std::string_view a, std::string_view b) {
        const auto fold = [](char c) {
            if (c == '\\') return '/';
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
        };
        return std::ranges::equal(a, b, {}, fold, fold);
    };
    if (same_clip(second, first)) second = {};
    // Keep shared clips playing across changes, including when they swap slots.
    for (auto& loop : blend.loops) {
        const auto* sound = find_sound(loop.id);
        if (!sound) {
            loop.id = 0;
        } else if (same_clip(sound->path, first) || same_clip(sound->path, second)) {
            if (same_clip(sound->path, first)) first = {};
            else second = {};
            loop.fading_out = false;
        } else if (blend.remaining <= 0) {
            apply({kSystemPlayer, cmd::StopSound{loop.id}});
            loop.id = 0;
        } else {
            loop.fading_out = true;
        }
    }
    std::erase_if(blend.loops, [](const auto& loop) { return !loop.id; });
    // Let interrupted fades continue from their current levels. If there are more
    // than two tails, retire the quietest first so rapid changes stay bounded.
    while (std::ranges::count_if(blend.loops, [](const auto& l) { return l.fading_out; }) > 2) {
        auto quietest = std::ranges::min_element(blend.loops, {}, [&](const auto& l) {
            if (!l.fading_out) return 2.f;
            const auto* sound = find_sound(l.id);
            return sound ? sound->volume : 0.f;
        });
        apply({kSystemPlayer, cmd::StopSound{quietest->id}});
        blend.loops.erase(quietest);
    }
    for (const auto path : {first, second}) {
        if (path.empty()) continue;
        if (sounds_.size() >= kMaxScriptSounds) {
            blend.retry_sounds = true;
            continue;
        }
        const auto id = next_sound_id();
        apply({kSystemPlayer, cmd::PlaySound{std::string(path), {}, false, true, 0.f, kNoObject}});
        if (!find_sound(id)) continue;
        blend.loops.push_back({id, false});
        if (blend.remaining > 0) apply({kSystemPlayer, cmd::SetSoundVolume{id, 0.f}});
    }
}

void Simulation::blend_climate(float dt) {
    auto& blend = freeplay_.climate_blend;
    const float fraction = dt >= blend.remaining ? 1.f : dt / blend.remaining;
    blend.remaining = std::max(0.f, blend.remaining - dt);
    if (!blend.fog_override) {
        auto& w = freeplay_.weather;
        w.fog = std::lerp(w.fog, blend.fog, fraction);
        w.fog_red = std::lerp(w.fog_red, blend.color.x, fraction);
        w.fog_green = std::lerp(w.fog_green, blend.color.y, fraction);
        w.fog_blue = std::lerp(w.fog_blue, blend.color.z, fraction);
    }
    std::erase_if(blend.loops, [&](const auto& loop) {
        const auto* sound = find_sound(loop.id);
        if (!sound) return true;
        if (loop.fading_out && blend.remaining == 0) {
            apply({kSystemPlayer, cmd::StopSound{loop.id}});
            return true;
        }
        const float volume = std::lerp(sound->volume, loop.fading_out ? 0.f : 1.f, fraction);
        if (volume != sound->volume) apply({kSystemPlayer, cmd::SetSoundVolume{loop.id, volume}});
        return false;
    });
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
        const bool indoors = open_house_at(world_.position(m.slot)) != kNoObject;
        if (snowing && !indoors) {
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

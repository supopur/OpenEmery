// Weather: values that blend towards a target, and the wetness and snow grids (docs/sim.md "Weather").
#include "oe/sim/weather.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

float finite_or_zero(float v) {
    return std::isfinite(v) ? v : 0.0f;
}

float unit(float v) {
    return std::clamp(finite_or_zero(v), 0.0f, 1.0f);
}

std::uint8_t quantise(float v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

// `value` one step of at most `step` towards `target`.
float approach(float value, float target, float step) {
    if (value < target) {
        return std::min(target, value + step);
    }
    return std::max(target, value - step);
}

} // namespace

WeatherValues clamp_weather(const WeatherValues& v) {
    WeatherValues out;
    out.rain = unit(v.rain);
    out.snow = unit(v.snow);
    out.storm = unit(v.storm);
    out.wind_x = finite_or_zero(v.wind_x);
    out.wind_y = finite_or_zero(v.wind_y);
    const float speed = out.wind_speed();
    if (speed > kMaxWindSpeed) {
        out.wind_x *= kMaxWindSpeed / speed;
        out.wind_y *= kMaxWindSpeed / speed;
    }
    return out;
}

float WeatherGrids::sample(const std::vector<std::uint8_t>& data, float x, float y) const {
    if (empty() || data.size() != std::size_t{width} * height || cell <= 0.0f) {
        return 0.0f;
    }
    const float fx = std::clamp((x - origin_x) / cell - 0.5f, 0.0f, static_cast<float>(width - 1));
    const float fy = std::clamp((y - origin_y) / cell - 0.5f, 0.0f, static_cast<float>(height - 1));
    const auto x0 = static_cast<std::uint32_t>(fx), y0 = static_cast<std::uint32_t>(fy);
    const std::uint32_t x1 = std::min(x0 + 1, width - 1), y1 = std::min(y0 + 1, height - 1);
    const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
    const auto at = [&](std::uint32_t cx, std::uint32_t cy) {
        return static_cast<float>(data[std::size_t{cy} * width + cx]);
    };
    const float top = at(x0, y0) * (1 - tx) + at(x1, y0) * tx;
    const float bottom = at(x0, y1) * (1 - tx) + at(x1, y1) * tx;
    return (top * (1 - ty) + bottom * ty) * (1.0f / 255.0f);
}

void Weather::init(const WeatherParams& settings, float min_x, float min_y, float max_x, float max_y,
                   const WeatherValues& start, float tick_seconds) {
    params_ = settings;
    now_ = target_ = clamp_weather(start);
    rate_ = {};
    wind_changed_ = true; // the fire model starts with this wind
    origin_x_ = min_x;
    origin_y_ = min_y;
    const float across_x = std::max(1.0f, max_x - min_x), across_y = std::max(1.0f, max_y - min_y);
    cell_ = std::max(1.0f, params_.cell_units);
    const auto count = [&] {
        return static_cast<std::uint64_t>(std::ceil(across_x / cell_)) *
               static_cast<std::uint64_t>(std::ceil(across_y / cell_));
    };
    while (count() > std::max<std::uint32_t>(1, params_.max_cells)) {
        cell_ *= 2.0f;
    }
    inv_cell_ = 1.0f / cell_;
    width_ = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::ceil(across_x * inv_cell_)));
    height_ = std::max<std::uint32_t>(1, static_cast<std::uint32_t>(std::ceil(across_y * inv_cell_)));
    wet_.assign(std::size_t{width_} * height_, 0.0f);
    snow_.assign(wet_.size(), 0.0f);
    const float per_slice = std::max(tick_seconds, 1e-4f);
    slices_ = static_cast<std::uint32_t>(
        std::clamp(std::lround(params_.update_seconds / per_slice), 1L, 64L));
    phase_ = 0;
    cycle_max_ = 0;
    wet_any_ = false;
    dirty_ = false;
    view_age_ = 0;
    renew_view();
}

void Weather::set_target(std::uint8_t channels, const WeatherValues& goal_values, float seconds) {
    const WeatherValues t = clamp_weather(goal_values);
    seconds = std::isfinite(seconds) ? std::max(0.0f, seconds) : 0.0f;
    const bool at_once = seconds < 1e-3f;
    const auto set = [&](float& current, float& goal, float& rate, float value) {
        goal = value;
        if (at_once) {
            current = value;
            rate = 0.0f;
        } else {
            rate = std::abs(value - current) / seconds;
        }
    };
    if (channels & kWeatherRain) {
        set(now_.rain, target_.rain, rate_.rain, t.rain);
    }
    if (channels & kWeatherSnow) {
        set(now_.snow, target_.snow, rate_.snow, t.snow);
    }
    if (channels & kWeatherStorm) {
        set(now_.storm, target_.storm, rate_.storm, t.storm);
    }
    if (channels & kWeatherWind) {
        const float before_x = now_.wind_x, before_y = now_.wind_y;
        set(now_.wind_x, target_.wind_x, rate_.wind_x, t.wind_x);
        set(now_.wind_y, target_.wind_y, rate_.wind_y, t.wind_y);
        wind_changed_ |= before_x != now_.wind_x || before_y != now_.wind_y;
    }
}

void Weather::set_wind_now(float wind_x, float wind_y) {
    WeatherValues v;
    v.wind_x = wind_x;
    v.wind_y = wind_y;
    set_target(kWeatherWind, v, 0.0f);
    wind_changed_ = true;
}

void Weather::wet_area(float x, float y, float radius, float litres) {
    if (wet_.empty() || !(litres > 0.0f) || !std::isfinite(litres)) {
        return;
    }
    radius = std::clamp(finite_or_zero(radius), 0.0f, 4.0f * cell_);
    const auto column = [&](float v) {
        return static_cast<std::int32_t>(std::floor((v - origin_x_) * inv_cell_));
    };
    const auto row = [&](float v) {
        return static_cast<std::int32_t>(std::floor((v - origin_y_) * inv_cell_));
    };
    const auto last_x = static_cast<std::int32_t>(width_) - 1, last_y = static_cast<std::int32_t>(height_) - 1;
    const std::int32_t x0 = std::clamp(column(x - radius), 0, last_x), x1 = std::clamp(column(x + radius), 0, last_x);
    const std::int32_t y0 = std::clamp(row(y - radius), 0, last_y), y1 = std::clamp(row(y + radius), 0, last_y);
    // The splash is shared by the cells it touches; litres that land off the map wet the edge.
    const float share = litres / std::max(1.0f, params_.water_wet_litres) /
                        static_cast<float>((x1 - x0 + 1) * (y1 - y0 + 1));
    for (std::int32_t cy = y0; cy <= y1; ++cy) {
        for (std::int32_t cx = x0; cx <= x1; ++cx) {
            float& w = wet_[std::size_t(cy) * width_ + std::size_t(cx)];
            const float before = w;
            w = std::min(1.0f, w + share);
            dirty_ |= quantise(w) != quantise(before);
        }
    }
    wet_any_ = true;
    cycle_max_ = std::max(cycle_max_, 1e-3f); // the cycle running now has not seen these cells
}

void Weather::update_values(float dt) {
    const float before_x = now_.wind_x, before_y = now_.wind_y;
    now_.rain = approach(now_.rain, target_.rain, rate_.rain * dt);
    now_.snow = approach(now_.snow, target_.snow, rate_.snow * dt);
    now_.storm = approach(now_.storm, target_.storm, rate_.storm * dt);
    now_.wind_x = approach(now_.wind_x, target_.wind_x, rate_.wind_x * dt);
    now_.wind_y = approach(now_.wind_y, target_.wind_y, rate_.wind_y * dt);
    wind_changed_ |= before_x != now_.wind_x || before_y != now_.wind_y;
}

void Weather::update_cells(float dt) {
    const std::size_t n = wet_.size();
    const std::size_t first = n * phase_ / slices_, last = n * (phase_ + 1) / slices_;
    const float step = static_cast<float>(slices_) * dt; // time since a cell was last updated
    const float rainfall = now_.rain, snowfall = now_.snow;
    const float wet_cap = rainfall > 0.0f ? std::min(1.0f, params_.rain_wet_base + rainfall) : 0.0f;
    const float wet_build = rainfall * step / std::max(1.0f, params_.rain_wet_seconds);
    const float wet_dry = step / std::max(1.0f, params_.dry_seconds);
    const float snow_build = snowfall * step / std::max(1.0f, params_.snow_build_seconds);
    const bool melting = snowfall < params_.snow_melt_below;
    const float snow_melt =
        step / std::max(1.0f, params_.snow_melt_seconds) * (1.0f + params_.snow_melt_rain * rainfall);
    bool changed = false;
    float highest = 0.0f;
    for (std::size_t i = first; i < last; ++i) {
        const float w0 = wet_[i], s0 = snow_[i];
        float w = w0, s = s0;
        if (w < wet_cap) {
            w = std::min(wet_cap, w + wet_build);
        } else if (w > wet_cap) {
            w = std::max(wet_cap, w - wet_dry);
        }
        if (snowfall > 0.0f && s < 1.0f) {
            s = std::min(1.0f, s + snow_build);
        } else if (melting && s > 0.0f) {
            s = std::max(0.0f, s - snow_melt);
        }
        wet_[i] = w;
        snow_[i] = s;
        changed |= quantise(w) != quantise(w0) || quantise(s) != quantise(s0);
        highest = std::max(highest, w);
    }
    dirty_ |= changed;
    cycle_max_ = std::max(cycle_max_, highest);
    if (++phase_ >= slices_) {
        phase_ = 0;
        wet_any_ = cycle_max_ > 0.0f;
        cycle_max_ = 0.0f;
    }
}

void Weather::renew_view() {
    auto grids = std::make_shared<WeatherGrids>();
    grids->width = width_;
    grids->height = height_;
    grids->cell = cell_;
    grids->origin_x = origin_x_;
    grids->origin_y = origin_y_;
    grids->wet.resize(wet_.size());
    grids->snow.resize(snow_.size());
    for (std::size_t i = 0; i < wet_.size(); ++i) {
        grids->wet[i] = quantise(wet_[i]);
        grids->snow[i] = quantise(snow_[i]);
    }
    if (!(*grids == *view_)) {
        view_ = std::move(grids);
    }
    dirty_ = false;
    view_age_ = 0;
}

void Weather::update(float dt) {
    if (!(dt > 0.0f) || wet_.empty()) {
        return;
    }
    update_values(dt);
    update_cells(dt);
    view_age_ += dt;
    if (dirty_ && view_age_ >= params_.view_seconds) {
        renew_view();
    }
}

} // namespace oe::sim

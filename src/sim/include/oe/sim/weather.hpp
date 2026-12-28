#pragma once
// Weather: rain, snow, storm and wind, and what they leave on the ground (docs/sim.md "Weather").
//
// It is simulation state, not a client effect: every client sees the same wetness and snow, and
// the fire model reads it (docs/fire.md "Rain"). The values blend towards a target over a time,
// both set only by cmd::SetWeatherTarget (the map's MapEnvironment gives the start values). The
// ground keeps two coarse grids, wetness and snow cover (0..1 per cell), that build up over
// minutes and dry or melt slowly; firefighting water lands on them too. Clients get the values and
// the grids in the snapshot (WeatherGrids, quantised to bytes, renewed every few seconds).
//
// Part of the Simulation; the weather itself never touches the world, it only changes through
// Simulation::tick and the commands.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace oe::sim {

// Wind is limited to this speed (m/s; a hurricane is about 33).
inline constexpr float kMaxWindSpeed = 60.0f;

// Which values of a cmd::SetWeatherTarget are used.
enum WeatherChannel : std::uint8_t {
    kWeatherRain = 1,
    kWeatherSnow = 2,
    kWeatherStorm = 4,
    kWeatherWind = 8,
    kWeatherAll = 15,
};

// What falls and blows now or what it is changing to. Intensities are 0 to 1: 0 none, 1 the
// heaviest. Wind is the velocity on the ground in m/s, x and y of the direction it blows towards
// (the fire model's wind direction), so blending two winds blends their vectors.
struct WeatherValues {
    float rain = 0;
    float snow = 0;
    float storm = 0; // looks and sound only: darkness, lightning and thunder; nothing in the sim reads it
    float wind_x = 0;
    float wind_y = 0;

    float wind_speed() const { return std::sqrt(wind_x * wind_x + wind_y * wind_y); }
    // Unit vector on the ground; +X when calm.
    Vec3 wind_direction() const {
        const float s = wind_speed();
        return s > 1e-4f ? Vec3{wind_x / s, wind_y / s, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    }
    bool operator==(const WeatherValues&) const = default;
};

// Every value in range (intensities 0..1, wind at most kMaxWindSpeed); non-finite ones become 0.
WeatherValues clamp_weather(const WeatherValues& v);

// Tunable values of the ground (written down in docs/sim.md "Weather"). `SimSetup::weather`.
struct WeatherParams {
    // A map is covered with square cells of this size: 500 units are 8 m at the default scale
    // (docs/fire.md `metres_per_unit`). A standard map of 524 m has 66 x 66 = 4,356 cells: small
    // enough to update whole every second and to send as a delta, fine enough for a street and
    // for the spot a hose wets. A map with more than `max_cells` gets larger cells.
    float cell_units = 500.0f;
    std::uint32_t max_cells = 65536;
    // Every cell is updated this often; one slice of the grid each tick.
    float update_seconds = 1.0f;
    // Wetness: heavy rain (1) wets dry ground completely in this long; light rain takes longer.
    float rain_wet_seconds = 120.0f;
    // Rain keeps the ground wet up to min(1, rain_wet_base + rain): drizzle leaves it damp, not soaked.
    float rain_wet_base = 0.5f;
    // Wet ground with no rain dries completely in this long.
    float dry_seconds = 900.0f;
    // Snow: heavy snow (1) covers bare ground completely in this long.
    float snow_build_seconds = 300.0f;
    // The sim has no temperature: cover melts while the snowfall is below this intensity, away
    // completely in `snow_melt_seconds`, `1 + snow_melt_rain * rain` times faster in rain.
    float snow_melt_below = 0.05f;
    float snow_melt_seconds = 1200.0f;
    float snow_melt_rain = 6.0f;
    // Firefighting water: litres that wet one cell completely, and the radius of a splash (units).
    float water_wet_litres = 300.0f;
    float splash_radius = 200.0f;
    // Clients' copy of the grids is renewed this often, and only when it changed.
    float view_seconds = 2.0f;
    // Snow on the roofs of vehicles (`VehicleSnow`): a vehicle that has stood still for
    // `vehicle_still_seconds` (speed below `vehicle_still_speed`, units a second) collects snow while
    // it snows (above `snow_melt_below`), a bare roof is white in `vehicle_snow_seconds` of heavy snow.
    // The snow melts off when it drives (`vehicle_melt_distance` units, 100 m, melt a full roof), in
    // `vehicle_burn_seconds` when it burns, and, once the snowfall stops, as slowly as the ground's.
    float vehicle_still_seconds = 20.0f;
    float vehicle_still_speed = 10.0f;
    float vehicle_snow_seconds = 150.0f;
    float vehicle_melt_distance = 6250.0f;
    float vehicle_burn_seconds = 10.0f;
    // Vehicles are looked at this often.
    float vehicle_update_seconds = 0.5f;
};

// How much snow lies on a vehicle's roof (and its up-facing surfaces: bonnet, boot), 0..1 in 255
// steps. Only vehicles that carry some are listed (`Snapshot::vehicle_snow`, sorted by id).
struct VehicleSnow {
    ObjectId id;
    std::uint8_t amount = 0; // 0..255 for 0..1
    bool operator==(const VehicleSnow&) const = default;
};

// What the simulation keeps of one vehicle's snow (simulation_weather.cpp).
struct VehicleSnowState {
    float amount = 0;       // 0..1
    float still_seconds = 0; // how long it has stood still
};

// The grids as clients get them: one byte per cell, 0 to 255 for 0 to 1. Cell (column, row) is the
// square from origin + (column, row) * cell to the next one, at [row * width + column].
struct WeatherGrids {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float cell = 0; // world units
    float origin_x = 0, origin_y = 0;
    std::vector<std::uint8_t> wet;
    std::vector<std::uint8_t> snow;

    bool empty() const { return width == 0 || height == 0 || wet.size() != std::size_t{width} * height; }
    // 0..1 at a point (bilinear between the centres of the cells; outside, the nearest cell).
    float wetness_at(float x, float y) const { return sample(wet, x, y); }
    float snow_at(float x, float y) const { return sample(snow, x, y); }
    bool operator==(const WeatherGrids&) const = default;

  private:
    float sample(const std::vector<std::uint8_t>& data, float x, float y) const;
};

class Weather {
  public:
    // A fresh weather over the rectangle (min..max, world units) with these values at once.
    void init(const WeatherParams& settings, float min_x, float min_y, float max_x, float max_y,
              const WeatherValues& start, float tick_seconds);

    // The targets of the channels in `channels`, reached in `seconds` (0: at once).
    void set_target(std::uint8_t channels, const WeatherValues& goal_values, float seconds);
    // Wind now, no blending (the fire model's SetWind).
    void set_wind_now(float wind_x, float wind_y);
    // Firefighting water: `litres` landed within `radius` of the point.
    void wet_area(float x, float y, float radius, float litres);

    // One tick.
    void update(float dt);

    const WeatherValues& now() const { return now_; }
    const WeatherValues& target() const { return target_; }
    float rain() const { return now_.rain; }
    // True while anything is or may be wet: rain falls or some cell holds water. Lets hot code skip.
    bool wet_possible() const { return now_.rain > 0.0f || wet_any_; }
    // True once, after the wind changed (the simulation tells the fire model).
    bool take_wind_changed() {
        const bool changed = wind_changed_;
        wind_changed_ = false;
        return changed;
    }

    // The cell under a point (nearest, no blending): the fire model asks this for many fires.
    float wetness_at(float x, float y) const { return wet_.empty() ? 0.0f : wet_[cell_of(x, y)]; }
    float snow_at(float x, float y) const { return snow_.empty() ? 0.0f : snow_[cell_of(x, y)]; }

    // The clients' copy: the same pointer while nothing changed.
    const std::shared_ptr<const WeatherGrids>& view() const { return view_; }

    std::uint32_t width() const { return width_; }
    std::uint32_t height() const { return height_; }
    float cell() const { return cell_; }
    const WeatherParams& params() const { return params_; }
    // New rates at run time (cmd::SetRule). The grid's size and slicing stay as init() made them.
    void set_params(const WeatherParams& settings) { params_ = settings; }

  private:
    std::size_t cell_of(float x, float y) const {
        const float fx = (x - origin_x_) * inv_cell_, fy = (y - origin_y_) * inv_cell_;
        const auto cx = static_cast<std::uint32_t>(std::clamp(fx, 0.0f, static_cast<float>(width_ - 1)));
        const auto cy = static_cast<std::uint32_t>(std::clamp(fy, 0.0f, static_cast<float>(height_ - 1)));
        return std::size_t{cy} * width_ + cx;
    }
    void update_values(float dt);
    void update_cells(float dt);
    void renew_view();

    WeatherParams params_;
    WeatherValues now_, target_, rate_; // rate_: the most each value changes in a second
    bool wind_changed_ = false;
    std::uint32_t width_ = 0, height_ = 0;
    float cell_ = 1.0f, inv_cell_ = 1.0f;
    float origin_x_ = 0, origin_y_ = 0;
    std::vector<float> wet_, snow_;
    std::uint32_t slices_ = 1, phase_ = 0;
    float cycle_max_ = 0; // largest wetness seen in the slices of this cycle
    bool wet_any_ = false;
    bool dirty_ = false; // a byte of the view would change
    float view_age_ = 0;
    std::shared_ptr<const WeatherGrids> view_ = std::make_shared<const WeatherGrids>();
};

} // namespace oe::sim

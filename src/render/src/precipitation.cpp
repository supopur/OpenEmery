#include "oe/render/precipitation.hpp"

#include "oe/render/lights.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace oe::render {

namespace {

constexpr float kM = kUnitsPerMetre;
constexpr float kMinIntensity = 0.004f;  // below this nothing is drawn
constexpr double kTimeWrap = 600.0;      // seconds; precip.vert's frequencies are whole turns of it

float finite(float v) {
    return std::isfinite(v) ? v : 0.0f;
}

// Adds `velocity * dt` to a displacement and keeps it inside one cell (x, y) and its height (z).
void advance(double (&displacement)[3], Vec3 velocity, double dt, const double (&size)[3]) {
    const double v[3] = {velocity.x, velocity.y, velocity.z};
    for (int i = 0; i < 3; ++i) {
        displacement[i] = std::fmod(displacement[i] + v[i] * dt, size[i]);
    }
}

// Horizontal velocity (units/s) of what the wind drives: `share` of it, at most `cap` m/s.
void drift(float wind_x, float wind_y, float share, float cap_mps, float& vx, float& vy) {
    const float speed = std::sqrt(wind_x * wind_x + wind_y * wind_y);
    if (speed < 1e-4f) {
        vx = vy = 0;
        return;
    }
    const float wanted = std::min(speed * share, cap_mps);
    vx = wind_x / speed * wanted * kM;
    vy = wind_y / speed * wanted * kM;
}

// Keeps the `kPrecipLights` lights nearest to the focus: insertion into a short sorted list.
struct Nearest {
    std::array<PrecipLight, kPrecipLights> lights{};
    std::array<float, kPrecipLights> distance{};
    std::uint32_t count = 0;

    void offer(const float position[3], float range, const float color[3], Vec3 focus, float reach) {
        const float dx = position[0] - focus.x, dy = position[1] - focus.y, dz = position[2] - focus.z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (range <= 0 || d > reach + range) {
            return;
        }
        if (count == kPrecipLights && d >= distance[count - 1]) {
            return;
        }
        std::uint32_t at = count < kPrecipLights ? count++ : kPrecipLights - 1;
        while (at > 0 && distance[at - 1] > d) {
            lights[at] = lights[at - 1];
            distance[at] = distance[at - 1];
            --at;
        }
        PrecipLight& l = lights[at];
        std::copy(position, position + 3, l.position);
        l.range = range;
        std::copy(color, color + 3, l.color);
        distance[at] = d;
    }
};

} // namespace

PrecipFrame build_precip_frame(const PrecipitationSettings& settings, const PrecipitationInput& input,
                               const FrameParams& frame, PrecipState& state) {
    PrecipFrame out;
    if (!settings.on || settings.max_particles == 0 || settings.density <= 0) {
        return out;
    }
    const float rain = std::clamp(finite(input.rain), 0.0f, 1.0f);
    const float snow = std::clamp(finite(input.snow), 0.0f, 1.0f);
    const float most = settings.density * static_cast<float>(settings.max_particles);
    float rain_count = rain >= kMinIntensity ? rain * most : 0.0f;
    float snow_count = snow >= kMinIntensity ? snow * most : 0.0f;
    if (rain_count < 1.0f) {
        rain_count = 0;
    }
    if (snow_count < 1.0f) {
        snow_count = 0;
    }
    if (rain_count == 0 && snow_count == 0) {
        return out;
    }

    // The projection: the size of a pixel in the world.
    out.orthographic = std::fabs(frame.projection.m[3][3]) > 0.5f;
    const float height = static_cast<float>(std::max(input.screen_height, 1u));
    const float tan_y = std::fabs(frame.projection.m[1][1]) > 1e-6f ? 1.0f / frame.projection.m[1][1] : 1.0f;
    if (out.orthographic) {
        out.pixel_constant = 2.0f * std::fabs(tan_y) / height;
    } else {
        out.pixel_per_depth = 2.0f * std::fabs(tan_y) / height;
    }
    // Far bands: perspective views only (an axis view of the editor has no depth to fill).
    if (!out.orthographic) {
        out.far_layers = std::min(settings.far_layers, 8u);
        const float share = std::min(settings.density, 1.0f);
        out.rain_level = rain_count > 0 ? rain * share : 0.0f;
        out.snow_level = snow_count > 0 ? snow * share : 0.0f;
    }

    // The grid of cells around the focus. Which cells are drawn follows the focus; what a cell
    // holds never does (precip.vert hashes the cell's own numbers).
    const Vec3 focus = input.focus;
    out.focus = focus;
    out.cell_size = kPrecipCellMetres * kM;
    out.box_height = kPrecipHeightMetres * kM;
    // The bottom is the focus' height rounded to a step, less 6 m: it only changes when the focus
    // crosses a step of height, never with the camera's distance or angle.
    constexpr float kStep = kPrecipBottomStepMetres * kM;
    out.box_bottom = std::floor(focus.z / kStep + 0.5f) * kStep - kPrecipBelowMetres * kM;
    const std::int32_t cx = static_cast<std::int32_t>(std::floor(focus.x / out.cell_size));
    const std::int32_t cy = static_cast<std::int32_t>(std::floor(focus.y / out.cell_size));
    out.grid_x = cx - kPrecipCellRadius;
    out.grid_y = cy - kPrecipCellRadius;
    out.fade_end = static_cast<float>(kPrecipCellRadius) * out.cell_size;
    out.fade_start = 0.65f * out.fade_end;
    // `max_particles` is a density: 65536 is one flake a cubic metre, so a cell of 8 x 8 x 24 m holds
    // 1536 of them at Ultra in heavy snow. Rain is a quarter of that (a streak is bigger).
    constexpr float kCellVolume = kPrecipCellMetres * kPrecipCellMetres * kPrecipHeightMetres;
    constexpr float kPerCell = kCellVolume / kPrecipVolumeUnit;
    out.detailed = settings.detailed_rain && rain_count > 0 && !out.orthographic;
    if (out.detailed) {
        out.streak_seconds = kDetailedStreakSeconds;
        out.rain_width = kDetailedRainWidth;
        out.rain_alpha = 0.62f;
        // Thin streaks: the far ones are a haze that the far bands and the veil give.
        out.thin_near = 22.0f * kM;
        out.thin_least = 0.2f;
        const float gap = (length(frame.eye - focus) - out.fade_end) / kM; // from the eye to the box
        const float t = std::clamp((gap - 4.0f) / 14.0f, 0.0f, 1.0f);
        out.near_bands = t * t * (3.0f - 2.0f * t);
    }
    out.rain_per_cell = rain_count * kPerCell * (out.detailed ? kDetailedRainShare : kRainVolumeShare);
    out.snow_per_cell = snow_count * kPerCell;
    out.snow_instances = 0;
    out.rain_instances = 0;

    // Motion: rain falls fast and slants with the wind; snow falls slowly and is carried by it.
    const double time = std::isfinite(input.time) ? input.time : 0.0;
    const float wind_x = finite(input.wind_x), wind_y = finite(input.wind_y);
    float vx, vy;
    drift(wind_x, wind_y, kRainWindShare, kMaxRainSlant * kRainFallSpeed, vx, vy);
    out.rain_velocity = {vx, vy, -kRainFallSpeed * kM};
    drift(wind_x, wind_y, kSnowWindShare, kMaxSnowDrift, vx, vy);
    out.snow_velocity = {vx, vy, -kSnowFallSpeed * kM};
    // The particles' displacement follows the clock and the wind: added up frame by frame, so a
    // wind that changes bends their paths. The first frame starts from velocity * time, so that a
    // picture at a given time has a given look. A clock that runs back adds nothing.
    const double size[3] = {out.cell_size, out.cell_size, out.box_height};
    if (!state.started) {
        for (double* d : {state.rain, state.snow}) {
            d[0] = d[1] = d[2] = 0;
        }
        advance(state.rain, out.rain_velocity, time, size);
        advance(state.snow, out.snow_velocity, time, size);
        state.started = true;
    } else {
        const double dt = std::clamp(time - state.last_time, 0.0, 1.0);
        advance(state.rain, out.rain_velocity, dt, size);
        advance(state.snow, out.snow_velocity, dt, size);
    }
    state.last_time = time;
    out.rain_phase = {static_cast<float>(state.rain[0]), static_cast<float>(state.rain[1]),
                      static_cast<float>(state.rain[2])};
    out.snow_phase = {static_cast<float>(state.snow[0]), static_cast<float>(state.snow[1]),
                      static_cast<float>(state.snow[2])};
    out.time = static_cast<float>(std::fmod(time, kTimeWrap));
    if (out.time < 0) {
        out.time += static_cast<float>(kTimeWrap);
    }

    out.rain_count = rain_count;
    out.snow_count = snow_count;
    // The cells to draw: those that can be seen. A cell is drawn when its box meets the view
    // frustum and its nearest point is inside the fade; a far cell is thinned. Which particles a
    // cell has never changes, only whether they are drawn.
    const Mat4 clip = frame.projection * frame.view;
    float planes[5][4];
    for (int k = 0; k < 4; ++k) { // left, right, bottom, top, then the near plane
        const float sign = (k & 1) ? -1.0f : 1.0f;
        const int axis = k / 2;
        for (int c = 0; c < 4; ++c) {
            planes[k][c] = clip.m[3][c] + sign * clip.m[axis][c];
        }
    }
    for (int c = 0; c < 4; ++c) {
        planes[4][c] = clip.m[3][c] - clip.m[2][c]; // depth <= w
    }
    const float margin = 1.0f * kM; // sway, a flake's size
    const std::uint32_t side = 2 * kPrecipCellRadius + 1;
    std::uint32_t rain_first = 0, snow_first = 0;
    for (std::uint32_t i = 0; i < side * side; ++i) {
        const float cell_x = static_cast<float>(out.grid_x + static_cast<std::int32_t>(i % side));
        const float cell_y = static_cast<float>(out.grid_y + static_cast<std::int32_t>(i / side));
        const float x0 = cell_x * out.cell_size, y0 = cell_y * out.cell_size;
        const float x1 = x0 + out.cell_size, y1 = y0 + out.cell_size;
        // Inside the fade circle (on the ground) at all?
        const float nx = std::clamp(focus.x, x0, x1) - focus.x, ny = std::clamp(focus.y, y0, y1) - focus.y;
        if (nx * nx + ny * ny >= out.fade_end * out.fade_end) {
            continue;
        }
        // Inside the view frustum? The box of the cell, a little larger, against its planes.
        const float lo[3] = {x0 - margin, y0 - margin, out.box_bottom - margin};
        const float hi[3] = {x1 + margin, y1 + margin, out.box_bottom + out.box_height + margin};
        bool seen = true;
        for (const auto& plane : planes) {
            const float px = plane[0] > 0 ? hi[0] : lo[0], py = plane[1] > 0 ? hi[1] : lo[1],
                        pz = plane[2] > 0 ? hi[2] : lo[2];
            if (plane[0] * px + plane[1] * py + plane[2] * pz + plane[3] < 0) {
                seen = false;
                break;
            }
        }
        if (!seen) {
            continue;
        }
        // Thinning: sub-pixel far particles are not worth drawing; the share goes down smoothly
        // with the distance of the cell's middle from the eye.
        const Vec3 middle{x0 + 0.5f * out.cell_size, y0 + 0.5f * out.cell_size,
                          out.box_bottom + 0.5f * out.box_height};
        const float eye_distance = std::max(length(middle - frame.eye), 1.0f);
        const float rain_thin = std::clamp(out.thin_near / eye_distance, out.thin_least, 1.0f);
        const float snow_ratio = out.snow_thin_near / eye_distance;
        const float snow_thin = std::clamp(snow_ratio * snow_ratio, out.snow_thin_least, 1.0f);
        const auto add = [&](float per_cell, float thin, std::array<PrecipCell, kPrecipMaxCells>& list,
                             std::uint32_t& count, std::uint32_t& first) {
            const float in_cell = per_cell * thin;
            if (in_cell < 0.02f) {
                return;
            }
            list[count++] = PrecipCell{cell_x, cell_y, static_cast<float>(first), in_cell};
            first += static_cast<std::uint32_t>(std::ceil(in_cell));
        };
        add(out.rain_per_cell, rain_thin, out.rain_cells, out.rain_cell_count, rain_first);
        add(out.snow_per_cell, snow_thin, out.snow_cells, out.snow_cell_count, snow_first);
    }
    out.rain_instances = rain_first;
    out.snow_instances = snow_first;
    if (settings.splashes && out.rain_instances > 0 && !out.orthographic) {
        out.splash_cell = kSplashCellMetres * kM;
        out.splash_chance = kSplashChance * rain * std::min(settings.density, 1.0f);
        out.splash_side = kSplashCellsPerSide;
        std::uint32_t slots = kSplashSlots;
        if (out.detailed) {
            std::size_t step = 0;
            while (step < std::size(kDetailedSplashCellReach) &&
                   length(frame.eye - focus) > kDetailedSplashCellReach[step] * kM) {
                ++step;
            }
            out.splash_cell = kDetailedSplashCellMetres[step] * kM;
            out.splash_side = kDetailedSplashCellsPerSide;
            out.splash_seconds = kDetailedSplashSeconds;
            out.splash_size = kDetailedSplashSize;
            out.splash_alpha = 1.0f;
            slots =
                std::clamp(static_cast<std::uint32_t>(static_cast<float>(kDetailedSplashSlots) *
                                                      static_cast<float>(settings.max_particles) / 49152.0f),
                           4u, 40u);
        }
        out.splash_instances = out.splash_side * out.splash_side * slots;
    }

    // Light: the sun and the sky as the frame has them (as FireEffects::set_sky), then the nearest
    // few lights that can glow in the drops.
    out.ambient = frame.sky_ambient;
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            out.sun_direction = normalize(frame.lights[i].direction);
            out.sun_color = frame.lights[i].color;
            break;
        }
    }
    Nearest nearest;
    const float reach = out.fade_end * 1.2f;
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        const Light& l = frame.lights[i];
        if (l.type == Light::Type::Directional) {
            continue;
        }
        const float position[3] = {l.position.x, l.position.y, l.position.z};
        const float color[3] = {l.color.x, l.color.y, l.color.z};
        nearest.offer(position, l.range, color, focus, reach);
    }
    const float lamp_strength = std::clamp(finite(input.lamp_strength), 0.0f, 1.0f);
    if (lamp_strength > 0.01f) {
        for (const LampGpu& lamp : input.lamps) {
            const float color[3] = {lamp.color[0] * lamp_strength, lamp.color[1] * lamp_strength,
                                    lamp.color[2] * lamp_strength};
            nearest.offer(lamp.position, lamp.range, color, focus, reach);
        }
    }
    out.lights = nearest.lights;
    out.light_count = nearest.count;
    return out;
}

} // namespace oe::render

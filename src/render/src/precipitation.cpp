#include "oe/render/precipitation.hpp"

#include "oe/render/lights.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

namespace {

constexpr float kM = kUnitsPerMetre;
constexpr float kMinIntensity = 0.004f;  // below this nothing is drawn
constexpr double kTimeWrap = 600.0;      // seconds; precip.vert's frequencies are whole turns of it
constexpr float kBottomBelowFocus = 4.0f; // m: the box reaches this far under the focus (hills, steps)

float finite(float v) {
    return std::isfinite(v) ? v : 0.0f;
}

// The part of velocity * time the lattice has moved: small numbers whatever the run time.
float phase(float velocity, float size, double time) {
    if (size <= 0) {
        return 0;
    }
    return static_cast<float>(std::fmod(static_cast<double>(velocity) * time, static_cast<double>(size)));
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
                               const FrameParams& frame) {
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

    // The box: wider and taller the farther the camera is, so that a distant view is still
    // covered, but bounded so that the particles stay dense enough.
    const Vec3 focus = input.focus;
    const float distance = std::max(length(frame.eye - focus), 1.0f);
    // Sizes move in steps of 4 m: a new size moves every drop once (the field is random, so a step
    // is not seen), and a smooth change would drag the whole field along while the camera zooms.
    const float step = 4.0f * kM;
    const float half = std::round(std::clamp(distance * 0.6f, 22.0f * kM, 60.0f * kM) / step) * step;
    const float top = std::round(std::clamp(distance * 0.45f, 10.0f * kM, 35.0f * kM) / step) * step;
    out.focus = focus;
    out.half_extent = half;
    out.box_size = {2 * half, 2 * half, top + kBottomBelowFocus * kM};
    out.box_origin = {focus.x - half, focus.y - half, focus.z - kBottomBelowFocus * kM};

    // Motion: rain falls fast and slants with the wind; snow falls slowly and is carried by it.
    const double time = std::isfinite(input.time) ? input.time : 0.0;
    const float wind_x = finite(input.wind_x), wind_y = finite(input.wind_y);
    float vx, vy;
    drift(wind_x, wind_y, kRainWindShare, kMaxRainSlant * kRainFallSpeed, vx, vy);
    out.rain_velocity = {vx, vy, -kRainFallSpeed * kM};
    drift(wind_x, wind_y, kSnowWindShare, kMaxSnowDrift, vx, vy);
    out.snow_velocity = {vx, vy, -kSnowFallSpeed * kM};
    auto lattice_phase = [&](Vec3 velocity) {
        return Vec3{phase(velocity.x, out.box_size.x, time), phase(velocity.y, out.box_size.y, time),
                    phase(velocity.z, out.box_size.z, time)};
    };
    out.rain_phase = lattice_phase(out.rain_velocity);
    out.snow_phase = lattice_phase(out.snow_velocity);
    out.time = static_cast<float>(std::fmod(time, kTimeWrap));
    if (out.time < 0) {
        out.time += static_cast<float>(kTimeWrap);
    }

    out.rain_count = rain_count;
    out.snow_count = snow_count;
    out.rain_instances = static_cast<std::uint32_t>(std::ceil(rain_count));
    out.snow_instances = static_cast<std::uint32_t>(std::ceil(snow_count));
    if (settings.splashes && out.rain_instances > 0 && !out.orthographic) {
        out.splash_count =
            std::min(rain_count * kSplashShare, static_cast<float>(settings.max_particles) * 0.25f);
        out.splash_instances = static_cast<std::uint32_t>(std::ceil(out.splash_count));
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
    const float reach = half * 1.2f;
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

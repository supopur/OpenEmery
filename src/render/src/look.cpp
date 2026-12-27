#include "oe/render/look.hpp"

#include "oe/render/frame.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

namespace {

using model::LookParam;
constexpr double kDay = 86400.0;

struct Span {
    std::size_t from, to;
    float t;
};

// The two keys around `seconds`, over midnight too.
template <class Keys> Span span_at(const Keys& keys, double seconds) {
    double day = std::fmod(seconds, kDay);
    day = day < 0 ? day + kDay : day;
    std::size_t next = 0;
    while (next < keys.size() && keys[next].seconds <= day) {
        ++next;
    }
    const std::size_t to = next % keys.size();
    const std::size_t from = (next + keys.size() - 1) % keys.size();
    double length = keys[to].seconds - keys[from].seconds;
    length = length <= 0 ? length + kDay : length;
    double along = day - keys[from].seconds;
    along = along < 0 ? along + kDay : along;
    return {from, to, static_cast<float>(std::clamp(along / length, 0.0, 1.0))};
}

float mix(float a, float b, float t) {
    return a + (b - a) * t;
}

Vec3 rgb(const model::LookValue& v) {
    return {v[0], v[1], v[2]};
}

Vec3 times(const Vec3& a, const Vec3& b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

float luma(const Vec3& c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}

} // namespace

model::LookValues evaluate_look(const model::Look& look, const LookMoment& moment) {
    model::LookValues out;
    for (std::size_t i = 0; i < model::kLookParams; ++i) {
        const auto& keys = look.base[i].keys;
        if (!keys.empty()) {
            const Span s = span_at(keys, moment.seconds);
            for (std::size_t c = 0; c < 3; ++c) {
                out.v[i][c] = mix(keys[s.from].value[c], keys[s.to].value[c], s.t);
            }
        }
    }
    // Storm over rain: a storm's values win as it grows.
    const float amounts[model::kLookWeathers] = {moment.rain, moment.storm, moment.snow};
    for (std::size_t w = 0; w < model::kLookWeathers; ++w) {
        const float amount = std::clamp(amounts[w], 0.0f, 1.0f);
        if (amount <= 0) {
            continue;
        }
        for (std::size_t i = 0; i < model::kLookParams; ++i) {
            if (const auto& target = look.weather[w][i]) {
                if (static_cast<LookParam>(i) == LookParam::Curve) {
                    if (amount >= 0.5f) out.v[i] = *target; // a choice does not blend
                    continue;
                }
                for (std::size_t c = 0; c < 3; ++c) {
                    out.v[i][c] = mix(out.v[i][c], (*target)[c], amount);
                }
            }
        }
    }
    for (const model::LookOverride& o : moment.overrides) {
        const std::size_t i = o.param;
        const float weight = i < model::kLookParams ? o.weight_at(moment.sim_time) : 0.0f;
        if (weight <= 0) continue;
        const model::LookValue value = o.value_at(moment.sim_time);
        if (static_cast<LookParam>(i) == LookParam::Curve) {
            if (weight >= 0.5f) out.v[i] = o.to;
            continue;
        }
        for (std::size_t c = 0; c < 3; ++c) {
            out.v[i][c] = mix(out.v[i][c], value[c], weight);
        }
    }
    // The curve is a choice, not a quantity: the earlier key's holds until the next.
    const auto curve = static_cast<std::size_t>(LookParam::Curve);
    out.v[curve][0] = std::floor(out.v[curve][0] + 0.001f);
    return out;
}

LookLutMix path_mix_at(std::span<const model::LookLut> paths, double seconds) {
    if (paths.empty()) {
        return {};
    }
    const Span s = span_at(paths, seconds);
    return {paths[s.from].path, paths[s.to].path, s.t};
}

LookLutMix lut_at(const model::Look& look, double seconds) {
    return path_mix_at(look.luts, seconds);
}

float auto_exposure(const model::LookValues& values, const FrameParams& frame) {
    const float strength = values.number(LookParam::AutoExposure);
    if (strength <= 0 || !frame.daylight_on) {
        return 0;
    }
    // What lights a surface that half faces the sun.
    const Vec3 away = frame.daylight[2], sunlit = frame.daylight[kDaylightColumns - 1];
    const float light = std::max(0.5f * (luma(away) + luma(sunlit)), 1e-4f);
    const float stops = std::log2(values.number(LookParam::AutoKey) / light) * strength;
    const float low = values.number(LookParam::AutoMin);
    return std::clamp(stops, low, std::max(values.number(LookParam::AutoMax), low));
}

void apply_look(const model::LookValues& values, FrameParams& frame) {
    frame.look = {};
    if (values == model::LookValues{}) {
        return;
    }
    const auto n = [&](LookParam p) { return values.number(p); };
    const auto c = [&](LookParam p) { return rgb(values.color(p)); };

    const float stops = n(LookParam::Exposure) + auto_exposure(values, frame);

    // The map's own light with less of its colour cast, as bright as before.
    const float natural = std::clamp(n(LookParam::NaturalLight), 0.0f, 1.0f);
    const auto calm = [&](const Vec3& light) {
        const float y = luma(light);
        return light * (1.0f - natural) + Vec3{y, y, y} * natural;
    };
    if (natural > 0) {
        for (std::uint32_t i = 0; frame.daylight_on && i < kDaylightColumns; ++i) {
            frame.daylight[i] = calm(frame.daylight[i]);
        }
        for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
            if (frame.lights[i].type == Light::Type::Directional) {
                frame.lights[i].color = calm(frame.lights[i].color);
                break;
            }
        }
        frame.sky_ambient = calm(frame.sky_ambient);
        frame.ground_ambient = calm(frame.ground_ambient);
    }

    const Vec3 sun = c(LookParam::SunColor) * n(LookParam::SunStrength);
    const Vec3 sky = c(LookParam::SkyColor) * n(LookParam::SkyStrength);
    const Vec3 bounce = c(LookParam::BounceColor) * n(LookParam::BounceStrength);
    if (frame.daylight_on) {
        // Column 2 is the light away from the sun: the sky's share of every column.
        const Vec3 base = frame.daylight[2];
        for (std::uint32_t i = 0; i < kDaylightColumns; ++i) {
            const Vec3 all = frame.daylight[i];
            const Vec3 ambient{std::min(all.x, base.x), std::min(all.y, base.y), std::min(all.z, base.z)};
            const Vec3 direct = all - ambient;
            // Column 1 is what lights from below.
            frame.daylight[i] = times(ambient, i == 1 ? bounce : sky) + times(direct, sun);
        }
    }
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            frame.lights[i].color = times(frame.lights[i].color, sun);
            break;
        }
    }
    frame.sky_ambient = times(frame.sky_ambient, sky);
    frame.ground_ambient = times(frame.ground_ambient, bounce);
    frame.background = times(frame.background, c(LookParam::BackgroundColor));
    frame.exposure *= std::exp2(stops);
    frame.bloom *= n(LookParam::Bloom);

    LookFrame& out = frame.look;
    out.enabled = true;
    auto& b = out.block;
    const auto put = [&](std::size_t at, const Vec3& v, float w) { b[at] = {v.x, v.y, v.z, w}; };
    put(0, c(LookParam::Lift), n(LookParam::Saturation));
    put(1, c(LookParam::Gamma), n(LookParam::Contrast));
    put(2, c(LookParam::Gain), n(LookParam::Pivot));
    put(3, c(LookParam::ShadowTint), n(LookParam::Vibrance));
    put(4, c(LookParam::HighlightTint), n(LookParam::SplitBalance));
    b[5] = {n(LookParam::Temperature), n(LookParam::Tint), n(LookParam::Curve), 0 /* lut */};
    b[6] = {n(LookParam::BlackPoint), n(LookParam::WhitePoint), n(LookParam::Vignette),
            n(LookParam::VignetteSize)};
    b[7] = {n(LookParam::Sharpen), n(LookParam::Grain), n(LookParam::ContactShadows), 0 /* lut mix */};
    put(8, c(LookParam::HazeColor), n(LookParam::HazeAmount));
    put(9, times(c(LookParam::HazeColor), c(LookParam::HazeSunColor)), n(LookParam::HazeStart));
    b[10] = {n(LookParam::HazeDistance), n(LookParam::HazeHeight), n(LookParam::HazeGround),
             static_cast<float>(std::fmod(frame.time, 64.0))}; // the grain's seed
    b[11] = {n(LookParam::CloudStrength), n(LookParam::CloudCoverage), n(LookParam::CloudScale),
             n(LookParam::CloudSoftness)};

    // Haze and cloud shadows are as bright and as coloured as the time of day.
    if (frame.daylight_on) {
        const Vec3 mid = frame.daylight[5];
        for (std::size_t at = 8; at <= 9; ++at) {
            b[at][0] *= mid.x;
            b[at][1] *= mid.y;
            b[at][2] *= mid.z;
        }
        const float sunlight = luma(frame.daylight[kDaylightColumns - 1]) - luma(frame.daylight[2]);
        b[11][0] *= std::clamp(sunlight / 0.3f, 0.0f, 1.0f); // no cloud shadows at night
    }

    // The camera, to find where in the world a pixel is: its axes scaled so that a pixel at (x, y)
    // of -1..1 looks along forward + x * right + y * up. An orthographic camera (the editor's side
    // views) has no such rays: no haze or clouds there.
    Vec3 to_sun{0.4f, 0.3f, 0.85f};
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            to_sun = frame.lights[i].direction * -1.0f;
            break;
        }
    }
    const auto& v = frame.view.m;
    const float px = frame.projection.m[0][0], py = frame.projection.m[1][1];
    const double t = std::fmod(frame.time, 100000.0);
    b[12] = {frame.eye.x, frame.eye.y, frame.eye.z, static_cast<float>(t * n(LookParam::CloudSpeedX))};
    b[13] = {v[0][0] / px, v[0][1] / px, v[0][2] / px,
             static_cast<float>(t * n(LookParam::CloudSpeedY))};
    b[14] = {v[1][0] / py, v[1][1] / py, v[1][2] / py, n(LookParam::Calm)};
    b[15] = {-v[2][0], -v[2][1], -v[2][2], n(LookParam::Foliage)};
    b[16] = {to_sun.x, to_sun.y, to_sun.z, 0};
    if (frame.projection.m[3][3] != 0) {
        b[8][3] = 0;
        b[11][0] = 0;
    }
}

} // namespace oe::render

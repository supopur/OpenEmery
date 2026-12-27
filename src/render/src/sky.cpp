#include "oe/render/sky.hpp"

#include "oe/render/frame.hpp"
#include "oe/render/look.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace oe::render {

namespace {

using model::LookParam;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kRadians = kPi / 180.0f;

// The air, in kilometres. shaders/sky.glsl has the same numbers.
constexpr float kPlanet = 6360, kTop = 70, kRayleighHeight = 8, kMieHeight = 1.2f;
constexpr Vec3 kRayleigh{0.0058f, 0.01356f, 0.0331f};
constexpr Vec3 kOzone{0.00975f, 0.0282f, 0.0013f}; // of the whole layer, straight up
constexpr float kMie = 0.007f;
constexpr float kSpread = 0.05f; // light scattered more than once, as if from everywhere
// Three colours stand for the whole spectrum, which leaves low skies greener than they are.
constexpr Vec3 kWhite{1.07f, 0.96f, 1.05f};
constexpr int kSkySteps = 12;

float luma(const Vec3& c) {
    return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
}
Vec3 times(const Vec3& a, const Vec3& b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
Vec3 mix(const Vec3& a, const Vec3& b, float t) {
    return a * (1.0f - t) + b * t;
}
float smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
Vec3 unit(const Vec3& v, const Vec3& otherwise) {
    const float n = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    return n > 1e-6f && std::isfinite(n) ? v * (1.0f / n) : otherwise;
}
Vec3 attenuation(const Vec3& depth) {
    return {std::exp(-depth.x), std::exp(-depth.y), std::exp(-depth.z)};
}
// The hue alone: as bright as grey of 1.
Vec3 hue_of(const Vec3& c) {
    const float y = luma(c);
    return y > 1e-6f ? c * (1.0f / y) : Vec3{1, 1, 1};
}

// How much air lies on the way out, in units of what lies straight up (an approximation of Chapman's
// function). `x`: the distance from the planet's middle in scale heights.
float air_mass(float x, float mu) {
    const float c = std::sqrt(0.5f * kPi * x);
    if (mu >= 0) {
        return c / ((c - 1) * mu + 1);
    }
    const float low = x * std::sqrt(std::max(1 - mu * mu, 0.0f));
    return 2 * std::sqrt(0.5f * kPi * low) * std::exp(std::min(x - low, 50.0f)) - c / ((c - 1) * -mu + 1);
}

Vec3 sun_depth(float height, float mu, float haze) {
    const float r = std::exp(-height / kRayleighHeight) * kRayleighHeight *
                    air_mass((kPlanet + height) / kRayleighHeight, mu);
    const float m =
        std::exp(-height / kMieHeight) * kMieHeight * air_mass((kPlanet + height) / kMieHeight, mu);
    const float o = air_mass((kPlanet + std::max(height, 20.0f)) / kRayleighHeight, mu);
    return kRayleigh * r + kOzone * o + Vec3{1, 1, 1} * (1.1f * kMie * haze * m);
}

} // namespace

Vec3 sun_transmittance(const Vec3& sun, float haze, float height) {
    return attenuation(sun_depth(height, sun.z, haze));
}

Vec3 clear_sky(const Vec3& dir, const Vec3& sun, float haze) {
    const float mu = std::max(dir.z, 0.0f);
    const float r0 = kPlanet + 0.1f;
    const float reach = (2 * r0 * kTop + kTop * kTop) /
                        (r0 * mu + std::sqrt(r0 * r0 * mu * mu + 2 * r0 * kTop + kTop * kTop));
    const float c = dir.x * sun.x + dir.y * sun.y + mu * sun.z;
    const float rayleigh = 3.0f / (16.0f * kPi) * (1 + c * c);
    constexpr float g = 0.76f;
    const float mie = 3.0f / (8.0f * kPi) * (1 - g * g) * (1 + c * c) /
                      ((2 + g * g) * std::pow(1 + g * g - 2 * g * c, 1.5f));
    Vec3 light{}, seen{}; // seen: the optical depth up to here
    for (int i = 0; i < kSkySteps; ++i) {
        const float a = static_cast<float>(i) / kSkySteps, b = static_cast<float>(i + 1) / kSkySteps;
        const float t = reach * 0.25f * (a + b) * (a + b), dt = reach * (b * b - a * a);
        const float rise = 2 * r0 * mu * t + t * t;
        const float radius = std::sqrt(r0 * r0 + rise);
        const float height = 0.1f + rise / (r0 + radius);
        const float to_sun = (t * (dir.x * sun.x + dir.y * sun.y) + (r0 + t * mu) * sun.z) / radius;
        const float dr = std::exp(-height / kRayleighHeight) * dt,
                    dm = std::exp(-height / kMieHeight) * dt * haze;
        const Vec3 step = kRayleigh * dr + Vec3{1, 1, 1} * (1.1f * kMie * dm);
        const Vec3 way = seen + step * 0.5f;
        const Vec3 sunward = sun_depth(height, to_sun, haze);
        const Vec3 direct = attenuation(way + sunward), spread = attenuation(way * 0.6f + sunward * 0.25f);
        light = light + times(direct, kRayleigh * (dr * rayleigh) + Vec3{1, 1, 1} * (kMie * dm * mie)) +
                times(spread, kRayleigh * dr + Vec3{1, 1, 1} * (kMie * dm)) * kSpread;
        seen = seen + step;
    }
    return times(light, kWhite);
}

float sun_elevation(double seconds, double sunrise, double sunset, float noon_height) {
    constexpr double kDay = 86400.0;
    const auto wrap = [](double t) {
        t = std::fmod(t, kDay);
        return t < 0 ? t + kDay : t;
    };
    const double day = std::clamp(wrap(sunset - sunrise), 3600.0, kDay - 3600.0);
    const double since = wrap(seconds - sunrise);
    if (since < day) {
        return noon_height * static_cast<float>(std::sin(std::numbers::pi * since / day));
    }
    return -40.0f * static_cast<float>(std::sin(std::numbers::pi * (since - day) / (kDay - day)));
}

SkyImageMix sky_images_at(const model::Look& look, const LookMoment& moment) {
    SkyImageMix out;
    if (!look.sky_images.empty()) {
        const auto [from, to, t] = path_mix_at(look.sky_images, moment.seconds);
        out = {from, to, t};
    }
    const float amounts[model::kLookWeathers] = {moment.rain, moment.storm, moment.snow};
    for (std::size_t w = 0; w < model::kLookWeathers; ++w) {
        const float amount = std::clamp(amounts[w], 0.0f, 1.0f);
        if (amount > 0 && look.weather_sky_images[w]) {
            out = {out.t < 0.5f ? out.from : out.to, *look.weather_sky_images[w], amount};
        }
    }
    return out;
}

void apply_sky(const model::LookValues& values, FrameParams& frame, const SkyInput& input, SkyCache& cache) {
    frame.sky = {};
    if (input.quality == SkyQuality::Off || values.number(LookParam::Sky) < 0.5f) {
        return;
    }
    const auto n = [&](LookParam p) { return values.number(p); };
    const auto c = [&](LookParam p) {
        const model::LookValue& v = values.color(p);
        return Vec3{v[0], v[1], v[2]};
    };
    SkyFrame& out = frame.sky;
    out.enabled = true;
    out.size = input.quality == SkyQuality::Low ? 256 : input.quality == SkyQuality::Medium ? 512 : 1024;
    out.steps = input.quality == SkyQuality::Low ? 14 : input.quality == SkyQuality::Medium ? 24 : 40;
    out.reflection = n(LookParam::SkyReflection);

    // The sun stands over where the map's light comes from; its height follows the clock. At night the
    // map's light is the moon.
    Vec3 to_light{0.4f, 0.3f, 0.85f};
    Light* direct = nullptr;
    for (std::uint32_t i = 0; i < frame.light_count && i < kMaxLights && !direct; ++i) {
        if (frame.lights[i].type == Light::Type::Directional) {
            direct = &frame.lights[i];
            to_light = direct->direction * -1.0f;
        }
    }
    to_light = unit(to_light, {0, 0, 1});
    const auto hour = [&](LookParam p, double of_map) {
        return n(p) < 0 ? of_map : static_cast<double>(n(p)) * 3600.0;
    };
    const float elevation =
        sun_elevation(input.seconds, hour(LookParam::Sunrise, input.cycle.night_to),
                      hour(LookParam::Sunset, input.cycle.night_from), n(LookParam::SunHeight));
    const float azimuth = std::atan2(to_light.y, to_light.x) + n(LookParam::SunTurn) * kRadians;
    const float flat = std::cos(elevation * kRadians);
    const Vec3 sun{flat * std::cos(azimuth), flat * std::sin(azimuth), std::sin(elevation * kRadians)};
    const float haze = n(LookParam::SkyHaze);

    if (cache.haze != haze || dot(cache.sun, sun) < 0.99999f) {
        cache = {sun, haze, {}, {}};
        float weights = 0;
        constexpr float kHeights[] = {8, 25, 48, 75};
        for (const float height : kHeights) {
            const float z = std::sin(height * kRadians), side = std::cos(height * kRadians);
            for (int k = 0; k < 6; ++k) {
                const float turn = azimuth + static_cast<float>(k) * kPi / 3;
                const Vec3 light = clear_sky({side * std::cos(turn), side * std::sin(turn), z}, sun, haze);
                cache.mean = cache.mean + light * (z * side);
                weights += z * side;
                if (height == kHeights[0]) {
                    cache.horizon = cache.horizon + light * (1.0f / 6);
                }
            }
        }
        cache.mean = cache.mean * (1 / weights);
    }

    const float day = smooth(-9, 2, elevation);
    // The last twilight is too faint to be brought up to a mean of 1: it fades instead.
    const float gain = day / std::max(luma(cache.mean), 2e-4f);
    const float dark = 1 - day;
    const Vec3 tint = c(LookParam::BackgroundColor);
    const Vec3 zenith = times(tint, c(LookParam::ZenithColor)),
               horizon = times(tint, c(LookParam::HorizonColor));
    const Vec3 night = times(Vec3{0.12f, 0.24f, 0.56f}, c(LookParam::NightColor)) * dark;
    const float cover = std::clamp(n(LookParam::CloudCover), 0.0f, 1.0f);
    const float closed = smooth(0.6f, 1.0f, cover); // a grey sky

    // Clouds: lit by the sun, or by the moon once that is brighter, and by the sky around them. Full
    // sunlight on white is many times the blue around it; less than that leaves the clouds their shape.
    const Vec3 lit_by_sun = sun_transmittance(sun, haze, 2.0f) * (gain * 0.8f);
    const Vec3 lit_by_moon = Vec3{0.55f, 0.75f, 1.0f} * (1.6f * dark * n(LookParam::Moon));
    const bool moonlit = luma(lit_by_moon) > luma(lit_by_sun);
    const Vec3 mean = cache.mean * gain + night;
    const Vec3 soft = mix(mean, Vec3{1, 1, 1} * luma(mean), 0.35f + 0.5f * closed);
    const Vec3 city = Vec3{1.0f, 0.52f, 0.22f} * (0.55f * dark * n(LookParam::CityGlow));
    const Vec3 cloud = c(LookParam::CloudColor), shade = c(LookParam::CloudShade);

    auto& b = out.block;
    const auto put = [&](std::size_t at, const Vec3& v, float w) { b[at] = {v.x, v.y, v.z, w}; };
    put(0, sun, n(LookParam::Cirrus));
    put(1, Vec3{1, 1, 1} * gain, n(LookParam::SunGlow));
    put(2, times(moonlit ? lit_by_moon : lit_by_sun, cloud), cover);
    put(3, moonlit ? to_light : sun, n(LookParam::CloudDensity));
    put(4, times(soft, cloud) * 1.5f, n(LookParam::CloudDetail));
    put(5, times(times(soft, cloud) * (0.95f - 0.35f * closed) + city * 0.35f, shade),
        1 / std::max(n(LookParam::SkyCloudScale), 0.05f));
    put(6, zenith, haze);
    put(7, horizon, n(LookParam::Stars) * dark * dark);
    put(8, night, static_cast<float>(std::fmod(frame.time, 100000.0)));
    put(9, to_light, 0.0085f * n(LookParam::MoonSize));
    put(10, Vec3{1.0f, 0.97f, 0.9f} * (5.0f * dark * n(LookParam::Moon)), n(LookParam::MoonPhase));
    put(11, city, 0.0065f * n(LookParam::SunSize));
    constexpr double kKilometres = 1e-4; // the clouds are much higher than their shadows' speed suggests
    const double clock = std::fmod(frame.time, 100000.0);
    b[12] = {static_cast<float>(clock * n(LookParam::CloudSpeedX) * kKilometres),
             static_cast<float>(clock * n(LookParam::CloudSpeedY) * kKilometres),
             static_cast<float>(clock * 0.0008), static_cast<float>(out.steps)};

    const auto usable = [](const SkyImage* image) {
        return image && image->texture != 0xffffffff && luma(image->mean) > 0;
    };
    const float expected = 2.2f * day + 0.4f * dark; // the drawn sky's mean, with its bright clouds
    const auto image_gain = [&](const SkyImage* image) {
        return usable(image) ? expected * n(LookParam::ImageBrightness) / luma(image->mean) : 0.0f;
    };
    const float from = usable(input.image_from) ? 1.0f : 0.0f, to = usable(input.image_to) ? 1.0f : 0.0f;
    out.image_from = from > 0 ? input.image_from->texture : 0xffffffff;
    out.image_to = to > 0 ? input.image_to->texture : 0xffffffff;
    b[13] = {std::clamp(input.image_mix, 0.0f, 1.0f), from, to, n(LookParam::ImageTurn) / 360.0f};
    b[14] = {image_gain(input.image_from), image_gain(input.image_to), 0, 0};

    // How bright all of this is: what the map's light gives a surface that only sees the sky.
    out.strength = 0.62f * luma(frame.sky_ambient) * n(LookParam::SkyBrightness);

    // The horizon is what fog and distance fade into. Fog weather brings its own colour.
    const bool foggy = frame.fog_end < 1e20f;
    const Vec3 clear = times(cache.horizon * gain + night + city * 0.5f, horizon);
    const Vec3 grey{b[5].x * 1.15f, b[5].y * 1.15f, b[5].z * 1.15f};
    Vec3 edge = mix(clear, grey, 0.75f * cover);
    Vec3 above = mix(times(mean, zenith), times(soft, cloud) * 0.9f, cover);
    const auto image_colour = [&](const SkyImage* image, const Vec3& drawn) {
        return usable(image) ? image->mean * image_gain(image) : drawn;
    };
    const float t = b[13].x;
    edge = mix(image_colour(input.image_from, edge), image_colour(input.image_to, edge), t);
    above = mix(image_colour(input.image_from, above), image_colour(input.image_to, above), t);
    if (!foggy) {
        frame.background = edge * out.strength;
    } else {
        b[14].z = smooth(1.0f, 0.3f, std::clamp(frame.fog_end / 60000.0f, 0.0f, 1.0f));
    }
    put(15, foggy ? frame.background * (1 / std::max(out.strength, 1e-5f)) : edge, 0);

    // The camera, as render::apply_look has it.
    const auto& v = frame.view.m;
    const float px = frame.projection.m[0][0], py = frame.projection.m[1][1];
    b[16] = {-v[2][0], -v[2][1], -v[2][2], 0};
    b[17] = {v[0][0] / px, v[0][1] / px, v[0][2] / px, 0};
    b[18] = {v[1][0] / py, v[1][1] / py, v[1][2] / py, 0};
    // The sun's disc, as white as the air leaves it.
    put(19, sun_transmittance(sun, haze, 0.1f) * (60.0f * day), 0);

    // The light: only its colour, how bright it is stays the map's and the look's business.
    const float light = std::clamp(n(LookParam::SkyLight), 0.0f, 1.0f);
    if (light <= 0) {
        return;
    }
    const Vec3 fill = mix({1, 1, 1}, hue_of(above), light);
    // Low sun is redder than noon's, which counts as white; the map often says so already: half.
    const Vec3 warm = mix({1, 1, 1}, hue_of(sun_transmittance(sun, haze, 0.1f)),
                          0.5f * light * day * smooth(-1, 4, elevation));
    // A closed cloud cover takes the sun. Rain and storm have done that themselves by their amount.
    const float hidden = 0.8f * light * std::max(closed - std::clamp(frame.overcast, 0.0f, 1.0f), 0.0f);
    const Vec3 beam = warm * (1 - hidden);
    if (frame.daylight_on) {
        const Vec3 base = frame.daylight[2];
        for (std::uint32_t i = 0; i < kDaylightColumns; ++i) {
            const Vec3 all = frame.daylight[i];
            const Vec3 ambient{std::min(all.x, base.x), std::min(all.y, base.y), std::min(all.z, base.z)};
            // Column 1 is what lights from below: the ground's colour, not the sky's.
            frame.daylight[i] = (i == 1 ? ambient : times(ambient, fill)) + times(all - ambient, beam);
        }
    }
    if (direct) {
        direct->color = times(direct->color, beam);
    }
    frame.sky_ambient = times(frame.sky_ambient, fill);
}

model::Image encode_sky_image(const model::FloatImage& image, Vec3& mean) {
    model::Image out;
    mean = {};
    if (!image.valid() || image.width < 2 || image.height < 2) {
        return out;
    }
    constexpr std::uint32_t kMaxWidth = 2048, kMaxHeight = 1024;
    constexpr float kRange = 8; // the square root of the brightest light kept, sky.glsl has it too
    out.width = std::min(image.width, kMaxWidth);
    out.height = std::min(image.height, kMaxHeight);
    out.rgba.resize(std::size_t{out.width} * out.height * 4);
    // The sun would outweigh all of the sky: first a mean that it hardly moves, then nothing counts for
    // more than a few times that.
    std::vector<Vec3> lights(std::size_t{out.width} * out.height);
    float weights = 0, roots = 0;
    const auto weight_of = [&](std::uint32_t y) {
        const float angle = (static_cast<float>(y) + 0.5f) / static_cast<float>(out.height) * kPi;
        return std::max(std::cos(angle), 0.0f) * std::sin(angle);
    };
    for (std::uint32_t y = 0; y < out.height; ++y) {
        const std::uint32_t y0 = static_cast<std::uint32_t>(std::uint64_t{y} * image.height / out.height);
        const std::uint32_t y1 =
            std::max(y0 + 1, static_cast<std::uint32_t>(std::uint64_t{y + 1} * image.height / out.height));
        const float weight = weight_of(y);
        for (std::uint32_t x = 0; x < out.width; ++x) {
            const std::uint32_t x0 = static_cast<std::uint32_t>(std::uint64_t{x} * image.width / out.width);
            const std::uint32_t x1 =
                std::max(x0 + 1, static_cast<std::uint32_t>(std::uint64_t{x + 1} * image.width / out.width));
            Vec3 sum{};
            for (std::uint32_t j = y0; j < y1; ++j) {
                for (std::uint32_t i = x0; i < x1; ++i) {
                    const float* p = image.rgb.data() + (std::size_t{j} * image.width + i) * 3;
                    const auto good = [](float v) {
                        return std::isfinite(v) ? std::clamp(v, 0.0f, 64.0f) : 0.0f;
                    };
                    sum = sum + Vec3{good(p[0]), good(p[1]), good(p[2])};
                }
            }
            const Vec3 light = sum * (1.0f / static_cast<float>((y1 - y0) * (x1 - x0)));
            lights[std::size_t{y} * out.width + x] = light;
            roots += std::sqrt(luma(light)) * weight;
            weights += weight;
            const Vec3 root{std::sqrt(light.x) / kRange, std::sqrt(light.y) / kRange,
                            std::sqrt(light.z) / kRange};
            const float top = std::max({root.x, root.y, root.z, 1.0f / 255});
            const float shared = std::min(std::ceil(top * 255) / 255, 1.0f);
            std::uint8_t* q = out.rgba.data() + (std::size_t{y} * out.width + x) * 4;
            const float channels[3] = {root.x, root.y, root.z};
            for (std::size_t k = 0; k < 3; ++k) {
                q[k] = static_cast<std::uint8_t>(std::lround(std::min(channels[k] / shared, 1.0f) * 255));
            }
            q[3] = static_cast<std::uint8_t>(std::lround(shared * 255));
        }
    }
    weights = std::max(weights, 1e-6f);
    const float usual = roots / weights, most = std::max(4 * usual * usual, 1e-6f);
    for (std::uint32_t y = 0; y < out.height; ++y) {
        const float weight = weight_of(y);
        for (std::uint32_t x = 0; weight > 0 && x < out.width; ++x) {
            const Vec3& light = lights[std::size_t{y} * out.width + x];
            mean = mean + light * (weight * std::min(most / std::max(luma(light), 1e-6f), 1.0f));
        }
    }
    mean = mean * (1 / weights);
    return out;
}

namespace {

std::uint32_t hash(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}

// Random points, one in each cell of a cube of `cells` a side that repeats.
struct Points {
    std::uint32_t cells;
    std::vector<Vec3> at;
    Points(std::uint32_t count, std::uint32_t seed) : cells(count), at(std::size_t{count} * count * count) {
        for (std::uint32_t i = 0; i < at.size(); ++i) {
            const auto r = [&](std::uint32_t k) {
                return static_cast<float>(hash(i * 3 + k + seed * 7919u) >> 8) / 16777216.0f;
            };
            at[i] = {r(0), r(1), r(2)};
        }
    }
    const Vec3& cell(std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
        return at[(std::size_t{z % cells} * cells + y % cells) * cells + x % cells];
    }
    // 1 at a point, falling to 0 a cell away.
    float near(const Vec3& p) const {
        const auto n = static_cast<float>(cells);
        const float x = p.x * n, y = p.y * n, z = p.z * n;
        const auto ix = static_cast<std::uint32_t>(x), iy = static_cast<std::uint32_t>(y),
                   iz = static_cast<std::uint32_t>(z);
        float best = 1;
        for (std::uint32_t k = 0; k < 27; ++k) {
            const std::uint32_t dx = k % 3, dy = k / 3 % 3, dz = k / 9;
            const Vec3& q = cell(ix + dx + cells - 1, iy + dy + cells - 1, iz + dz + cells - 1);
            const float ax = static_cast<float>(ix + dx) - 1 + q.x - x,
                        ay = static_cast<float>(iy + dy) - 1 + q.y - y,
                        az = static_cast<float>(iz + dz) - 1 + q.z - z;
            best = std::min(best, ax * ax + ay * ay + az * az);
        }
        return 1 - std::sqrt(best);
    }
    // Smooth noise from the cells' first numbers.
    float wave(const Vec3& p) const {
        const auto n = static_cast<float>(cells);
        const float x = p.x * n, y = p.y * n, z = p.z * n;
        const auto ix = static_cast<std::uint32_t>(x), iy = static_cast<std::uint32_t>(y),
                   iz = static_cast<std::uint32_t>(z);
        const auto ease = [](float f) { return f * f * (3 - 2 * f); };
        const float fx = ease(x - static_cast<float>(ix)), fy = ease(y - static_cast<float>(iy)),
                    fz = ease(z - static_cast<float>(iz));
        float sum = 0;
        for (std::uint32_t k = 0; k < 8; ++k) {
            const std::uint32_t dx = k & 1, dy = k >> 1 & 1, dz = k >> 2;
            sum += cell(ix + dx, iy + dy, iz + dz).x * (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy) *
                   (dz ? fz : 1 - fz);
        }
        return sum;
    }
};

} // namespace

std::vector<std::uint8_t> make_cloud_noise() {
    constexpr std::uint32_t n = kCloudNoiseSize;
    constexpr std::size_t count = std::size_t{n} * n * n;
    const Points a(4, 1), b(8, 2), d(16, 3), e(32, 4);
    std::vector<float> shape(count);
    std::vector<std::uint8_t> out(count * 2);
    std::size_t i = 0;
    for (std::uint32_t z = 0; z < n; ++z) {
        for (std::uint32_t y = 0; y < n; ++y) {
            for (std::uint32_t x = 0; x < n; ++x, ++i) {
                const Vec3 p{(static_cast<float>(x) + 0.5f) / n, (static_cast<float>(y) + 0.5f) / n,
                             (static_cast<float>(z) + 0.5f) / n};
                const float fine = d.near(p);
                shape[i] = 0.55f * a.wave(p) + 0.2f * b.wave(p) + 0.45f * a.near(p) + 0.25f * b.near(p) +
                           0.1f * fine;
                const float detail = 0.6f * fine + 0.4f * e.near(p);
                out[i * 2 + 1] =
                    static_cast<std::uint8_t>(std::lround(std::clamp(detail * 1.2f, 0.0f, 1.0f) * 255));
            }
        }
    }
    // Spread evenly: each value becomes its rank.
    const auto [low, high] = std::minmax_element(shape.begin(), shape.end());
    const float from = *low, scale = 4095.0f / std::max(*high - *low, 1e-6f);
    std::vector<std::uint32_t> below(4097);
    const auto bin = [&](float v) { return static_cast<std::size_t>((v - from) * scale); };
    for (const float v : shape) {
        ++below[bin(v) + 1];
    }
    for (std::size_t k = 1; k < below.size(); ++k) {
        below[k] += below[k - 1];
    }
    for (std::size_t k = 0; k < count; ++k) {
        out[k * 2] = static_cast<std::uint8_t>(std::uint64_t{below[bin(shape[k])]} * 255 / count);
    }
    return out;
}

} // namespace oe::render

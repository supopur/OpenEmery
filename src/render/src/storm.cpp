#include "oe/render/storm.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {
namespace {

constexpr float kPi = 3.14159265358979f;
constexpr double kMaxCatchUpSlots = 4; // a longer gap (pause, jump) skips the slots in between

std::uint64_t splitmix(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// 0..1 from a hash and a lane (every random number of a slot has its own lane).
float unit(std::uint64_t h, std::uint32_t lane) {
    const std::uint64_t v = splitmix(h ^ (0xD6E8FEB86659FD93ull * (lane + 1)));
    return static_cast<float>(static_cast<double>(v >> 11) / 9007199254740992.0); // 2^53
}

float lerp(float a, float b, float t) { return a + (b - a) * t; }
float saturate(float x) { return std::clamp(x, 0.0f, 1.0f); }

void give_pulses(Strike& s, std::uint64_t h, const LightningSettings& settings) {
    // One pulse 40%, two 35%, three 25%; they follow each other within about 0.3 s.
    const float p = unit(h, 5);
    s.pulses = p < 0.4f ? 1 : p < 0.75f ? 2 : 3;
    float at = 0;
    for (std::uint32_t i = 0; i < s.pulses; ++i) {
        if (i > 0) {
            at += lerp(0.05f, 0.14f, unit(h, 6 + i));
        }
        s.pulse_at[i] = at;
        s.pulse_amount[i] = i == 0 ? 1.0f : lerp(0.5f, 0.95f, unit(h, 10 + i));
    }
    s.length = at + settings.pulse_rise_seconds + 6.0f * settings.pulse_decay_seconds;
}

} // namespace

Lightning::Lightning(std::uint64_t seed, LightningSettings settings) : seed_(seed), settings_(settings) {}

std::uint64_t Lightning::seed_from(std::string_view text, std::uint64_t salt) {
    std::uint64_t h = 1469598103934665603ull ^ salt;
    for (const char c : text) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ull;
    }
    return h;
}

float Lightning::rate_per_minute(float storm) const {
    if (!(storm > settings_.threshold)) {
        return 0.0f; // also NaN
    }
    const float span = std::max(1.0f - settings_.threshold, 1e-3f);
    return lerp(settings_.rate_low, settings_.rate_high, saturate((storm - settings_.threshold) / span));
}

void Lightning::reset() {
    started_ = false;
    active_.clear();
}

bool Lightning::roll(std::int64_t slot, float chance, Vec3 centre, Strike& out) const {
    const std::uint64_t h = splitmix(seed_ ^ splitmix(static_cast<std::uint64_t>(slot)));
    if (!(unit(h, 0) < chance)) {
        return false;
    }
    Strike s;
    s.start = (static_cast<double>(slot) + static_cast<double>(unit(h, 1))) * settings_.slot_seconds;
    // Area-uniform between the two distances, so most bolts are far, as in life.
    const float lo = settings_.min_distance_m * settings_.min_distance_m;
    const float hi = settings_.max_distance_m * settings_.max_distance_m;
    const float metres = std::sqrt(lerp(lo, hi, unit(h, 2)));
    const float bearing = unit(h, 3) * 2.0f * kPi;
    s.to_strike = {std::cos(bearing), std::sin(bearing), 0};
    s.distance = metres * settings_.units_per_metre;
    s.position = {centre.x + s.to_strike.x * s.distance, centre.y + s.to_strike.y * s.distance, centre.z};
    s.strength = lerp(0.6f, 1.0f, unit(h, 4));
    s.seed = static_cast<std::uint32_t>(h >> 32);
    give_pulses(s, h, settings_);
    out = s;
    return true;
}

std::size_t Lightning::update(double time, float storm, Vec3 centre, std::vector<Strike>* fresh) {
    const double slot_length = std::max<double>(settings_.slot_seconds, 1e-3);
    const auto now_slot = static_cast<std::int64_t>(std::floor(time / slot_length));
    if (!started_ || time < static_cast<double>(next_slot_ - 1) * slot_length ||
        static_cast<double>(now_slot - next_slot_) > kMaxCatchUpSlots) {
        // The first call, a clock that went back, or a long gap: no bolts from the past.
        next_slot_ = now_slot;
        started_ = true;
        active_.clear();
    }
    const float per_minute = rate_per_minute(storm);
    const float chance = std::min(per_minute / 60.0f * static_cast<float>(slot_length), 1.0f);
    std::size_t began = 0;
    // Slot n covers [n, n + 1) slots: roll it as soon as it begins; the bolt's start is inside it.
    for (; next_slot_ <= now_slot; ++next_slot_) {
        Strike s;
        if (chance > 0 && roll(next_slot_, chance, centre, s)) {
            active_.push_back(s);
            if (fresh) {
                fresh->push_back(s);
            }
            ++began;
            ++total_;
        }
    }
    std::erase_if(active_, [time](const Strike& s) { return s.start + s.length < time; });
    return began;
}

float pulse_shape(float seconds, const LightningSettings& settings) noexcept {
    if (seconds <= 0) {
        return 0.0f;
    }
    if (seconds < settings.pulse_rise_seconds) {
        return seconds / settings.pulse_rise_seconds;
    }
    return std::exp(-(seconds - settings.pulse_rise_seconds) / std::max(settings.pulse_decay_seconds, 1e-4f));
}

Strike placed_strike(Vec3 position, Vec3 eye, std::uint32_t seed, const LightningSettings& settings) {
    Strike s;
    s.position = position;
    const float dx = position.x - eye.x, dy = position.y - eye.y;
    s.distance = std::sqrt(dx * dx + dy * dy);
    s.to_strike = s.distance > 1 ? Vec3{dx / s.distance, dy / s.distance, 0} : Vec3{0, 1, 0};
    s.seed = seed;
    give_pulses(s, splitmix(seed), settings);
    return s;
}

Flash strike_flash(const Strike& strike, float seconds, const LightningSettings& settings) {
    Flash out;
    out.to_strike = strike.to_strike;
    if (seconds <= 0 || seconds > strike.length) {
        return out;
    }
    for (std::uint32_t i = 0; i < strike.pulses; ++i) {
        out.amount = std::max(out.amount,
                              strike.pulse_amount[i] * pulse_shape(seconds - strike.pulse_at[i], settings));
    }
    const float span = std::max(settings.max_distance_m - settings.min_distance_m, 1.0f);
    const float remote = saturate((strike.distance / settings.units_per_metre - settings.min_distance_m) / span);
    out.amount = saturate(out.amount * strike.strength * lerp(1.0f, settings.far_strength, remote));
    return out;
}

Flash Lightning::flash(double time) const {
    Flash best;
    for (const Strike& s : active_) {
        const Flash one = strike_flash(s, static_cast<float>(time - s.start), settings_);
        if (one.amount > best.amount) {
            best = one;
        }
    }
    best.amount = saturate(best.amount);
    return best;
}

void apply_flash(FrameParams& frame, const Flash& flash, const StormSettings& settings, const FlashLook& look) {
    const float a = saturate(flash.amount) * saturate(settings.flash_strength);
    if (!settings.flashes || !(a > 1e-3f)) {
        return;
    }
    // How much daylight the scene has: 0 at night, 1 by day (smoothstep of the brightest light).
    float level = 0;
    if (frame.daylight_on) {
        for (const Vec3& c : frame.daylight) {
            level = std::max(level, 0.3f * c.x + 0.59f * c.y + 0.11f * c.z);
        }
    } else if (frame.light_count > 0) {
        const Vec3& c = frame.lights[0].color;
        level = 0.3f * c.x + 0.59f * c.y + 0.11f * c.z;
    }
    const float t = saturate((level - look.day_low) / std::max(look.day_high - look.day_low, 1e-3f));
    const float day = t * t * (3.0f - 2.0f * t);
    const float key_level = lerp(look.key_night, look.key_day, day);
    const float up = std::sin(look.elevation_degrees * kPi / 180.0f);
    const float side = std::cos(look.elevation_degrees * kPi / 180.0f);
    // The direction the light travels: away from the bolt's side, down.
    Light light;
    light.type = Light::Type::Directional;
    light.direction = {-flash.to_strike.x * side, -flash.to_strike.y * side, -up};
    const float k = key_level * a;
    light.color = {look.colour.x * k, look.colour.y * k, look.colour.z * k};
    const std::uint32_t slot = std::min(frame.light_count, kMaxLights - 1);
    frame.lights[slot] = light;
    frame.light_count = std::max(frame.light_count, slot + 1);

    // The sky and everything that lights without the list: the time-of-day light, the ambient terms.
    const float amb = lerp(look.ambient_night, look.ambient_day, day) * a;
    const auto add = [](Vec3& v, Vec3 colour, float amount) {
        v.x += colour.x * amount;
        v.y += colour.y * amount;
        v.z += colour.z * amount;
    };
    add(frame.sky_ambient, look.colour, amb);
    add(frame.ground_ambient, look.colour, amb * 0.4f);
    for (Vec3& column : frame.daylight) {
        add(column, look.colour, amb);
    }
    add(frame.background, look.sky_colour, lerp(look.sky_night, look.sky_day, day) * a);
}

float storm_darkness(float storm, float rain) noexcept {
    return saturate(std::max(storm, 0.6f * rain));
}

void apply_storm_sky(FrameParams& frame, float storm, float rain) {
    const float d = storm_darkness(storm, rain);
    if (!(d > 1e-3f)) {
        return;
    }
    // Overcast: no direct sun to speak of, the sky is the light, and all of it is dimmer.
    if (frame.light_count > 0 && frame.lights[0].type == Light::Type::Directional) {
        const float sun = 1.0f - 0.85f * d;
        Vec3& c = frame.lights[0].color;
        c = {c.x * sun, c.y * sun, c.z * sun};
    }
    const float dim = 1.0f - 0.45f * d;
    const auto grey = [d](Vec3 v, float towards, float dim_by) {
        const float lum = 0.3f * v.x + 0.59f * v.y + 0.11f * v.z;
        const float t = towards * d;
        return Vec3{lerp(v.x, lum * 0.92f, t) * dim_by, lerp(v.y, lum * 0.97f, t) * dim_by,
                    lerp(v.z, lum * 1.05f, t) * dim_by};
    };
    if (frame.daylight_on) {
        Vec3 mean{0, 0, 0};
        for (const Vec3& c : frame.daylight) {
            mean = {mean.x + c.x, mean.y + c.y, mean.z + c.z};
        }
        const float n = static_cast<float>(frame.daylight.size());
        mean = {mean.x / n, mean.y / n, mean.z / n};
        for (Vec3& c : frame.daylight) {
            // Less contrast between the side towards the sun and the side away from it.
            c = grey({lerp(c.x, mean.x, 0.6f * d), lerp(c.y, mean.y, 0.6f * d), lerp(c.z, mean.z, 0.6f * d)}, 0.5f,
                     dim);
        }
    }
    frame.overcast = std::max(frame.overcast, std::min(1.0f, 1.4f * d)); // rain alone: 0.84
    frame.sky_ambient = grey(frame.sky_ambient, 0.5f, 1.0f - 0.3f * d);
    frame.ground_ambient = grey(frame.ground_ambient, 0.5f, 1.0f - 0.3f * d);
    // The sky is also the fog's colour: a darker, greyer horizon.
    frame.background = grey(frame.background, 0.7f, 1.0f - 0.55f * d);
    if (frame.fog_end < 1e20f) {
        frame.fog_end *= lerp(1.0f, 0.7f, d);
        frame.fog_start *= lerp(1.0f, 0.6f, d);
    }
}

} // namespace oe::render

#include "oe/audio/fire.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::audio {
namespace {

Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
float length(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

std::uint32_t mix32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// ---- Synthesis of stand-in sounds ----

class Noise {
public:
    explicit Noise(std::uint32_t seed) : state_(seed ? seed : 1u) {}
    float white() { // -1 .. 1
        state_ ^= state_ << 13;
        state_ ^= state_ >> 17;
        state_ ^= state_ << 5;
        return static_cast<float>(state_) / 2147483648.0f - 1.0f;
    }
    float uniform() { return white() * 0.5f + 0.5f; }

private:
    std::uint32_t state_;
};

struct OnePole { // low-pass
    float c = 1, y = 0;
    OnePole(float hz, float rate) : c(1.0f - std::exp(-2.0f * std::numbers::pi_v<float> * hz / rate)) {}
    float operator()(float x) { return y += c * (x - y); }
};

ClipPtr finish(std::vector<float>& v, std::uint32_t rate, float peak_target = 0.8f) {
    float peak = 1e-6f;
    for (float x : v) {
        peak = std::max(peak, std::abs(x));
    }
    auto c = std::make_shared<model::SoundClip>();
    c->sample_rate = rate;
    c->channels = 1;
    c->samples.resize(v.size());
    const float g = peak_target / peak * 32767.0f;
    for (std::size_t i = 0; i < v.size(); ++i) {
        c->samples[i] = static_cast<std::int16_t>(std::lround(std::clamp(v[i] * g, -32767.0f, 32767.0f)));
    }
    return c;
}

// Makes a seamless loop of `n` frames from n + fade generated frames: the tail is
// crossfaded into the head.
template <class Gen>
ClipPtr make_loop(float seconds, std::uint32_t rate, Gen gen) {
    const auto n = static_cast<std::size_t>(seconds * static_cast<float>(rate));
    const std::size_t fade = rate / 10;
    std::vector<float> a(n + fade);
    for (std::size_t i = 0; i < a.size(); ++i) {
        a[i] = gen(i);
    }
    std::vector<float> out(a.begin(), a.begin() + static_cast<std::ptrdiff_t>(n));
    for (std::size_t i = 0; i < fade; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(fade);
        out[i] = a[i] * t + a[n + i] * (1 - t);
    }
    return finish(out, rate);
}

template <class Gen>
ClipPtr make_shot(float seconds, std::uint32_t rate, Gen gen) {
    const auto n = static_cast<std::size_t>(seconds * static_cast<float>(rate));
    std::vector<float> out(n);
    for (std::size_t i = 0; i < n; ++i) {
        out[i] = gen(i);
    }
    // A short fade at the end, so nothing clicks.
    const std::size_t fade = std::min<std::size_t>(n, rate / 50);
    for (std::size_t i = 0; i < fade; ++i) {
        out[n - 1 - i] *= static_cast<float>(i) / static_cast<float>(fade);
    }
    return finish(out, rate, 0.9f);
}

ClipPtr synth_crackle(std::uint32_t rate, std::uint32_t seed) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole bed(900, r);
    OnePole pop_tone(3500, r);
    float pop = 0, pop_decay = 0;
    return make_loop(4.0f, rate, [&](std::size_t) {
        // A soft hiss bed, with pops: short bursts of noise that die away in a few ms.
        if (n.uniform() < 45.0f / r) {
            pop = 0.2f + 0.8f * n.uniform() * n.uniform();
            pop_decay = std::exp(-1.0f / (r * (0.001f + 0.006f * n.uniform())));
        }
        const float p = pop_tone(n.white()) * pop * 3;
        pop *= pop_decay;
        return bed(n.white()) * 0.35f + p;
    });
}

ClipPtr synth_roar(std::uint32_t rate, std::uint32_t seed) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole low(160, r), low2(160, r), mid(700, r);
    const float seconds = 5.0f;
    return make_loop(seconds, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        // Slow surges, whole cycles over the loop.
        const float surge = 0.8f + 0.12f * std::sin(2 * std::numbers::pi_v<float> * 3 * t / seconds) +
                            0.08f * std::sin(2 * std::numbers::pi_v<float> * 7 * t / seconds + 1.3f);
        const float w = n.white();
        return (low2(low(w)) * 6 + mid(w) * 0.5f) * surge;
    });
}

ClipPtr synth_explosion(std::uint32_t rate, std::uint32_t seed, float seconds, float cutoff) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole body(cutoff, r), body2(cutoff, r), crack(4000, r);
    return make_shot(seconds, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        const float attack = std::min(1.0f, t / 0.004f);
        const float w = n.white();
        const float rumble = body2(body(w)) * 8 * std::exp(-t * 3.0f / seconds);
        const float bang = crack(w) * std::exp(-t * 40.0f);
        const float thump = std::sin(2 * std::numbers::pi_v<float> * 45 * t) * std::exp(-t * 6.0f) * 0.6f;
        return attack * (rumble + bang + thump);
    });
}

ClipPtr synth_collapse(std::uint32_t rate, std::uint32_t seed) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole low(120, r), low2(120, r), knock(900, r);
    float hit = 0;
    const float seconds = 5.0f;
    return make_shot(seconds, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        // Rumble that swells and dies, with timbers knocking.
        if (n.uniform() < 6.0f / r) {
            hit = 0.5f + 0.5f * n.uniform();
        }
        hit *= std::exp(-1.0f / (r * 0.04f));
        const float env = smoothstep(0.0f, 0.4f, t) * std::exp(-t * 0.7f);
        return low2(low(n.white())) * 7 * env + knock(n.white()) * hit * env;
    });
}

ClipPtr synth_whoosh(std::uint32_t rate, std::uint32_t seed) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole low(300, r);
    return make_shot(1.6f, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        return low(n.white()) * 3 * smoothstep(0.0f, 0.25f, t) * std::exp(-t * 2.2f);
    });
}

// Water and gas: band-limited noise, steady.
ClipPtr synth_jet(std::uint32_t rate, std::uint32_t seed, float lo_hz, float hi_hz, float wobble) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole hi(hi_hz, r), lo(lo_hz, r);
    const float seconds = 3.0f;
    return make_loop(seconds, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        const float x = hi(n.white());
        const float band = x - lo(x);
        return band * (1 - wobble + wobble * std::sin(2 * std::numbers::pi_v<float> * 5 * t / seconds));
    });
}

ClipPtr synth_burst(std::uint32_t rate, std::uint32_t seed) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole hi(6000, r), lo(800, r);
    return make_shot(0.7f, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        const float x = hi(n.white());
        return (x - lo(x)) * std::min(1.0f, t / 0.01f) * std::exp(-t * 3.0f);
    });
}

// A crackling electric zap: buzz at mains frequency harmonics with noise bursts.
ClipPtr synth_arc(std::uint32_t rate, std::uint32_t seed) {
    const float r = static_cast<float>(rate);
    Noise n(seed);
    OnePole hi(7000, r);
    float burst = 0;
    return make_shot(1.2f, rate, [&](std::size_t i) {
        const float t = static_cast<float>(i) / r;
        if (n.uniform() < 120.0f / r) {
            burst = 0.5f + 0.5f * n.uniform();
        }
        burst *= std::exp(-1.0f / (r * 0.004f));
        const float buzz = std::sin(2 * std::numbers::pi_v<float> * 100 * t) > 0.3f ? 0.4f : -0.4f;
        const float env = std::min(1.0f, t / 0.002f) * std::exp(-t * 3.5f);
        return (buzz * 0.5f + hi(n.white()) * burst * 2) * env;
    });
}

void fill(std::vector<ClipPtr>& v, ClipPtr c) {
    if (v.empty()) {
        v.push_back(std::move(c));
    }
}
void fill(ClipPtr& v, ClipPtr c) {
    if (!v) {
        v = std::move(c);
    }
}

} // namespace

void synthesize_fire_sounds(FireSoundSet& s, std::uint32_t rate) {
    rate = std::clamp<std::uint32_t>(rate, 8000, 96000);
    if (s.crackle.empty()) {
        s.crackle.push_back(synth_crackle(rate, 0x1001));
        s.crackle.push_back(synth_crackle(rate, 0x1002));
    }
    fill(s.roar, synth_roar(rate, 0x2001));
    fill(s.explosion_small, synth_explosion(rate, 0x3001, 1.4f, 900));
    fill(s.explosion_medium, synth_explosion(rate, 0x3002, 2.8f, 500));
    fill(s.explosion_large, synth_explosion(rate, 0x3003, 5.5f, 250));
    fill(s.collapse, synth_collapse(rate, 0x4001));
    fill(s.flashover, synth_whoosh(rate, 0x5001));
    fill(s.arc, synth_arc(rate, 0x5101));
    auto& water = s.agents[static_cast<std::size_t>(model::AgentKind::Water)];
    fill(water.loop, synth_jet(rate, 0x6001, 700, 5000, 0.1f));
    fill(water.monitor, synth_jet(rate, 0x6002, 250, 2500, 0.15f));
    fill(water.on_fire, synth_jet(rate, 0x8001, 2500, 9000, 0.3f));
    auto& foam = s.agents[static_cast<std::size_t>(model::AgentKind::Foam)];
    fill(foam.loop, synth_jet(rate, 0x6101, 400, 3000, 0.2f)); // aerated, softer
    fill(foam.monitor, synth_jet(rate, 0x6102, 200, 2000, 0.2f));
    fill(foam.on_fire, synth_jet(rate, 0x8101, 1500, 6000, 0.4f));
    auto& powder = s.agents[static_cast<std::size_t>(model::AgentKind::Powder)];
    fill(powder.start, synth_burst(rate, 0x7001));
    fill(powder.loop, synth_jet(rate, 0x7002, 1500, 8000, 0.05f));
    auto& co2 = s.agents[static_cast<std::size_t>(model::AgentKind::CO2)];
    fill(co2.start, synth_burst(rate, 0x7101));
    fill(co2.loop, synth_jet(rate, 0x7102, 3000, 10000, 0.03f)); // a sharp, cold hiss
}

FireVoice default_fire_voice(model::FireType type) {
    using T = model::FireType;
    switch (type) {
    case T::Solid: return {1.0f, 1.0f, 1.0f, 1.0f};
    case T::Plastic: return {0.7f, 1.1f, 0.92f, 1.0f};
    case T::Liquid: return {0.5f, 1.3f, 0.85f, 1.15f};
    case T::Gas: return {0.15f, 1.5f, 0.7f, 1.2f}; // a jet: all roar, low
    case T::Electrical: return {1.3f, 0.5f, 1.25f, 0.8f};
    case T::Vegetation: return {1.4f, 0.8f, 1.1f, 1.0f}; // crackles and pops
    case T::Metal: return {1.1f, 0.7f, 1.3f, 0.9f};
    }
    return {};
}

FireSounds::FireSounds(Engine& engine, FireSoundSet sounds, FireSoundSettings settings)
    : engine_(engine), sounds_(std::move(sounds)), settings_(settings) {
    for (std::size_t i = 0; i < voices_.size(); ++i) {
        voices_[i] = default_fire_voice(static_cast<model::FireType>(i));
    }
}

FireSounds::~FireSounds() { clear(0.3f); }

void FireSounds::clear(float fade_seconds) {
    for (auto& l : loops_) {
        engine_.stop(l.crackle, fade_seconds);
        engine_.stop(l.roar, fade_seconds);
    }
    for (auto& s : streams_) {
        engine_.stop(s.flow, fade_seconds);
        engine_.stop(s.hiss, fade_seconds);
    }
    loops_.clear();
    streams_.clear();
    delayed_.clear();
    heard_.clear();
    stats_.loops = 0;
    stats_.events_waiting = 0;
}

const ClipPtr& FireSounds::pick(const std::vector<ClipPtr>& clips, std::uint32_t salt) const {
    static const ClipPtr kNone;
    if (clips.empty()) {
        return kNone;
    }
    return clips[mix32(salt) % clips.size()];
}

VoiceParams FireSounds::positional(Vec3 position, const Attenuation& a, std::uint8_t priority,
                                   float volume) const {
    VoiceParams p;
    p.bus = Bus::Effects;
    p.positional = true;
    p.position = position;
    p.attenuation = a;
    p.priority = priority;
    p.volume = volume * settings_.volume;
    return p;
}

void FireSounds::update(const model::FireFrame& frame, const Listener& listener, float dt) {
    // One-shots on their way to the listener.
    for (std::size_t i = 0; i < delayed_.size();) {
        delayed_[i].wait -= dt;
        if (delayed_[i].wait <= 0) {
            engine_.play(delayed_[i].clip, delayed_[i].params);
            ++stats_.events_played;
            delayed_[i] = std::move(delayed_.back());
            delayed_.pop_back();
        } else {
            ++i;
        }
    }
    queue_events(frame, listener);
    update_fires(frame, listener);
    update_streams(frame, listener);
    stats_.events_waiting = static_cast<std::uint32_t>(delayed_.size());
    stats_.loops = static_cast<std::uint32_t>(loops_.size() * 2 + streams_.size());
}

void FireSounds::queue_events(const model::FireFrame& frame, const Listener& listener) {
    constexpr std::size_t kMaxWaiting = 32;
    for (const auto& ev : frame.events) {
        const float distance = length(sub(ev.position, listener.position));
        if (distance >= settings_.event_attenuation.max_distance) {
            continue;
        }
        const std::uint32_t salt = seed_++;
        const float r = std::max(ev.radius, 1.0f);
        ClipPtr clip;
        float volume = 1, pitch = 1;
        switch (ev.kind) {
        case model::FireEventKind::RotorDust:
        case model::FireEventKind::AirDrop: continue;
        case model::FireEventKind::Explosion:
            clip = pick(r < 150 ? sounds_.explosion_small
                                : r < 400 ? sounds_.explosion_medium : sounds_.explosion_large,
                        salt);
            volume = std::clamp(0.4f + r / 400.0f, 0.5f, 1.5f);
            break;
        case model::FireEventKind::Collapse:
            clip = pick(sounds_.collapse, salt);
            volume = std::clamp(r / 400.0f, 0.4f, 1.2f);
            break;
        case model::FireEventKind::Flashover:
            if (!sounds_.flashover.empty()) {
                clip = pick(sounds_.flashover, salt);
            } else {
                clip = pick(sounds_.explosion_small, salt);
                pitch = 0.6f;
            }
            volume = std::clamp(r / 300.0f, 0.4f, 1.0f);
            break;
        case model::FireEventKind::FlareUp:
            if (!sounds_.flare_up.empty()) {
                clip = pick(sounds_.flare_up, salt);
            } else {
                clip = pick(sounds_.flashover.empty() ? sounds_.explosion_small : sounds_.flashover, salt);
                pitch = 0.8f;
            }
            volume = std::clamp(0.5f + r / 300.0f, 0.6f, 1.3f);
            break;
        case model::FireEventKind::Arc:
            clip = pick(sounds_.arc, salt);
            volume = std::clamp(0.5f + r / 200.0f, 0.5f, 1.0f);
            break;
        }
        if (!clip) {
            continue;
        }
        VoiceParams p = positional(ev.position, settings_.event_attenuation, settings_.event_priority, volume);
        p.pitch = pitch * (0.93f + 0.14f * static_cast<float>(mix32(salt ^ 0xABCDu) & 0xFFFFu) / 65535.0f);
        if (delayed_.size() >= kMaxWaiting) {
            // Too many at once: the farthest waiting one gives way.
            auto farthest = std::max_element(delayed_.begin(), delayed_.end(),
                                             [](const Delayed& a, const Delayed& b) { return a.wait < b.wait; });
            *farthest = Delayed{std::move(clip), p, distance / settings_.speed_of_sound};
        } else {
            delayed_.push_back({std::move(clip), p, distance / settings_.speed_of_sound});
        }
    }
}

void FireSounds::update_fires(const model::FireFrame& frame, const Listener& listener) {
    stats_.fires = static_cast<std::uint32_t>(frame.emitters.size());
    const float cell = std::max(settings_.cluster_cell, 1.0f);
    auto key_of = [cell](Vec3 p) {
        const auto cx = static_cast<std::int64_t>(std::floor(p.x / cell));
        const auto cy = static_cast<std::int64_t>(std::floor(p.y / cell));
        return (cx << 32) ^ (cy & 0xFFFFFFFF);
    };
    // Group by cell: sort the emitters' indices by key, then sum runs.
    order_.resize(frame.emitters.size());
    for (std::uint32_t i = 0; i < order_.size(); ++i) {
        order_[i] = i;
    }
    std::sort(order_.begin(), order_.end(), [&](std::uint32_t a, std::uint32_t b) {
        return key_of(frame.emitters[a].position) < key_of(frame.emitters[b].position);
    });
    clusters_.clear();
    for (std::uint32_t i : order_) {
        const auto& f = frame.emitters[i];
        const float r = std::max(f.radius, 1.0f);
        const float w = r * r * (0.2f + 0.8f * std::clamp(f.intensity, 0.0f, 1.0f));
        const std::int64_t key = key_of(f.position);
        if (clusters_.empty() || clusters_.back().key != key) {
            Cluster c;
            c.key = key;
            c.lo = c.hi = {f.position.x, f.position.y};
            clusters_.push_back(c);
        }
        Cluster& c = clusters_.back();
        c.sum = {c.sum.x + f.position.x * w, c.sum.y + f.position.y * w, c.sum.z + f.position.z * w};
        c.weight += w;
        c.lo = {std::min(c.lo.x, f.position.x), std::min(c.lo.y, f.position.y)};
        c.hi = {std::max(c.hi.x, f.position.x), std::max(c.hi.y, f.position.y)};
        c.max_radius = std::max(c.max_radius, r);
        const auto t = static_cast<std::size_t>(f.type);
        c.by_type[t < c.by_type.size() ? t : 0] += w;
        ++c.fires;
    }
    stats_.clusters = static_cast<std::uint32_t>(clusters_.size());

    // Score by loudness at the listener; clusters already playing get a bonus so
    // that two similar clusters do not swap voices back and forth.
    for (auto& c : clusters_) {
        const Vec3 at{c.sum.x / c.weight, c.sum.y / c.weight, c.sum.z / c.weight};
        const float radius = std::sqrt(c.weight);
        const float size_gain = std::clamp(std::sqrt(radius / settings_.large_radius), 0.3f, 1.4f);
        c.score = size_gain * distance_gain(length(sub(at, listener.position)), settings_.fire_attenuation);
        const bool playing = std::any_of(loops_.begin(), loops_.end(), [&](const Loop& l) { return l.key == c.key; });
        if (playing) {
            c.score *= 1.25f;
        }
    }
    std::sort(clusters_.begin(), clusters_.end(), [](const Cluster& a, const Cluster& b) { return a.score > b.score; });

    for (auto& l : loops_) {
        l.seen = false;
    }
    heard_.clear();
    const std::size_t n = std::min<std::size_t>(clusters_.size(), settings_.max_clusters);
    for (std::size_t ci = 0; ci < n; ++ci) {
        const Cluster& c = clusters_[ci];
        if (c.score <= 1e-4f) {
            break;
        }
        const Vec3 at{c.sum.x / c.weight, c.sum.y / c.weight, c.sum.z / c.weight};
        const float radius = std::sqrt(c.weight);
        std::size_t dominant = 0;
        for (std::size_t t = 1; t < c.by_type.size(); ++t) {
            if (c.by_type[t] > c.by_type[dominant]) {
                dominant = t;
            }
        }
        const FireVoice& v = voices_[dominant];
        const float big = smoothstep(settings_.small_radius, settings_.large_radius, radius);
        const float loud = std::clamp(std::sqrt(radius / settings_.large_radius), 0.3f, 1.4f) * v.loudness;
        const float crackle_gain = loud * v.crackle * (1.0f - 0.55f * big);
        const float roar_gain = loud * v.roar * (0.12f + 0.88f * big);
        // Big clusters close by surround the listener.
        const float extent = 0.5f * std::max(c.hi.x - c.lo.x, c.hi.y - c.lo.y) + c.max_radius;
        const float distance = length(sub(at, listener.position));
        const float spread = std::clamp(extent / std::max(distance, 1.0f), 0.0f, 0.9f);

        auto it = std::find_if(loops_.begin(), loops_.end(), [&](const Loop& l) { return l.key == c.key; });
        if (it == loops_.end()) {
            Loop l;
            l.key = c.key;
            const auto salt = static_cast<std::uint32_t>(c.key ^ (c.key >> 32));
            VoiceParams p = positional(at, settings_.fire_attenuation, settings_.fire_priority, crackle_gain);
            p.loop = true;
            p.fade_in_seconds = settings_.fade_seconds;
            p.spread = spread;
            p.pitch = v.pitch * (0.96f + 0.08f * static_cast<float>(mix32(salt) & 0xFFu) / 255.0f);
            p.start_seconds = static_cast<float>(mix32(salt ^ 0x55u) & 0xFFFFu) / 6553.5f; // 0..10 s, wraps
            l.crackle = engine_.play(pick(sounds_.crackle, salt), p);
            p.volume = roar_gain * settings_.volume;
            p.start_seconds = static_cast<float>(mix32(salt ^ 0x77u) & 0xFFFFu) / 6553.5f;
            l.roar = engine_.play(pick(sounds_.roar, salt ^ 0x9u), p);
            loops_.push_back(l);
            it = loops_.end() - 1;
        } else {
            engine_.set_position(it->crackle, at);
            engine_.set_position(it->roar, at);
            engine_.set_volume(it->crackle, crackle_gain * settings_.volume);
            engine_.set_volume(it->roar, roar_gain * settings_.volume);
            engine_.set_spread(it->crackle, spread);
            engine_.set_spread(it->roar, spread);
        }
        it->seen = true;
        heard_.push_back({c.key, at, radius, c.score, c.fires});
    }
    stats_.clusters_heard = static_cast<std::uint32_t>(heard_.size());
    for (std::size_t i = 0; i < loops_.size();) {
        if (!loops_[i].seen) {
            engine_.stop(loops_[i].crackle, settings_.fade_seconds);
            engine_.stop(loops_[i].roar, settings_.fade_seconds);
            loops_[i] = loops_.back();
            loops_.pop_back();
        } else {
            ++i;
        }
    }
}

void FireSounds::update_streams(const model::FireFrame& frame, const Listener& listener) {
    for (auto& s : streams_) {
        s.seen = false;
    }
    // The nearest streams get voices.
    order_.clear();
    for (std::uint32_t i = 0; i < frame.streams.size(); ++i) {
        if (length(sub(frame.streams[i].nozzle, listener.position)) < settings_.agent_attenuation.max_distance) {
            order_.push_back(i);
        }
    }
    auto near = [&](std::uint32_t a, std::uint32_t b) {
        return length(sub(frame.streams[a].nozzle, listener.position)) <
               length(sub(frame.streams[b].nozzle, listener.position));
    };
    const std::size_t n = std::min<std::size_t>(order_.size(), settings_.max_streams);
    std::partial_sort(order_.begin(), order_.begin() + static_cast<std::ptrdiff_t>(n), order_.end(), near);
    for (std::size_t k = 0; k < n; ++k) {
        const auto& s = frame.streams[order_[k]];
        const auto ki = static_cast<std::size_t>(s.kind);
        const FireSoundSet::Agent& a = sounds_.agents[ki < sounds_.agents.size() ? ki : 0];
        const float flow = std::clamp(s.flow, 0.0f, 1.0f);
        const float spray = std::clamp(s.spray, 0.0f, 1.0f);
        const float flow_gain = a.volume * (0.3f + 0.7f * flow) * (s.monitor ? 1.3f : 1.0f);
        const float hit_gain = s.hits_fire ? a.on_fire_volume * (0.3f + 0.7f * flow) : 0.0f;
        const float pitch = a.pitch * (1.0f + 0.15f * spray); // a spray hisses higher than a jet
        auto it = std::find_if(streams_.begin(), streams_.end(), [&](const StreamLoop& l) { return l.id == s.id; });
        if (it == streams_.end()) {
            StreamLoop l;
            l.id = s.id;
            VoiceParams p = positional(s.nozzle, settings_.agent_attenuation, settings_.agent_priority, flow_gain);
            p.pitch = pitch;
            if (a.start) {
                engine_.play(a.start, p);
            }
            p.loop = true;
            p.fade_in_seconds = 0.15f;
            l.flow = engine_.play(s.monitor && a.monitor ? a.monitor : a.loop, p);
            if (a.on_fire) {
                VoiceParams h = positional(s.target, settings_.agent_attenuation, settings_.agent_priority, hit_gain);
                h.loop = true;
                h.fade_in_seconds = 0.4f;
                l.hiss = engine_.play(a.on_fire, h);
            }
            streams_.push_back(l);
            it = streams_.end() - 1;
        } else {
            engine_.set_position(it->flow, s.nozzle);
            engine_.set_volume(it->flow, flow_gain * settings_.volume);
            engine_.set_pitch(it->flow, pitch);
            engine_.set_position(it->hiss, s.target);
            engine_.set_volume(it->hiss, hit_gain * settings_.volume);
        }
        it->seen = true;
    }
    stats_.streams_heard = static_cast<std::uint32_t>(n);
    for (std::size_t i = 0; i < streams_.size();) {
        if (!streams_[i].seen) {
            engine_.stop(streams_[i].flow, 0.25f);
            engine_.stop(streams_[i].hiss, 0.5f);
            streams_[i] = streams_.back();
            streams_.pop_back();
        } else {
            ++i;
        }
    }
}

} // namespace oe::audio

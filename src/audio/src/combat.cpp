#include "oe/audio/combat.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>

namespace oe::audio {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

float dist3(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

std::uint32_t mix32(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// ---- Stand-ins: deterministic noise shaped like the real thing ----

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
    OnePole(float hz, float rate) : c(1.0f - std::exp(-2.0f * kPi * hz / rate)) {}
    float operator()(float x) { return y += c * (x - y); }
};

CombatClip finish(std::vector<float>& v, std::uint32_t rate, float peak_target) {
    // A short fade at the end, so nothing clicks.
    const std::size_t fade = std::min<std::size_t>(v.size(), rate / 50);
    for (std::size_t i = 0; i < fade; ++i) {
        v[v.size() - 1 - i] *= static_cast<float>(i) / static_cast<float>(fade);
    }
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

// A gunshot: a sharp crack of broadband noise, the muzzle blast's body (darker noise and a low
// thump that drops in pitch) and a short tail. `size` > 1 is a rifle: louder crack, longer tail.
CombatClip synth_shot(std::uint32_t rate, std::uint32_t seed, float size) {
    const float r = static_cast<float>(rate);
    std::vector<float> v(static_cast<std::size_t>((0.45f + 0.35f * size) * r));
    Noise n(seed);
    OnePole body(1800.0f / size, r), tail(700, r);
    float phase = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const float t = static_cast<float>(i) / r;
        const float w = n.white();
        const float crack = w * std::exp(-t / (0.0035f * size));
        const float blast = body(w) * 3.0f * std::exp(-t / (0.045f * size));
        phase += 2 * kPi * (55.0f + 70.0f * std::exp(-t / 0.03f)) / size / r;
        const float thump = std::sin(phase) * 0.9f * std::exp(-t / (0.06f * size));
        const float rumble = tail(w) * 2.5f * std::exp(-t / (0.12f + 0.1f * size)) * std::min(1.0f, t / 0.02f);
        v[i] = crack + blast + thump + rumble * 0.6f;
    }
    return finish(v, rate, 0.95f);
}

// An impact: `ring` > 0 adds inharmonic partials (metal), `clicks` > 0 scattered ticks (glass,
// gravel), `thud` a low body (flesh, ground).
CombatClip synth_impact(std::uint32_t rate, std::uint32_t seed, float seconds, float bright, float thud, float ring,
                        float clicks) {
    const float r = static_cast<float>(rate);
    std::vector<float> v(static_cast<std::size_t>(seconds * r));
    Noise n(seed);
    OnePole dark(300, r), mid(bright, r);
    const float partials[3] = {2210, 3720, 5130};
    for (std::size_t i = 0; i < v.size(); ++i) {
        const float t = static_cast<float>(i) / r;
        const float w = n.white();
        float x = mid(w) * std::exp(-t / 0.012f);
        x += dark(w) * 6.0f * thud * std::exp(-t / 0.05f);
        x += thud * 0.7f * std::sin(2 * kPi * 120.0f * t) * std::exp(-t / 0.04f);
        if (ring > 0) {
            for (std::size_t k = 0; k < 3; ++k) {
                x += ring * 0.3f * std::sin(2 * kPi * partials[k] * t + static_cast<float>(k)) *
                     std::exp(-t / (0.09f - 0.02f * static_cast<float>(k)));
            }
        }
        if (clicks > 0 && n.uniform() < clicks * 0.004f * std::exp(-t / (seconds * 0.4f))) {
            x += w * 2.0f;
        }
        v[i] = x;
    }
    return finish(v, rate, 0.8f);
}

void fill(std::vector<CombatClip>& to, CombatClip clip) {
    if (to.empty() && clip) {
        to.push_back(std::move(clip));
    }
}

constexpr std::string_view kPistolLegacy[] = {"mod:Audio/FX/equipment/Shot01.wav"};
// Likely the longer, heavier shot of the original (which of its two a rifle plays is unknown).
constexpr std::string_view kRifleLegacy[] = {"mod:Audio/FX/equipment/Shot02.wav"};
constexpr std::string_view kGlassLegacy[] = {"mod:Audio/FX/destruction/Glasbreak01.wav"};
constexpr std::string_view kFistLegacy[] = {"mod:Audio/FX/misc/fistfight01.wav", "mod:Audio/FX/misc/fistfight02.wav"};

} // namespace

std::span<const std::string_view> legacy_combat_paths(CombatSlot slot) {
    switch (slot) {
    case CombatSlot::Pistol:
        return kPistolLegacy;
    case CombatSlot::Rifle:
        return kRifleLegacy;
    case CombatSlot::Glass:
        return kGlassLegacy;
    case CombatSlot::Fist:
        return kFistLegacy;
    default:
        return {};
    }
}

namespace {
// A vehicle's gun with no sound of its own sounds like a rifle.
void smg_from_rifle(CombatSoundSet& set) {
    auto& smg = set.near[static_cast<std::size_t>(CombatSlot::Smg)];
    if (smg.empty()) {
        smg = set.near[static_cast<std::size_t>(CombatSlot::Rifle)];
        set.synthesized[static_cast<std::size_t>(CombatSlot::Smg)] =
            set.synthesized[static_cast<std::size_t>(CombatSlot::Rifle)];
    }
}
} // namespace

CombatClip low_passed(const model::SoundClip& clip, float cutoff_hz) {
    auto out = std::make_shared<model::SoundClip>();
    out->sample_rate = clip.sample_rate;
    out->channels = clip.channels;
    const std::size_t frames = clip.frames();
    if (!clip.sample_rate || !clip.channels || frames == 0) {
        return out;
    }
    const auto rate = static_cast<float>(clip.sample_rate);
    const std::size_t tail = clip.sample_rate / 5; // the filters ring out a little
    out->samples.resize((frames + tail) * clip.channels);
    for (std::uint16_t ch = 0; ch < clip.channels; ++ch) {
        OnePole a(cutoff_hz, rate), b(cutoff_hz, rate);
        for (std::size_t f = 0; f < frames + tail; ++f) {
            const float x = f < frames ? static_cast<float>(clip.samples[f * clip.channels + ch]) : 0.0f;
            // Two stages lose some level: a little make-up gain.
            const float y = b(a(x)) * 1.4f;
            out->samples[f * clip.channels + ch] =
                static_cast<std::int16_t>(std::lround(std::clamp(y, -32767.0f, 32767.0f)));
        }
    }
    return out;
}

void make_far_copies(CombatSoundSet& set, float cutoff_hz) {
    for (std::size_t g = 0; g < kGunSlots.size(); ++g) {
        auto& far = set.far[g];
        far.clear();
        for (const CombatClip& c : set.near[static_cast<std::size_t>(kGunSlots[g])]) {
            if (c) {
                far.push_back(low_passed(*c, cutoff_hz));
            }
        }
    }
}

void synthesize_combat_sounds(CombatSoundSet& set, std::uint32_t rate) {
    rate = std::clamp<std::uint32_t>(rate, 8000, 96000);
    const auto stand_in = [&](CombatSlot slot, CombatClip clip) {
        auto& list = set.near[static_cast<std::size_t>(slot)];
        if (list.empty()) {
            set.synthesized[static_cast<std::size_t>(slot)] = true;
            fill(list, std::move(clip));
        }
    };
    stand_in(CombatSlot::Pistol, synth_shot(rate, 0xA001, 1.0f));
    stand_in(CombatSlot::Rifle, synth_shot(rate, 0xA002, 1.6f));
    stand_in(CombatSlot::Flesh, synth_impact(rate, 0xA101, 0.18f, 900, 1.0f, 0, 0));
    stand_in(CombatSlot::Vest, synth_impact(rate, 0xA102, 0.15f, 1500, 0.6f, 0, 0));
    stand_in(CombatSlot::Metal, synth_impact(rate, 0xA103, 0.45f, 6000, 0.1f, 1.0f, 0));
    stand_in(CombatSlot::Glass, synth_impact(rate, 0xA104, 0.6f, 9000, 0, 0.2f, 1.0f));
    stand_in(CombatSlot::Hard, synth_impact(rate, 0xA105, 0.3f, 4000, 0.3f, 0, 0.5f));
    stand_in(CombatSlot::Ground, synth_impact(rate, 0xA106, 0.25f, 1200, 0.8f, 0, 0.3f));
    stand_in(CombatSlot::Fist, synth_impact(rate, 0xA107, 0.2f, 700, 1.2f, 0, 0));
    smg_from_rifle(set);
    if (std::any_of(set.far.begin(), set.far.end(), [](const auto& f) { return f.empty(); })) {
        make_far_copies(set);
    }
}

CombatSoundSet load_combat_sounds(const vfs::Vfs& game, SoundLibrary& game_library, const vfs::Vfs* engine_assets,
                                  SoundLibrary* engine_library, const SoundLibrary::Log& log) {
    CombatSoundSet set;
    // The file as the engine names it (.ogg), or the same name as .wav: a mod may bring either.
    const auto engine_file = [](const vfs::Vfs& vfs, SoundLibrary& library, const std::string& stem) {
        CombatClip clip;
        if (vfs.exists(stem + ".ogg")) {
            clip = library.clip(stem + ".ogg"); // a broken file is logged by the library
        }
        if (!clip && vfs.exists(stem + ".wav")) {
            clip = library.clip(stem + ".wav");
        }
        return clip;
    };
    std::size_t stand_ins = 0;
    for (std::size_t s = 0; s < kCombatSlotCount; ++s) {
        auto& list = set.near[s];
        std::vector<std::string> stems;
        for (std::size_t k = 1; k <= kCombatVariants; ++k) {
            stems.push_back(std::string(kCombatFolder) + std::string(kCombatNames[s]) + "_0" + std::to_string(k));
        }
        for (const std::string& stem : stems) { // a mod's own engine sounds
            if (auto c = engine_file(game, game_library, stem)) {
                list.push_back(std::move(c));
            }
        }
        if (list.empty()) { // the original's (a mod may have replaced them)
            for (std::string_view path : legacy_combat_paths(static_cast<CombatSlot>(s))) {
                if (game.exists(path)) {
                    if (auto c = game_library.clip(path)) {
                        list.push_back(std::move(c));
                    }
                }
            }
        }
        if (list.empty() && engine_assets && engine_library) { // the engine's data folder
            for (const std::string& stem : stems) {
                if (auto c = engine_file(*engine_assets, *engine_library, stem)) {
                    list.push_back(std::move(c));
                }
            }
        }
        stand_ins += list.empty() && static_cast<CombatSlot>(s) != CombatSlot::Smg ? 1 : 0;
    }
    smg_from_rifle(set);
    make_far_copies(set);
    synthesize_combat_sounds(set);
    if (stand_ins > 0) {
        const std::string message = "audio: " + std::to_string(stand_ins) +
                                    " combat sounds not found (engine data folder: " + std::string(kCombatFolder) +
                                    "): synthesized stand-ins play instead";
        if (log) {
            log(message);
        } else {
            std::fprintf(stderr, "%s\n", message.c_str());
        }
    }
    return set;
}

CombatSounds::CombatSounds(Engine& engine, CombatSoundSet sounds, CombatSoundSettings settings)
    : engine_(engine), sounds_(std::move(sounds)), settings_(settings) {
    smg_from_rifle(sounds_);
    if (std::any_of(sounds_.far.begin(), sounds_.far.end(), [](const auto& f) { return f.empty(); })) {
        make_far_copies(sounds_);
    }
    waiting_.reserve(settings_.max_waiting);
}

const CombatClip* CombatSounds::pick(const std::vector<CombatClip>& clips, std::uint32_t seed) const {
    if (clips.empty()) {
        return nullptr;
    }
    const CombatClip& c = clips[(mix32(seed) >> 8) % clips.size()];
    return c ? &c : nullptr;
}

void CombatSounds::queue(const CombatClip& clip, const VoiceParams& params, float wait) {
    if (waiting_.size() >= std::max<std::size_t>(settings_.max_waiting, 1)) {
        // The one that arrives last gives way.
        auto last = std::max_element(waiting_.begin(), waiting_.end(),
                                     [](const Waiting& a, const Waiting& b) { return a.wait < b.wait; });
        if (last->wait <= wait) {
            ++stats_.dropped;
            return;
        }
        *last = Waiting{clip, params, wait};
        ++stats_.dropped;
        return;
    }
    waiting_.push_back(Waiting{clip, params, wait});
}

void CombatSounds::play(std::span<const CombatCue> cues, const Listener& listener) {
    const float speed = std::max(settings_.speed_of_sound, 1.0f);
    for (const CombatCue& cue : cues) {
        ++stats_.cues;
        const float d = dist3(cue.position, listener.position);
        const float travel = std::max(cue.delay, 0.0f) + d / speed;
        const float jitter = 0.95f + 0.1f * static_cast<float>(mix32(cue.seed ^ 0x51u) & 0xFFu) / 255.0f;
        VoiceParams p;
        p.bus = Bus::Effects;
        p.positional = true;
        p.position = cue.position;
        p.pitch = jitter;
        p.volume = settings_.volume;
        switch (cue.kind) {
        case CombatCue::Kind::Shot: {
            p.attenuation = settings_.shot_attenuation;
            if (d >= p.attenuation.max_distance) {
                ++stats_.dropped;
                break;
            }
            p.priority = settings_.shot_priority;
            const std::size_t gun = cue.smg ? 2 : cue.rifle ? 1 : 0; // kGunSlots
            const auto& near = sounds_.near[static_cast<std::size_t>(kGunSlots[gun])];
            const bool far = d > settings_.near_distance;
            const CombatClip* clip = pick(far && !sounds_.far[gun].empty() ? sounds_.far[gun] : near, cue.seed);
            if (!clip) {
                ++stats_.dropped;
                break;
            }
            queue(*clip, p, travel);
            // Echoes off the houses around: the dull copy, later and from all around.
            const float enclosure = std::clamp(cue.enclosure, 0.0f, 1.0f);
            if (enclosure > 0.05f && settings_.echo > 0 && !sounds_.far[gun].empty()) {
                const CombatClip* echo = pick(sounds_.far[gun], cue.seed ^ 0xE1u);
                if (echo) {
                    VoiceParams e = p;
                    e.priority = settings_.echo_priority;
                    e.spread = 0.8f;
                    e.pitch = jitter * 0.97f;
                    e.volume = settings_.volume * settings_.echo * enclosure;
                    const float first = 0.09f + 0.12f * static_cast<float>(mix32(cue.seed ^ 0xE2u) & 0xFFu) / 255.0f;
                    queue(*echo, e, travel + first);
                    e.volume *= 0.5f;
                    e.pitch = jitter * 0.94f;
                    queue(*echo, e, travel + first + 0.18f + 0.2f * enclosure);
                    stats_.echoes += 2;
                }
            }
            break;
        }
        case CombatCue::Kind::Impact: {
            p.attenuation = settings_.impact_attenuation;
            p.priority = settings_.impact_priority;
            p.volume *= cue.impact == CombatSlot::Flesh || cue.impact == CombatSlot::Vest ? 0.7f : 0.85f;
            const CombatClip* clip = pick(sounds_.slot(cue.impact), cue.seed);
            if (!clip || d >= p.attenuation.max_distance) {
                ++stats_.dropped;
                break;
            }
            queue(*clip, p, travel);
            break;
        }
        case CombatCue::Kind::Fist: {
            p.attenuation = settings_.fist_attenuation;
            p.priority = settings_.impact_priority;
            // One fight sound at a time per fighter: the original's are scuffles of a few blows.
            auto slot = std::find_if(fighters_.begin(), fighters_.end(),
                                     [&](const auto& f) { return f.first == cue.key && cue.key != 0; });
            if (slot != fighters_.end() && clock_ - slot->second < settings_.fist_interval) {
                ++stats_.dropped;
                break;
            }
            if (slot == fighters_.end()) {
                slot = std::min_element(fighters_.begin(), fighters_.end(),
                                        [](const auto& a, const auto& b) { return a.second < b.second; });
            }
            *slot = {cue.key, clock_};
            const CombatClip* clip = pick(sounds_.slot(CombatSlot::Fist), cue.seed);
            if (!clip || d >= p.attenuation.max_distance) {
                ++stats_.dropped;
                break;
            }
            queue(*clip, p, travel);
            break;
        }
        }
    }
}

void CombatSounds::update(float dt) {
    clock_ += std::max(dt, 0.0f);
    for (std::size_t i = 0; i < waiting_.size();) {
        waiting_[i].wait -= dt;
        if (waiting_[i].wait <= 0) {
            engine_.play(waiting_[i].clip, waiting_[i].params);
            ++stats_.played;
            waiting_[i] = std::move(waiting_.back());
            waiting_.pop_back();
        } else {
            ++i;
        }
    }
}

} // namespace oe::audio

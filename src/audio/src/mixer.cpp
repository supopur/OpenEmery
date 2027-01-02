// The mixer: runs on the audio thread. No allocation, no locks, no waiting
// anywhere in this file after the constructor.

#include "mixer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace oe::audio {
namespace {

constexpr float kMaxStep = 8;            // source frames per output frame, at most
constexpr float kMinStep = 1.0f / 256;
constexpr std::size_t kHistory = 8;      // frames of a stream kept for interpolation
constexpr float kSilent = 1e-5f;         // below this a voice is not worth mixing (-100 dB)
constexpr float kSampleScale = 1.0f / 32768.0f;
constexpr float kLimiterThreshold = 0.95f;
constexpr float kInvSqrt2 = 0.70710678f;

// 4-point, 3rd-order Hermite interpolation between x1 and x2 at t in [0, 1).
inline float hermite(float x0, float x1, float x2, float x3, float t) noexcept {
    const float c1 = 0.5f * (x2 - x0);
    const float c2 = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
    const float c3 = 0.5f * (x3 - x0) + 1.5f * (x1 - x2);
    return ((c3 * t + c2) * t + c1) * t + x1;
}

bool finite(Vec3 v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

float length(Vec3 a, Vec3 b) noexcept {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

} // namespace

Mixer::Mixer(const EngineConfig& config)
    : config_(config),
      out_rate_(static_cast<float>(std::max<std::uint32_t>(config.sample_rate, 1000))),
      voices_(std::make_unique<Voice[]>(config.max_voices)),
      setups_(std::make_unique<VoiceSetup[]>(config.max_voices)),
      snapshots_(std::make_unique<VoiceSnapshot[]>(config.max_voices)),
      candidates_(std::make_unique<std::uint32_t[]>(config.max_voices)),
      accum_(std::make_unique<float[]>(std::size_t{std::max<std::uint32_t>(config.block_frames, 1)} * 2)),
      scratch_frames_(
          static_cast<std::size_t>(static_cast<float>(std::max<std::uint32_t>(config.block_frames, 1)) * kMaxStep) +
          16),
      commands_(std::max<std::size_t>(4096, std::size_t{config.max_voices} * 8)),
      events_(std::size_t{config.max_voices} * 2),
      doppler_scale_(config.doppler_scale) {
    scratch_ = std::make_unique<float[]>(scratch_frames_ * 2);
}

void Mixer::apply(const MixerCommand& c) noexcept {
    switch (c.type) {
    case CommandType::SetListener:
        listener_.position = c.v[0];
        listener_.velocity = c.v[1];
        listener_.forward = c.v[2];
        listener_.up = c.v[3];
        return;
    case CommandType::BusRate:
        if (c.bus < kBusCount) {
            bus_rate_[c.bus] = c.value;
        }
        break;
    case CommandType::BusVolume:
        if (c.bus < kBusCount) {
            bus_volume_[c.bus] = c.value;
        }
        return;
    case CommandType::MasterVolume:
        master_target_ = c.value;
        return;
    case CommandType::DopplerScale:
        doppler_scale_ = c.value;
        return;
    case CommandType::StopAll:
        for (std::uint32_t i = 0; i < config_.max_voices; ++i) {
            Voice& v = voices_[i];
            if (v.active) {
                v.fade_target = 0;
                v.fade_rate = 1 / std::max(c.value, 1e-3f);
            }
        }
        return;
    default:
        break;
    }
    if (c.voice >= config_.max_voices) {
        return;
    }
    Voice& v = voices_[c.voice];
    if (c.type == CommandType::Play) {
        const VoiceSetup& s = setups_[c.voice];
        v = Voice{};
        v.active = true;
        v.generation = c.generation;
        v.samples = s.samples;
        v.frames = s.frames;
        v.sample_rate = s.sample_rate;
        v.channels = s.channels;
        v.ring = s.ring;
        v.params = s.params;
        if (s.params.fade_in_seconds > 0) {
            v.fade = 0;
            v.fade_rate = 1 / s.params.fade_in_seconds;
        }
        if (!v.ring && s.params.start_seconds > 0 && v.frames > 0) {
            auto start = static_cast<std::uint64_t>(static_cast<double>(s.params.start_seconds) * v.sample_rate);
            v.index = s.params.loop ? start % v.frames : start;
        }
        return;
    }
    if (!v.active || v.generation != c.generation) {
        return; // a voice that ended already
    }
    switch (c.type) {
    case CommandType::Stop:
        v.fade_target = 0;
        v.fade_rate = 1 / std::max(c.value, 1e-3f);
        break;
    case CommandType::Position:
        v.params.position = c.v[0];
        v.params.velocity = c.v[1];
        break;
    case CommandType::Loop: v.params.loop = c.value != 0; break;
    case CommandType::Volume: v.params.volume = c.value; break;
    case CommandType::Pitch: v.params.pitch = c.value; break;
    case CommandType::Spread: v.params.spread = c.value; break;
    default: break;
    }
}

void Mixer::targets(Voice& v, float dt) noexcept {
    if (v.fade < v.fade_target) {
        v.fade = std::min(v.fade_target, v.fade + v.fade_rate * dt);
    } else if (v.fade > v.fade_target) {
        v.fade = std::max(v.fade_target, v.fade - v.fade_rate * dt);
    }
    const VoiceParams& p = v.params;
    float gain = p.volume * bus_volume_[static_cast<std::size_t>(p.bus) % kBusCount] * v.fade;
    float step = static_cast<float>(v.sample_rate) / out_rate_ * p.pitch *
                 bus_rate_[static_cast<std::size_t>(p.bus) % kBusCount];
    float wide = 1;
    StereoGains point{kInvSqrt2, kInvSqrt2};
    if (p.positional) {
        if (!finite(p.position) || !finite(listener_.position)) {
            gain = 0;
        } else {
            const float d = length(p.position, listener_.position);
            gain *= distance_gain(d, p.attenuation);
            // Out of earshot (most voices of a big map): skip panning and Doppler.
            if (gain > 0) {
                // Very close sources surround the listener instead of jumping between sides.
                const float near = 1 - d / std::max(0.5f * p.attenuation.min_distance, 1e-3f);
                wide = std::clamp(std::max(p.spread, near), 0.0f, 1.0f);
                point = pan_gains(pan_of(listener_, p.position));
                if (finite(p.velocity) && finite(listener_.velocity)) {
                    step *= doppler_factor(p.position, p.velocity, listener_, config_.speed_of_sound, doppler_scale_);
                }
            }
        }
    }
    if (!std::isfinite(gain)) {
        gain = 0;
    }
    // Point part: the source (stereo summed to mono) panned; wide part: the
    // source as it is, mono in the middle, stereo left and right.
    const float point_m[4] = {point.left * 0.5f, point.left * 0.5f, point.right * 0.5f, point.right * 0.5f};
    const float h = kInvSqrt2 * 0.5f;
    const float mono_wide[4] = {h, h, h, h};
    const float stereo_wide[4] = {kInvSqrt2, 0, 0, kInvSqrt2};
    const float* wide_m = v.channels == 1 ? mono_wide : stereo_wide;
    for (int i = 0; i < 4; ++i) {
        v.target[i] = gain * ((1 - wide) * point_m[i] + wide * wide_m[i]);
    }
    v.loudness = std::max(std::abs(v.target[0]) + std::abs(v.target[1]), std::abs(v.target[2]) + std::abs(v.target[3]));
    v.target_step = std::isfinite(step) ? std::clamp(step, kMinStep, kMaxStep) : 1.0f;
    if (v.step <= 0) {
        v.step = v.target_step; // first block: no ramp from nothing
    }
}

// Takes frames from a stream's ring up to (not including) frame `up_to`. With
// `dst`, writes them as stereo floats from dst[dst_offset] on.
void Mixer::pull(Voice& v, std::uint64_t up_to, bool keep, float* dst, std::size_t dst_offset) noexcept {
    if (up_to <= v.taken) {
        return;
    }
    StreamRing& ring = *v.ring;
    const bool end = ring.end.load(std::memory_order_acquire);
    const std::uint64_t written = ring.written.load(std::memory_order_acquire);
    std::uint64_t read = ring.read.load(std::memory_order_relaxed);
    const std::size_t mask = ring.capacity - 1;
    const std::uint16_t ch = ring.channels;
    std::size_t k = dst_offset;
    for (; v.taken < up_to; ++v.taken, ++k) {
        float l = 0, r = 0;
        if (read < written) {
            const std::int16_t* f = ring.data.get() + (read & mask) * ch;
            l = f[0] * kSampleScale;
            r = ch == 2 ? f[1] * kSampleScale : l;
            ++read;
        } else if (end) {
            v.end_frame = std::min(v.end_frame, v.taken);
        } else {
            stat_underruns.fetch_add(1, std::memory_order_relaxed);
        }
        std::memmove(v.history, v.history + 2, sizeof(float) * 2 * (kHistory - 1));
        v.history[2 * kHistory - 2] = l;
        v.history[2 * kHistory - 1] = r;
        if (keep) {
            dst[2 * k] = l;
            dst[2 * k + 1] = r;
        }
    }
    ring.read.store(read, std::memory_order_release);
}

// Source frames [first, first + count) as stereo floats.
void Mixer::fetch(Voice& v, std::int64_t first, std::size_t count, float* dst) noexcept {
    if (v.ring) {
        std::size_t i = 0;
        const auto taken = static_cast<std::int64_t>(v.taken);
        for (; i < count && first + static_cast<std::int64_t>(i) < taken; ++i) {
            const std::int64_t h = first + static_cast<std::int64_t>(i) - (taken - static_cast<std::int64_t>(kHistory));
            const bool ok = h >= 0;
            dst[2 * i] = ok ? v.history[2 * h] : 0.0f;
            dst[2 * i + 1] = ok ? v.history[2 * h + 1] : 0.0f;
        }
        if (i < count) {
            pull(v, static_cast<std::uint64_t>(first) + count, true, dst, i);
        }
        return;
    }
    const auto frames = static_cast<std::int64_t>(v.frames);
    const std::int16_t* s = v.samples;
    const bool loop = v.params.loop && frames > 0;
    for (std::size_t i = 0; i < count; ++i) {
        std::int64_t j = first + static_cast<std::int64_t>(i);
        if (j < 0 || j >= frames) {
            if (!loop) {
                dst[2 * i] = dst[2 * i + 1] = 0;
                continue;
            }
            j %= frames;
            if (j < 0) {
                j += frames;
            }
        }
        if (v.channels == 1) {
            dst[2 * i] = dst[2 * i + 1] = s[j] * kSampleScale;
        } else {
            dst[2 * i] = s[2 * j] * kSampleScale;
            dst[2 * i + 1] = s[2 * j + 1] * kSampleScale;
        }
    }
}

void Mixer::move_position(Voice& v, double advance) noexcept {
    const double f = v.frac + advance;
    const double whole = std::floor(f);
    v.frac = f - whole;
    v.index += static_cast<std::uint64_t>(whole);
    if (!v.ring && v.params.loop && v.frames > 0) {
        v.index %= v.frames;
    }
}

void Mixer::mix(Voice& v, std::size_t n, const float* target) noexcept {
    const double s0 = v.step, s1 = v.target_step;
    const double nd = static_cast<double>(n);
    const double total = nd * s0 + (s1 - s0) * (nd - 1) / 2; // source frames this block
    std::size_t count = static_cast<std::size_t>(v.frac + total) + 5;
    count = std::min(count, scratch_frames_);
    float* x = scratch_.get();
    fetch(v, static_cast<std::int64_t>(v.index) - 1, count, x);

    float m[4], dm[4];
    for (int i = 0; i < 4; ++i) {
        m[i] = v.matrix[i];
        dm[i] = (target[i] - m[i]) / static_cast<float>(n);
    }
    const double ds = (s1 - s0) / nd;
    double pos = v.frac, step = s0;
    float* acc = accum_.get();
    const std::size_t last = count - 4;
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t i = std::min(static_cast<std::size_t>(pos), last);
        const float t = static_cast<float>(pos - static_cast<double>(i));
        const float* f = x + 2 * i;
        const float l = hermite(f[0], f[2], f[4], f[6], t);
        const float r = hermite(f[1], f[3], f[5], f[7], t);
        acc[2 * k] += m[0] * l + m[1] * r;
        acc[2 * k + 1] += m[2] * l + m[3] * r;
        for (int c = 0; c < 4; ++c) {
            m[c] += dm[c];
        }
        pos += step;
        step += ds;
    }
    std::memcpy(v.matrix, target, sizeof v.matrix);
    v.step = static_cast<float>(s1);
    move_position(v, pos - v.frac);
}

void Mixer::advance(Voice& v, std::size_t n) noexcept {
    const double s0 = v.step, s1 = v.target_step;
    const double nd = static_cast<double>(n);
    const double total = nd * s0 + (s1 - s0) * (nd - 1) / 2;
    move_position(v, total);
    if (v.ring) { // keep taking frames, so the stream stays in time
        pull(v, v.index + 3, false, nullptr, 0);
    }
    std::memset(v.matrix, 0, sizeof v.matrix);
    v.step = static_cast<float>(s1);
}

void Mixer::finish(std::uint32_t index) noexcept {
    Voice& v = voices_[index];
    v.active = false;
    v.mixed = false;
    snapshots_[index].loudness.store(0, std::memory_order_relaxed);
    snapshots_[index].mixed.store(false, std::memory_order_relaxed);
    if (!events_.push({index, v.generation})) {
        v.end_pending = true;
    }
}

void Mixer::run_block(float* out, std::size_t n) noexcept {
    const float dt = static_cast<float>(n) / out_rate_;
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i < config_.max_voices; ++i) {
        Voice& v = voices_[i];
        if (v.end_pending) {
            v.end_pending = !events_.push({i, v.generation});
            continue;
        }
        if (v.active) {
            targets(v, dt);
            candidates_[count++] = i;
        }
    }
    std::uint32_t selected = count;
    if (count > config_.max_mixed) {
        selected = config_.max_mixed;
        auto better = [this](std::uint32_t a, std::uint32_t b) {
            const Voice& va = voices_[a];
            const Voice& vb = voices_[b];
            // A muted bus or out-of-range source must not take an audible slot.
            if ((va.loudness > kSilent) != (vb.loudness > kSilent)) {
                return va.loudness > kSilent;
            }
            if (va.params.priority != vb.params.priority) {
                return va.params.priority > vb.params.priority;
            }
            // Voices already mixed get a bonus, so that two voices of about equal
            // loudness do not swap every block.
            return va.loudness * (va.mixed ? 1.25f : 1.0f) > vb.loudness * (vb.mixed ? 1.25f : 1.0f);
        };
        std::nth_element(candidates_.get(), candidates_.get() + selected, candidates_.get() + count, better);
    }

    float* acc = accum_.get();
    std::memset(acc, 0, sizeof(float) * 2 * n);
    static constexpr float kZero[4] = {0, 0, 0, 0};
    std::uint32_t mixed = 0;
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t i = candidates_[k];
        Voice& v = voices_[i];
        const bool audible = k < selected && v.loudness > kSilent;
        if (audible) {
            mix(v, n, v.target);
            v.mixed = true;
            ++mixed;
        } else if (v.mixed) {
            if (k >= selected && v.loudness > kSilent) {
                stat_stolen.fetch_add(1, std::memory_order_relaxed);
            }
            mix(v, n, kZero); // fade out over this block
            v.mixed = false;
        } else {
            advance(v, n);
        }
        snapshots_[i].loudness.store(v.loudness, std::memory_order_relaxed);
        snapshots_[i].mixed.store(audible, std::memory_order_relaxed);
        const bool ended = v.ring ? v.index >= v.end_frame : (!v.params.loop && v.index >= v.frames);
        const bool stopped = v.fade_target <= 0 && v.fade <= 0;
        if (ended || stopped) {
            finish(i);
        }
    }

    // Master volume (ramped over the block) and a peak limiter: instant attack,
    // smooth release, so many loud voices compress instead of clipping.
    const float release = 1 - std::exp(-1 / (0.08f * out_rate_));
    const float dmaster = (master_target_ - master_) / static_cast<float>(n);
    float master = master_;
    float gain = limiter_gain_;
    for (std::size_t k = 0; k < n; ++k) {
        float l = acc[2 * k] * master, r = acc[2 * k + 1] * master;
        master += dmaster;
        float peak = std::max(std::abs(l), std::abs(r));
        if (!(peak < 1e6f)) { // NaN or absurd: drop the frame rather than pass it on
            l = r = peak = 0;
        }
        const float wanted = peak > kLimiterThreshold ? kLimiterThreshold / peak : 1.0f;
        gain = wanted < gain ? wanted : gain + (wanted - gain) * release;
        out[2 * k] = std::clamp(l * gain, -1.0f, 1.0f);
        out[2 * k + 1] = std::clamp(r * gain, -1.0f, 1.0f);
    }
    master_ = master_target_;
    limiter_gain_ = gain;

    stat_voices.store(count, std::memory_order_relaxed);
    stat_mixed.store(mixed, std::memory_order_relaxed);
    if (mixed > stat_peak_mixed.load(std::memory_order_relaxed)) {
        stat_peak_mixed.store(mixed, std::memory_order_relaxed);
    }
}

void Mixer::process(float* out, std::size_t frames) noexcept {
    const auto start = std::chrono::steady_clock::now();
    MixerCommand c;
    while (commands_.pop(c)) {
        apply(c);
    }
    const std::size_t block = std::max<std::uint32_t>(config_.block_frames, 1);
    for (std::size_t done = 0; done < frames;) {
        const std::size_t n = std::min(block, frames - done);
        run_block(out + 2 * done, n);
        done += n;
    }
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start);
    stat_ns.fetch_add(static_cast<std::uint64_t>(ns.count()), std::memory_order_relaxed);
    stat_frames.fetch_add(frames, std::memory_order_relaxed);
}

} // namespace oe::audio

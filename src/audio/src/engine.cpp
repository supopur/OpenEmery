#include "oe/audio/engine.hpp"

#include "mixer.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace oe::audio {

struct Engine::Slot {
    std::uint32_t generation = 0;
    bool in_use = false;
    VoiceParams params;
    std::shared_ptr<const model::SoundClip> clip; // kept alive while the voice plays
    std::shared_ptr<Stream> stream;
};

struct Engine::Stream {
    std::unique_ptr<model::SoundStream> source;
    StreamRing ring;
    bool loop = false;
    bool done = false; // the decoder reached the end (or failed); only fill() touches it
    std::uint64_t skip = 0; // frames to drop at the start (start offset)
};

struct Engine::Command : MixerCommand {};

namespace {

float sane(float v, float fallback = 0) { return std::isfinite(v) ? v : fallback; }
Vec3 sane(Vec3 v) { return {sane(v.x), sane(v.y), sane(v.z)}; }

VoiceParams sanitize(VoiceParams p) {
    p.volume = std::max(0.0f, sane(p.volume));
    p.pitch = std::clamp(sane(p.pitch, 1), 1.0f / 64, 64.0f);
    p.position = sane(p.position);
    p.velocity = sane(p.velocity);
    p.spread = std::clamp(sane(p.spread), 0.0f, 1.0f);
    p.start_seconds = std::max(0.0f, sane(p.start_seconds));
    p.fade_in_seconds = std::max(0.0f, sane(p.fade_in_seconds));
    p.attenuation.min_distance = std::max(1e-3f, sane(p.attenuation.min_distance, 1));
    p.attenuation.max_distance = std::max(p.attenuation.min_distance, sane(p.attenuation.max_distance, 1));
    p.attenuation.rolloff = std::max(0.0f, sane(p.attenuation.rolloff, 1));
    if (static_cast<std::size_t>(p.bus) >= kBusCount) {
        p.bus = Bus::Effects;
    }
    return p;
}

} // namespace

Engine::Engine(EngineConfig config) : config_(std::move(config)) {
    config_.sample_rate = std::clamp<std::uint32_t>(config_.sample_rate, 8000, 384000);
    config_.max_voices = std::clamp<std::uint32_t>(config_.max_voices, 1, 1u << 16);
    config_.max_mixed = std::clamp<std::uint32_t>(config_.max_mixed, 1, config_.max_voices);
    config_.block_frames = std::clamp<std::uint32_t>(config_.block_frames, 16, 4096);
    mixer_ = std::make_unique<Mixer>(config_);
    slots_.resize(config_.max_voices);
    free_slots_.reserve(config_.max_voices);
    for (std::uint32_t i = config_.max_voices; i-- > 0;) {
        free_slots_.push_back(i);
    }
    if (config_.streaming_thread) {
        streamer_ = std::thread([this] { stream_loop(); });
    }
}

Engine::~Engine() {
    {
        std::lock_guard lock(streams_mutex_);
        quit_ = true;
    }
    streams_wake_.notify_all();
    if (streamer_.joinable()) {
        streamer_.join();
    }
}

void Engine::log(const std::string& message) const {
    if (config_.log) {
        config_.log(message);
    } else {
        std::fprintf(stderr, "audio: %s\n", message.c_str());
    }
}

void Engine::send(const Command& c) {
    if (!deferred_.empty() || !mixer_->post(c)) {
        deferred_.push_back(c); // order is kept: queued commands go first
    }
}

VoiceId Engine::start(std::shared_ptr<const model::SoundClip> clip, std::shared_ptr<Stream> stream,
                      const VoiceParams& params) {
    if (free_slots_.empty()) {
        if (!voice_limit_logged_) {
            log("all " + std::to_string(config_.max_voices) + " voices are playing; new sounds are dropped");
            voice_limit_logged_ = true;
        }
        ++voices_dropped_;
        return {};
    }
    const std::uint32_t index = free_slots_.back();
    free_slots_.pop_back();
    Slot& slot = slots_[index];
    slot.in_use = true;
    ++slot.generation;
    ++voices_in_use_;

    VoiceSetup& setup = mixer_->setup(index);
    setup = VoiceSetup{};
    setup.params = sanitize(params);
    slot.params = setup.params;
    if (stream) {
        setup.ring = &stream->ring;
        setup.sample_rate = stream->source->sample_rate();
        setup.channels = stream->source->channels();
    } else {
        setup.samples = clip->samples.data();
        setup.frames = clip->frames();
        setup.sample_rate = clip->sample_rate;
        setup.channels = clip->channels;
    }
    slot.clip = std::move(clip);
    slot.stream = std::move(stream);

    Command c;
    c.type = CommandType::Play;
    c.voice = index;
    c.generation = slot.generation;
    send(c);
    return {index, slot.generation};
}

VoiceId Engine::play(std::shared_ptr<const model::SoundClip> clip, const VoiceParams& params) {
    if (!clip || clip->frames() == 0 || clip->channels < 1 || clip->channels > 2 || clip->sample_rate == 0) {
        return {};
    }
    return start(std::move(clip), nullptr, params);
}

VoiceId Engine::play_stream(std::unique_ptr<model::SoundStream> source, const VoiceParams& params) {
    if (!source) {
        return {};
    }
    const std::uint16_t channels = source->channels();
    const std::uint32_t rate = source->sample_rate();
    if (channels < 1 || channels > 2 || rate < 1000) {
        log("stream with " + std::to_string(channels) + " channels at " + std::to_string(rate) +
            " Hz cannot be played");
        return {};
    }
    auto s = std::make_shared<Stream>();
    s->source = std::move(source);
    s->loop = params.loop;
    // About one second of frames: the streaming thread tops it up every 10 ms.
    s->ring.capacity = std::bit_ceil(std::max<std::size_t>(rate, 4096));
    s->ring.channels = channels;
    s->ring.data = std::make_unique<std::int16_t[]>(s->ring.capacity * channels);
    s->skip = static_cast<std::uint64_t>(std::max(0.0, static_cast<double>(sane(params.start_seconds)) * rate));
    fill(*s); // decode the beginning now, so the voice starts without a gap
    VoiceParams p = params;
    p.start_seconds = 0; // done by skipping frames
    const VoiceId voice = start(nullptr, s, p);
    if (!voice.valid()) {
        return {}; // no voice free: nothing would ever read the stream
    }
    {
        std::lock_guard lock(streams_mutex_);
        streams_.push_back(std::move(s));
    }
    streams_wake_.notify_one();
    return voice;
}

// Decodes into the ring until it is full. Runs on the streaming thread, or on the
// game thread before the stream is shared. Returns true if it decoded anything.
bool Engine::fill(Stream& s) {
    if (s.done) {
        return false;
    }
    StreamRing& ring = s.ring;
    const std::uint16_t ch = ring.channels;
    std::uint64_t written = ring.written.load(std::memory_order_relaxed);
    bool any = false;
    bool rewound_empty = false;
    for (;;) {
        const std::uint64_t used = written - ring.read.load(std::memory_order_acquire);
        const std::size_t space = ring.capacity - static_cast<std::size_t>(used);
        if (space == 0) {
            break;
        }
        const std::size_t at = static_cast<std::size_t>(written & (ring.capacity - 1));
        const std::size_t want = std::min(space, ring.capacity - at);
        std::int16_t* dst = ring.data.get() + at * ch;
        std::size_t got = s.source->read(dst, want);
        if (s.skip > 0 && got > 0) { // drop frames before the start offset
            const std::size_t drop = static_cast<std::size_t>(std::min<std::uint64_t>(s.skip, got));
            s.skip -= drop;
            std::copy(dst + drop * ch, dst + got * ch, dst);
            got -= drop;
            if (got == 0 && s.source->error().empty()) {
                continue;
            }
        }
        if (got > 0) {
            written += got;
            ring.written.store(written, std::memory_order_release);
            any = true;
            rewound_empty = false;
        }
        if (got < want) {
            if (!s.source->error().empty()) {
                log("stream stopped: " + s.source->error());
            } else if (s.loop && !rewound_empty && s.source->rewind()) {
                rewound_empty = true; // a stream without frames would loop forever
                continue;
            }
            s.done = true;
            ring.end.store(true, std::memory_order_release);
            break;
        }
    }
    return any;
}

void Engine::stream_loop() {
    std::vector<std::shared_ptr<Stream>> work;
    std::unique_lock lock(streams_mutex_);
    while (!quit_) {
        work = streams_;
        lock.unlock();
        for (const auto& s : work) {
            fill(*s);
        }
        work.clear(); // a stream removed meanwhile is freed here, not on the audio thread
        lock.lock();
        streams_wake_.wait_for(lock, std::chrono::milliseconds(10), [this] { return quit_; });
    }
}

void Engine::pump_streams() {
    std::vector<std::shared_ptr<Stream>> work;
    {
        std::lock_guard lock(streams_mutex_);
        work = streams_;
    }
    for (const auto& s : work) {
        fill(*s);
    }
}

void Engine::stop(VoiceId id, float fade_seconds) {
    if (!playing(id)) {
        return;
    }
    Command c;
    c.type = CommandType::Stop;
    c.voice = id.index;
    c.generation = id.generation;
    c.value = std::max(0.0f, sane(fade_seconds));
    send(c);
}

void Engine::stop_all(float fade_seconds) {
    Command c;
    c.type = CommandType::StopAll;
    c.value = std::max(0.0f, sane(fade_seconds));
    send(c);
}

void Engine::set_position(VoiceId id, Vec3 position, Vec3 velocity) {
    if (!playing(id)) {
        return;
    }
    const Vec3 p = sane(position);
    const Vec3 v = sane(velocity);
    slots_[id.index].params.position = p;
    slots_[id.index].params.velocity = v;
    Command c;
    c.type = CommandType::Position;
    c.voice = id.index;
    c.generation = id.generation;
    c.v[0] = p;
    c.v[1] = v;
    send(c);
}

void Engine::set_volume(VoiceId id, float volume) {
    if (!playing(id)) {
        return;
    }
    const float val = std::max(0.0f, sane(volume));
    slots_[id.index].params.volume = val;
    Command c;
    c.type = CommandType::Volume;
    c.voice = id.index;
    c.generation = id.generation;
    c.value = val;
    send(c);
}

void Engine::set_loop(VoiceId id, bool loop) {
    if (!playing(id)) return;
    auto& slot = slots_[id.index];
    if (slot.stream || slot.params.loop == loop) return;
    slot.params.loop = loop;
    Command c;
    c.type = CommandType::Loop;
    c.voice = id.index;
    c.generation = id.generation;
    c.value = loop ? 1.f : 0.f;
    send(c);
}

void Engine::set_pitch(VoiceId id, float pitch) {
    if (!playing(id)) {
        return;
    }
    const float val = std::clamp(sane(pitch, 1), 1.0f / 64, 64.0f);
    slots_[id.index].params.pitch = val;
    Command c;
    c.type = CommandType::Pitch;
    c.voice = id.index;
    c.generation = id.generation;
    c.value = val;
    send(c);
}

void Engine::set_spread(VoiceId id, float spread) {
    if (!playing(id)) {
        return;
    }
    const float val = std::clamp(sane(spread), 0.0f, 1.0f);
    slots_[id.index].params.spread = val;
    Command c;
    c.type = CommandType::Spread;
    c.voice = id.index;
    c.generation = id.generation;
    c.value = val;
    send(c);
}

void Engine::set_listener(const Listener& l) {
    Command c;
    c.type = CommandType::SetListener;
    c.v[0] = sane(l.position);
    c.v[1] = sane(l.velocity);
    c.v[2] = sane(l.forward);
    c.v[3] = sane(l.up);
    send(c);
}

void Engine::set_bus_volume(Bus bus, float volume) {
    Command c;
    c.type = CommandType::BusVolume;
    c.bus = static_cast<std::uint8_t>(bus);
    c.value = std::max(0.0f, sane(volume));
    send(c);
}

void Engine::set_bus_rate(Bus bus, float rate) {
    Command c;
    c.type = CommandType::BusRate;
    c.bus = static_cast<std::uint8_t>(bus);
    c.value = std::max(0.0f, sane(rate));
    send(c);
}

void Engine::set_master_volume(float volume) {
    Command c;
    c.type = CommandType::MasterVolume;
    c.value = std::max(0.0f, sane(volume));
    send(c);
}

void Engine::set_doppler_scale(float scale) {
    Command c;
    c.type = CommandType::DopplerScale;
    c.value = std::max(0.0f, sane(scale));
    send(c);
}

bool Engine::playing(VoiceId id) const noexcept {
    return id.index < slots_.size() && slots_[id.index].in_use && slots_[id.index].generation == id.generation;
}

void Engine::active_voices(std::vector<VoiceInfo>& out) const {
    out.clear();
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const Slot& slot = slots_[i];
        if (!slot.in_use) {
            continue;
        }
        const auto idx = static_cast<std::uint32_t>(i);
        const auto& snap = mixer_->voice_snapshot(idx);
        out.push_back({
            {idx, slot.generation},
            slot.params,
            snap.loudness.load(std::memory_order_relaxed),
            snap.mixed.load(std::memory_order_relaxed),
        });
    }
}

void Engine::update() {
    std::size_t sent = 0;
    while (sent < deferred_.size() && mixer_->post(deferred_[sent])) {
        ++sent;
    }
    deferred_.erase(deferred_.begin(), deferred_.begin() + static_cast<std::ptrdiff_t>(sent));
    if (!deferred_.empty()) {
        ++commands_deferred_;
    }

    MixerEvent e;
    while (mixer_->next_event(e)) {
        if (e.voice >= slots_.size()) {
            continue;
        }
        Slot& slot = slots_[e.voice];
        if (!slot.in_use || slot.generation != e.generation) {
            continue;
        }
        slot.in_use = false;
        slot.clip.reset();
        if (slot.stream) {
            std::lock_guard lock(streams_mutex_);
            std::erase(streams_, slot.stream);
        }
        slot.stream.reset();
        free_slots_.push_back(e.voice);
        --voices_in_use_;
    }
}

EngineStats Engine::stats() const noexcept {
    EngineStats s;
    s.voices = mixer_->stat_voices.load(std::memory_order_relaxed);
    s.mixed = mixer_->stat_mixed.load(std::memory_order_relaxed);
    s.peak_mixed = mixer_->stat_peak_mixed.load(std::memory_order_relaxed);
    s.frames_rendered = mixer_->stat_frames.load(std::memory_order_relaxed);
    s.render_ns = mixer_->stat_ns.load(std::memory_order_relaxed);
    s.stream_underruns = mixer_->stat_underruns.load(std::memory_order_relaxed);
    s.commands_deferred = commands_deferred_;
    s.voices_dropped = voices_dropped_;
    s.voices_stolen = mixer_->stat_stolen.load(std::memory_order_relaxed);
    return s;
}

void Engine::render(float* out, std::size_t frames) noexcept {
    mixer_->process(out, frames);
}

} // namespace oe::audio

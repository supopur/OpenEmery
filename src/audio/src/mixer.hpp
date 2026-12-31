#pragma once
// The real-time half of the audio engine (private to the audio module).
//
// The game thread posts MixerCommands; the audio thread calls process(), which
// applies them, mixes the voices and posts MixerEvents back. Everything the
// audio thread touches is allocated in the constructor.

#include "oe/audio/engine.hpp"
#include "oe/core/spsc_queue.hpp"

#include <atomic>
#include <cstdint>
#include <memory>

namespace oe::audio {

// Decoded frames of a streamed sound, written by the streaming thread and read by
// the audio thread. Frames [read, written) are valid.
struct StreamRing {
    std::unique_ptr<std::int16_t[]> data;
    std::size_t capacity = 0; // frames; a power of two
    std::uint16_t channels = 0;
    std::atomic<std::uint64_t> written{0};
    std::atomic<std::uint64_t> read{0};
    std::atomic<bool> end{false}; // set after the last frame is written
};

enum class CommandType : std::uint8_t {
    Play,
    Stop,
    StopAll,
    Position,
    Volume,
    Loop,
    Pitch,
    Spread,
    SetListener,
    BusVolume,
    BusRate,
    MasterVolume,
    DopplerScale,
};

struct MixerCommand {
    CommandType type = CommandType::Stop;
    std::uint8_t bus = 0;
    std::uint32_t voice = 0;
    std::uint32_t generation = 0;
    float value = 0;
    Vec3 v[4]; // position, velocity (and forward, up for the listener)
};

// What a Play command starts. The game thread writes it before posting Play for
// the voice; the audio thread reads it when it takes that command.
struct VoiceSetup {
    const std::int16_t* samples = nullptr;
    std::uint64_t frames = 0;
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;
    StreamRing* ring = nullptr;
    VoiceParams params;
};

struct MixerEvent { // a voice ended
    std::uint32_t voice = 0;
    std::uint32_t generation = 0;
};

struct VoiceSnapshot {
    std::atomic<float> loudness{0};
    std::atomic<bool> mixed{false};
};

class Mixer {
public:
    explicit Mixer(const EngineConfig& config);

    // Game thread.
    bool post(const MixerCommand& c) noexcept { return commands_.push(c); }
    bool next_event(MixerEvent& e) noexcept { return events_.pop(e); }
    VoiceSetup& setup(std::uint32_t voice) noexcept { return setups_[voice]; }
    const VoiceSnapshot& voice_snapshot(std::uint32_t voice) const noexcept { return snapshots_[voice]; }

    // Audio thread.
    void process(float* out, std::size_t frames) noexcept;

    std::atomic<std::uint32_t> stat_voices{0};
    std::atomic<std::uint32_t> stat_mixed{0};
    std::atomic<std::uint32_t> stat_peak_mixed{0};
    std::atomic<std::uint64_t> stat_frames{0};
    std::atomic<std::uint64_t> stat_ns{0};
    std::atomic<std::uint64_t> stat_underruns{0};
    std::atomic<std::uint64_t> stat_stolen{0};

private:
    struct Voice {
        bool active = false;
        bool end_pending = false; // ended, but the event queue was full
        bool mixed = false;       // mixed in the last block
        std::uint32_t generation = 0;
        // Source.
        const std::int16_t* samples = nullptr;
        std::uint64_t frames = 0;
        std::uint32_t sample_rate = 0;
        std::uint16_t channels = 0;
        StreamRing* ring = nullptr;
        std::uint64_t taken = 0;                // frames taken from the ring
        std::uint64_t end_frame = UINT64_MAX;   // a stream's length, once known
        float history[16] = {};                 // the last 8 frames taken (left, right)
        // Playback position: frame `index` plus `frac` in [0, 1).
        std::uint64_t index = 0;
        double frac = 0;
        VoiceParams params;
        float fade = 1, fade_target = 1, fade_rate = 0; // fade per second
        float step = 0;          // source frames per output frame at the end of the last block
        float matrix[4] = {};    // left<-left, left<-right, right<-left, right<-right
        // Computed per block.
        float target[4] = {};
        float target_step = 1;
        float loudness = 0;
    };

    void apply(const MixerCommand& c) noexcept;
    void run_block(float* out, std::size_t n) noexcept;
    void targets(Voice& v, float dt) noexcept;
    void mix(Voice& v, std::size_t n, const float* target) noexcept;
    void advance(Voice& v, std::size_t n) noexcept;
    void fetch(Voice& v, std::int64_t first, std::size_t count, float* dst) noexcept;
    void pull(Voice& v, std::uint64_t up_to, bool keep, float* dst, std::size_t dst_offset) noexcept;
    void move_position(Voice& v, double advance) noexcept;
    void finish(std::uint32_t index) noexcept;

    EngineConfig config_;
    float out_rate_ = 48000;
    std::unique_ptr<Voice[]> voices_;
    std::unique_ptr<VoiceSetup[]> setups_;
    std::unique_ptr<VoiceSnapshot[]> snapshots_;
    std::unique_ptr<std::uint32_t[]> candidates_;
    std::unique_ptr<float[]> accum_;   // block_frames * 2
    std::unique_ptr<float[]> scratch_; // source frames of one voice, as stereo floats
    std::size_t scratch_frames_ = 0;
    SpscQueue<MixerCommand> commands_;
    SpscQueue<MixerEvent> events_;

    Listener listener_;
    float bus_volume_[kBusCount] = {1, 1, 1, 1, 1};
    float bus_rate_[kBusCount] = {1, 1, 1, 1, 1};
    float master_ = 1, master_target_ = 1;
    float doppler_scale_ = 1;
    float limiter_gain_ = 1;
};

} // namespace oe::audio

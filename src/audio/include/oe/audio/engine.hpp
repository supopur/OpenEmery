#pragma once
// The audio engine: plays sounds as voices, mixes them on the audio thread and
// streams music on a thread of its own (docs/presentation.md, decision D-020).
//
// Threads:
//  - The game thread (one thread) calls everything except render(): play, stop,
//    set_*, update. These never wait for the audio thread; they post commands to
//    a lock-free queue.
//  - The audio thread calls render(), normally from the audio device's callback.
//    render() never allocates, locks or waits.
//  - A streaming thread, owned by the engine, decodes streamed sounds (music)
//    ahead of time into ring buffers that render() reads.
//
// Voices: every playing sound is a voice, up to max_voices. At most max_mixed of
// them are mixed at a time: those of highest priority, then the loudest at the
// listener. The others are virtual: they keep time (a looping ambience stays in
// step) but cost almost nothing. A voice that changes between mixed and virtual
// fades over one block, so there are no clicks.
//
// Lifetime: a sound's samples stay alive while a voice plays them: the engine
// holds a reference until the audio thread reports that the voice ended, so no
// memory is ever freed on the audio thread.

#include "oe/audio/spatial.hpp"
#include "oe/core/math.hpp"
#include "oe/model/sound.hpp"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace oe::audio {

// Volume groups. The original game has separate volumes for 2D sounds, 3D sounds,
// music and voices (em4.cfg a_2dvolume, a_3dvolume, a_musicvolume, e4_voicevolume).
enum class Bus : std::uint8_t { Effects, Ambience, Music, Voice, Interface };
inline constexpr std::size_t kBusCount = 5;

struct VoiceParams {
    Bus bus = Bus::Effects;
    float volume = 1; // linear; 1 plays a sound at -3 dB per channel, leaving headroom
    float pitch = 1;  // playback speed factor
    // Higher priority wins when more voices play than can be mixed; equal
    // priorities go by loudness at the listener.
    std::uint8_t priority = 128;
    bool loop = false;
    // Positional voices are attenuated and panned by their position relative to
    // the listener, and Doppler-shifted by the velocities. Others play as they are.
    bool positional = false;
    Vec3 position;
    Vec3 velocity; // world units per second
    Attenuation attenuation;
    // 0: a point source; 1: all around the listener (no panning). A stereo sound
    // keeps its stereo image as far as it is spread.
    float spread = 0;
    float start_seconds = 0; // start offset (wraps around for loops)
    float fade_in_seconds = 0;
};

// Handle of a playing voice. Stays harmless after the voice ended: commands to it
// are ignored.
struct VoiceId {
    static constexpr std::uint32_t kNone = 0xFFFFFFFFu;
    std::uint32_t index = kNone;
    std::uint32_t generation = 0;

    bool valid() const noexcept { return index != kNone; }
    bool operator==(const VoiceId&) const = default;
};

struct EngineConfig {
    std::uint32_t sample_rate = 48000; // output frames per second
    std::uint32_t max_voices = 1024;   // playing at once, mixed or virtual
    std::uint32_t max_mixed = 64;      // mixed at once
    std::uint32_t block_frames = 256;  // voice parameters update once per block
    // World units per second. The original's world has about 50 units per metre
    // (docs/formats/audio.md), so sound travels about 17,000 units per second.
    float speed_of_sound = 343.0f * 50.0f;
    float doppler_scale = 1;
    bool streaming_thread = true; // false: call pump_streams() yourself (tests)
    // Receives messages (bad files, full queues). Called on the game thread or the
    // streaming thread, never on the audio thread. Default: stderr.
    std::function<void(const std::string&)> log;
};

// Counters, updated by the audio thread; approximate while it runs.
struct EngineStats {
    std::uint32_t voices = 0;     // playing (mixed + virtual)
    std::uint32_t mixed = 0;      // mixed in the last block
    std::uint32_t peak_mixed = 0;
    std::uint64_t frames_rendered = 0;
    std::uint64_t render_ns = 0; // time spent in render()
    std::uint64_t stream_underruns = 0; // frames a stream could not deliver in time
    std::uint64_t commands_deferred = 0; // updates that found commands still waiting for queue space
    std::uint64_t voices_dropped = 0;    // sounds not started because every voice was taken
    std::uint64_t voices_stolen = 0;     // mixed voices evicted by priority/limit mid-playback
};

// Snapshot of an active voice for diagnostics (game thread).
struct VoiceInfo {
    VoiceId id;
    VoiceParams params;
    float loudness = 0; // last block's peak matrix gain at the listener
    bool mixed = false; // true if mixed, false if virtual/culled
};

class Mixer;
struct StreamRing;

class Engine {
public:
    explicit Engine(EngineConfig config = {});
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // ---- Game thread ----

    // Starts a voice; returns an invalid id if `clip` is null or empty or all
    // voices are taken.
    VoiceId play(std::shared_ptr<const model::SoundClip> clip, const VoiceParams& params);
    // Starts a streamed voice (music). The engine owns the stream from now on.
    VoiceId play_stream(std::unique_ptr<model::SoundStream> stream, const VoiceParams& params);

    void stop(VoiceId id, float fade_seconds = 0.02f);
    void stop_all(float fade_seconds = 0.02f);
    void set_position(VoiceId id, Vec3 position, Vec3 velocity = {});
    void set_volume(VoiceId id, float volume);
    // Change a sample's loop flag in place, keeping its current frame. Ignores streams.
    void set_loop(VoiceId id, bool loop);
    void set_pitch(VoiceId id, float pitch);
    void set_spread(VoiceId id, float spread);
    void set_listener(const Listener& listener);
    void set_bus_volume(Bus bus, float volume);
    void set_bus_rate(Bus bus, float rate); // speed and pitch of its voices, for slow motion
    void set_master_volume(float volume);
    void set_doppler_scale(float scale);

    // True from play() until update() learns that the voice ended.
    bool playing(VoiceId id) const noexcept;
    std::size_t voices_playing() const noexcept { return voices_in_use_; }
    void active_voices(std::vector<VoiceInfo>& out) const;

    // Call once per frame: takes the audio thread's reports of ended voices and
    // releases their sounds, and sends commands that waited for queue space.
    void update();

    EngineStats stats() const noexcept;
    const EngineConfig& config() const noexcept { return config_; }
    std::uint32_t sample_rate() const noexcept { return config_.sample_rate; }

    // Decodes ahead for every stream; only needed with streaming_thread = false.
    void pump_streams();

    // ---- Audio thread ----

    // Writes `frames` interleaved stereo float frames (left, right).
    void render(float* out, std::size_t frames) noexcept;

private:
    struct Slot;
    struct Stream;
    struct Command;

    VoiceId start(std::shared_ptr<const model::SoundClip> clip, std::shared_ptr<Stream> stream,
                  const VoiceParams& params);
    void send(const Command& c);
    void log(const std::string& message) const;
    void stream_loop();
    bool fill(Stream& s);

    EngineConfig config_;
    std::unique_ptr<Mixer> mixer_;
    std::vector<Slot> slots_;
    std::vector<std::uint32_t> free_slots_;
    std::size_t voices_in_use_ = 0;
    std::vector<Command> deferred_; // commands that found the queue full, in order
    std::uint64_t commands_deferred_ = 0;
    std::uint64_t voices_dropped_ = 0;
    bool voice_limit_logged_ = false;

    std::mutex streams_mutex_;
    std::vector<std::shared_ptr<Stream>> streams_;
    std::condition_variable streams_wake_;
    bool quit_ = false;
    std::thread streamer_;
};

} // namespace oe::audio

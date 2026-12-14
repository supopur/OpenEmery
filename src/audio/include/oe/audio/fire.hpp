#pragma once
// FireSounds: what fire sounds like (docs/presentation.md "Fire", D-074).
//
// Input is the device-free model::FireFrame (the same one render::FireEffects
// draws). Output is voices on an Engine:
//  - Burning: fires are grouped into clusters by a ground grid. Each heard cluster
//    plays two loops at its loudness-weighted centre: a crackle and a roar. Their
//    mix and pitch follow the cluster's size and fire type, so a burning bin
//    crackles and a burning hall roars. Only the loudest clusters get voices
//    (max_clusters), so a hundred fires cost a handful of voices.
//  - Events: explosions, collapses and flashovers play once, delayed by the time
//    the sound takes to reach the listener.
//  - Agents: each kind of agent sounds as FireSoundSet::agents says: a start, a
//    loop at the nozzle (a spray hisses higher than a jet), and a loop where it hits
//    fire. Reactions (flare-up, arc) are events.
//
// The sounds themselves come in a FireSoundSet, filled by whoever knows the files
// (the viewer reads the original game's, docs/formats/fire-sounds.md);
// synthesize_fire_sounds() makes stand-ins for anything missing.
// Game thread only, like Engine's game-thread API. update() does not allocate once
// its buffers have grown to the largest frame seen.

#include "oe/audio/engine.hpp"
#include "oe/audio/spatial.hpp"
#include "oe/model/fire.hpp"
#include "oe/model/sound.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace oe::audio {

using ClipPtr = std::shared_ptr<const model::SoundClip>;

struct FireSoundSet {
    std::vector<ClipPtr> crackle; // small, bright fire loops (one is picked per cluster)
    std::vector<ClipPtr> roar;    // large, deep fire loops
    std::vector<ClipPtr> explosion_small, explosion_medium, explosion_large;
    std::vector<ClipPtr> collapse;
    std::vector<ClipPtr> flashover; // a whoosh; explosion_small played low if empty
    std::vector<ClipPtr> flare_up;  // water on burning fat; flashover played if empty
    std::vector<ClipPtr> arc;       // water on live equipment: a crackling zap
    // How each extinguishing agent sounds (model::AgentKind order). Water is what
    // old mods use: it must sound right without anything else.
    struct Agent {
        ClipPtr start;    // once when the stream starts (an extinguisher's burst)
        ClipPtr loop;     // while it flows
        ClipPtr monitor;  // the loop for a monitor or water cannon (loop if empty)
        ClipPtr on_fire;  // looped where it hits fire (water: steam hissing)
        float volume = 1;
        float pitch = 1;
        float on_fire_volume = 0.8f;
    };
    std::array<Agent, model::kAgentKindCount> agents;
};

// Fills every empty entry of `set` with a synthesized sound (deterministic noise
// shaped like the real thing), so that fire is never silent without game data.
void synthesize_fire_sounds(FireSoundSet& set, std::uint32_t sample_rate = 22050);

// How a fire type sounds: the crackle / roar balance and the pitch.
struct FireVoice {
    float crackle = 1; // gain of the crackle loop
    float roar = 1;    // gain of the roar loop, on top of the size-driven mix
    float pitch = 1;
    float loudness = 1;
};
FireVoice default_fire_voice(model::FireType type);

struct FireSoundSettings {
    float cluster_cell = 1500;          // ground grid for grouping fires (world units)
    std::uint32_t max_clusters = 10;    // clusters with voices (two loops each)
    std::uint32_t max_streams = 8;      // agent streams with voices
    float small_radius = 60;            // a cluster this big (equivalent radius) is all crackle
    float large_radius = 400;           //   this big mostly roar
    Attenuation fire_attenuation{150, 3500, 2}; // about 70 m: a crackle does not carry far
    Attenuation event_attenuation{500, 12000, 1.5f};
    Attenuation agent_attenuation{120, 2500, 2};
    std::uint8_t fire_priority = 110;
    std::uint8_t event_priority = 200;
    std::uint8_t agent_priority = 140;
    float fade_seconds = 0.6f;          // loops fade in and out
    float speed_of_sound = 343.0f * 50.0f; // world units per second, for event delays
    float volume = 1;
};

struct FireSoundStats {
    std::uint32_t fires = 0;          // emitters in the last frame
    std::uint32_t clusters = 0;       // clusters formed
    std::uint32_t clusters_heard = 0; // clusters with voices
    std::uint32_t streams_heard = 0;
    std::uint32_t loops = 0;          // loop voices started and not stopped
    std::uint32_t events_waiting = 0; // one-shots still travelling to the listener
    std::uint64_t events_played = 0;
};

class FireSounds {
public:
    FireSounds(Engine& engine, FireSoundSet sounds, FireSoundSettings settings = {});
    ~FireSounds(); // fades its voices out
    FireSounds(const FireSounds&) = delete;
    FireSounds& operator=(const FireSounds&) = delete;

    // Once per frame, after the listener moved (also pass it to Engine::set_listener).
    // `dt`: seconds since the previous call.
    void update(const model::FireFrame& frame, const Listener& listener, float dt);
    void clear(float fade_seconds = 0.5f);

    std::array<FireVoice, model::kFireTypeCount>& voices() noexcept { return voices_; }
    FireSoundSettings& settings() noexcept { return settings_; }
    const FireSoundStats& stats() const noexcept { return stats_; }

    // The clusters heard after the last update (for tests and overlays).
    struct Heard {
        std::int64_t key = 0;
        Vec3 position;
        float radius = 0; // equivalent radius: sqrt of the summed burning area
        float level = 0;  // gain at the listener before the engine's attenuation
        std::uint32_t fires = 0;
    };
    const std::vector<Heard>& heard() const noexcept { return heard_; }

private:
    struct Cluster {
        std::int64_t key = 0;
        Vec3 sum;          // position weighted by area
        float weight = 0;  // summed area x intensity
        Vec2 lo, hi;       // ground bounds of the fires' centres
        float max_radius = 0;
        std::array<float, model::kFireTypeCount> by_type{};
        std::uint32_t fires = 0;
        float score = 0;   // loudness at the listener
    };
    struct Loop {
        std::int64_t key = 0;
        VoiceId crackle, roar;
        bool seen = false;
    };
    struct StreamLoop {
        std::uint32_t id = 0;
        VoiceId flow, hiss;
        bool seen = false;
    };
    struct Delayed {
        ClipPtr clip;
        VoiceParams params;
        float wait = 0;
    };

    void update_fires(const model::FireFrame& frame, const Listener& listener);
    void update_streams(const model::FireFrame& frame, const Listener& listener);
    void queue_events(const model::FireFrame& frame, const Listener& listener);
    VoiceParams positional(Vec3 position, const Attenuation& a, std::uint8_t priority, float volume) const;
    const ClipPtr& pick(const std::vector<ClipPtr>& clips, std::uint32_t salt) const;

    Engine& engine_;
    FireSoundSet sounds_;
    FireSoundSettings settings_;
    std::array<FireVoice, model::kFireTypeCount> voices_;
    std::vector<Cluster> clusters_;
    std::vector<std::uint32_t> order_;
    std::vector<Loop> loops_;
    std::vector<StreamLoop> streams_;
    std::vector<Delayed> delayed_;
    std::vector<Heard> heard_;
    FireSoundStats stats_;
    std::uint32_t seed_ = 0x2545F491u;
};

} // namespace oe::audio

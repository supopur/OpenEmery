#pragma once
// Plays the sounds scripts started (docs/presentation.md, "Script sounds"): the
// caller hands over the sounds that exist now, once per frame, and this starts,
// moves and stops the engine's voices to match. It knows nothing of the
// simulation and works without a device. Game thread only, like Engine.

#include "oe/audio/engine.hpp"
#include "oe/audio/library.hpp"
#include "oe/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <unordered_map>

namespace oe::audio {

struct ScriptSoundState {
    std::uint32_t id = 0;  // the same sound keeps its id; ids are not reused
    std::string_view path; // read when the sound is first seen
    Vec3 position;
    Vec3 velocity; // world units per second, for Doppler
    bool positional = true;
    bool loop = false;
    float volume = 1;
    Bus bus = Bus::Effects;

    // A periodically repositioned sound follows its source but has no reliable velocity.
    void follow(Vec3 from, Vec3 to, float alpha, float seconds, bool continuous);
};

struct ScriptSoundSettings {
    // How far a script's sound carries. The original's values are unknown;
    // 6000 is its soundMaxDistance (docs/formats/audio.md).
    Attenuation attenuation{400, 6000, 1};
    std::uint8_t priority = 160; // above ambience: a siren must not drop out
    float fade_out_seconds = 0.05f;
    // Faster than this is a jump (SetPosition), not a movement: no Doppler for it.
    float max_speed = 5000;
    // Leave headroom for overlapping nearby effects over a -7 dB map bed.
    float positional_effect_gain = 0.63f; // about -4 dB
};

class ScriptSoundPlayer {
public:
    ScriptSoundPlayer(Engine& engine, SoundLibrary& library, ScriptSoundSettings settings = {})
        : engine_(engine), library_(library), settings_(settings) {}
    ~ScriptSoundPlayer() { clear(); }
    ScriptSoundPlayer(const ScriptSoundPlayer&) = delete;
    ScriptSoundPlayer& operator=(const ScriptSoundPlayer&) = delete;

    // `sounds`: every sound that exists now. New ones start, gone ones stop.
    // While `paused`, all are silent.
    void update(std::span<const ScriptSoundState> sounds, bool paused = false);
    // Stops everything.
    void clear();

    // Sounds it follows, and those of them that have a voice.
    std::size_t sounds() const { return voices_.size(); }
    std::size_t playing() const;
    // The voice of a sound (invalid if it has none).
    VoiceId voice(std::uint32_t id) const;

private:
    struct Voice {
        VoiceId id;
        std::uint64_t seen = 0;
    };

    Engine& engine_;
    SoundLibrary& library_;
    ScriptSoundSettings settings_;
    std::unordered_map<std::uint32_t, Voice> voices_;
    std::uint64_t update_ = 0;
};

} // namespace oe::audio

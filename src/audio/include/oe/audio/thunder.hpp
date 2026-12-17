#pragma once
// Thunder (graphics plan stage 3, docs/presentation.md "Weather" and "Sound", D-123).
//
// A lightning bolt (render::Lightning, on the client's own schedule; looks and sound only) calls
// strike() with where it hit. The thunder then arrives after the time the sound takes to cross the
// distance, as a positional voice at the bolt: loud and sharp from a near one (a "near" recording),
// a low rumble from a far one (a "far" recording, played a little lower), with the engine's
// distance attenuation. The recordings are looked up by fixed engine paths (kThunderPaths) in the
// game's VFS first, so a mod replaces one by putting a file at the same path, then in the engine's
// own data folder; if none is found the thunder is silent and one line says so.
// Game thread only, like Engine's game-thread API. No allocation per frame once the queue has grown.

#include "oe/audio/engine.hpp"
#include "oe/audio/library.hpp"
#include "oe/audio/spatial.hpp"
#include "oe/vfs/vfs.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace oe::audio {

// Where the thunder recordings are in the VFS: Ogg Vorbis, as the engine ships them (a mod may bring
// a `.wav` of the same name instead); any of them may be missing. Near: a sharp crack and roll, for bolts under
// ThunderSettings::near_distance. Far: a long low rumble.
inline constexpr std::array<std::string_view, 6> kThunderPaths = {
    "OpenEmery/Sounds/Weather/thunder_near_01.ogg", "OpenEmery/Sounds/Weather/thunder_near_02.ogg",
    "OpenEmery/Sounds/Weather/thunder_near_03.ogg", "OpenEmery/Sounds/Weather/thunder_far_01.ogg",
    "OpenEmery/Sounds/Weather/thunder_far_02.ogg",  "OpenEmery/Sounds/Weather/thunder_far_03.ogg",
};
inline constexpr std::size_t kThunderNear = 3; // the first three paths are near, the rest far

struct ThunderSoundSet {
    std::vector<std::shared_ptr<const model::SoundClip>> close, distant; // near and far bolts'
    bool empty() const noexcept { return close.empty() && distant.empty(); }
};

// Reads the recordings: each path from `game` (and its mods) if it has the file, else from `engine_assets`
// (a VFS with the engine's data folder, may be null). Missing files are skipped without a message
// each; when nothing at all is found, `log` (default: stderr) gets one line saying so.
ThunderSoundSet load_thunder_sounds(const vfs::Vfs& game, SoundLibrary& game_library,
                                    const vfs::Vfs* engine_assets, SoundLibrary* engine_library,
                                    const SoundLibrary::Log& log = {});

struct ThunderSettings {
    // World units: about 50 per metre (the engine's speed of sound is 343 m/s in them).
    float speed_of_sound = 343.0f * 50.0f;
    float near_distance = 1500.0f * 50.0f; // nearer than this: a near recording
    // Thunder carries far: full volume to 400 m, inaudible past about 8 km.
    Attenuation attenuation{400.0f * 50.0f, 8000.0f * 50.0f, 0.35f};
    // The gain of a far bolt's rumble, before attenuation; near bolts play at 1.
    float far_volume = 0.9f;
    float far_pitch = 0.92f; // far thunder is lower (the air takes the highs away)
    std::uint8_t priority = 220;
    std::size_t max_waiting = 16; // thunder still on its way; the farthest gives way
    float volume = 1;
};

struct ThunderStats {
    std::uint64_t strikes = 0; // strike() calls
    std::uint64_t played = 0;  // voices started
    std::uint64_t silent = 0;  // strikes with no recording to play
    std::size_t waiting = 0;
};

class ThunderSounds {
  public:
    ThunderSounds(Engine& engine, ThunderSoundSet sounds, ThunderSettings settings = {});

    // A bolt hit `position`, `distance` world units from the listener, `delay` seconds from now (a bolt
    // whose flash is still to come); `loudness` 0..1 (its strength); `seed` picks the recording and
    // a little pitch variation. The thunder starts after delay + distance / speed_of_sound.
    void strike(Vec3 position, float distance, float loudness, std::uint32_t seed, float delay = 0);

    // Once per frame: starts the thunder that has reached the listener. `dt`: seconds since the last call.
    void update(float dt);
    void clear() { waiting_.clear(); }

    ThunderSettings& settings() noexcept { return settings_; }
    ThunderStats stats() const noexcept {
        ThunderStats s = stats_;
        s.waiting = waiting_.size();
        return s;
    }
    bool silent() const noexcept { return sounds_.empty(); }

    // Which recording a strike uses (index in near or far; for tests).
    static std::size_t pick_index(std::size_t count, std::uint32_t seed) noexcept {
        return count ? (seed >> 8) % count : 0;
    }

  private:
    struct Waiting {
        std::shared_ptr<const model::SoundClip> clip;
        VoiceParams params;
        float wait = 0;
    };

    Engine& engine_;
    ThunderSoundSet sounds_;
    ThunderSettings settings_;
    std::vector<Waiting> waiting_;
    ThunderStats stats_;
};

} // namespace oe::audio

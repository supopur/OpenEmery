#pragma once
// What combat sounds like (docs/presentation.md "Combat"): shots, bullet impacts and fist fights.
//
// A view (the viewer's CombatView) turns the simulation's replicated combat events into cues; each
// cue becomes a positional voice that starts after the sound has travelled to the listener, so a
// shot 300 m away is heard about a second after its flash. A shot nearer than near_distance plays
// its recording as it is; farther, a low-passed copy made once at load (the air takes the highs
// away), so distant fire sounds dull. Among buildings (`enclosure` above 0) a shot also plays an
// echo: the far copy, later, quieter and from all around; two voices more per shot, nothing else.
//
// The sounds: for each slot the engine's own file at a fixed path (kCombatPaths) in the game's VFS
// first (a mod puts one there to replace it), then the original game's file (it plays Shot01.wav
// for every shot and the mods replace that file: it must keep winning over our own), then the
// engine's data folder (D-123), and if none of them has one a synthesized stand-in, so a fight
// is never silent. Game thread only, like Engine's game-thread API. No allocation per call once
// the queue has grown.

#include "oe/audio/engine.hpp"
#include "oe/audio/library.hpp"
#include "oe/audio/spatial.hpp"
#include "oe/vfs/vfs.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace oe::audio {

using CombatClip = std::shared_ptr<const model::SoundClip>;

// The sound slots of combat. Smg: a gun fired from a vehicle (CombatCue::smg); without a file of
// its own it plays the rifle's sounds.
enum class CombatSlot : std::uint8_t { Pistol, Rifle, Flesh, Vest, Metal, Glass, Hard, Ground, Fist, Smg };
inline constexpr std::size_t kCombatSlotCount = 10;
// The slots of the guns, in the order of CombatSoundSet::far.
inline constexpr std::array<CombatSlot, 3> kGunSlots = {CombatSlot::Pistol, CombatSlot::Rifle, CombatSlot::Smg};

// The engine's own files: OpenEmery/Sounds/Combat/<slot>_01.ogg .. _03.ogg (a `.wav` of the same
// name also counts). Any may be missing. See data/engine/README.md for what ships.
inline constexpr std::array<std::string_view, kCombatSlotCount> kCombatNames = {
    "pistol", "rifle", "impact_flesh", "impact_vest", "impact_metal",
    "impact_glass", "impact_hard", "impact_ground", "fist", "smg",
};
inline constexpr std::string_view kCombatFolder = "OpenEmery/Sounds/Combat/";
inline constexpr std::size_t kCombatVariants = 3;

// The original game's files per slot, as the game names them; tried after the engine's paths in
// the game's VFS (so a mod's replacement of Shot01.wav is what plays).
std::span<const std::string_view> legacy_combat_paths(CombatSlot slot);

struct CombatSoundSet {
    std::array<std::vector<CombatClip>, kCombatSlotCount> near;
    // Shots heard from afar: low-passed copies of `near`, made by load_combat_sounds (or by
    // make_far_copies) for the guns, in kGunSlots order (Pistol, Rifle, Smg).
    std::array<std::vector<CombatClip>, kGunSlots.size()> far;
    std::array<bool, kCombatSlotCount> synthesized{}; // the slot holds a stand-in
    const std::vector<CombatClip>& slot(CombatSlot s) const { return near[static_cast<std::size_t>(s)]; }
};

// Reads every slot as the header says and fills what is still empty with stand-ins.
CombatSoundSet load_combat_sounds(const vfs::Vfs& game, SoundLibrary& game_library, const vfs::Vfs* engine_assets,
                                  SoundLibrary* engine_library, const SoundLibrary::Log& log = {});
// Fills every empty slot with a synthesized stand-in (deterministic), and the far shots.
void synthesize_combat_sounds(CombatSoundSet& set, std::uint32_t sample_rate = 22050);
// The far copies of the shots: each near clip low-passed at `cutoff_hz`.
void make_far_copies(CombatSoundSet& set, float cutoff_hz = 1400);
// A clip low-passed (two one-pole stages) at `cutoff_hz`, with a short soft tail; mono or stereo.
CombatClip low_passed(const model::SoundClip& clip, float cutoff_hz);

// What a view asks to hear. `delay`: seconds before the sound leaves its place (an impact: the
// bullet's travel), on top of the time it takes to reach the listener.
struct CombatCue {
    enum class Kind : std::uint8_t { Shot, Impact, Fist };
    Kind kind = Kind::Shot;
    Vec3 position;
    bool rifle = false;                  // Shot
    bool smg = false;                    // Shot from a vehicle (wins over `rifle`)
    CombatSlot impact = CombatSlot::Hard; // Impact: Flesh, Vest, Metal, Glass, Hard or Ground
    float enclosure = 0;                 // Shot: 0 open ground .. 1 a street between houses (echo)
    float delay = 0;
    std::uint32_t key = 0;               // Fist: who hits (one fight sound at a time per fighter)
    std::uint32_t seed = 0;
};

struct CombatSoundSettings {
    float speed_of_sound = 343.0f * 50.0f; // world units per second
    float near_distance = 100.0f * 50.0f;  // farther than this: the far copy
    Attenuation shot_attenuation{6.0f * 50.0f, 900.0f * 50.0f, 0.8f};
    Attenuation impact_attenuation{3.0f * 50.0f, 60.0f * 50.0f, 1.5f};
    Attenuation fist_attenuation{3.0f * 50.0f, 50.0f * 50.0f, 1.5f};
    float echo = 0.5f;                // gain of the first echo at enclosure 1 (the second is half)
    float fist_interval = 1.2f;       // seconds between fight sounds of one fighter
    std::uint8_t shot_priority = 190; // below explosions (200), above fire loops
    std::uint8_t impact_priority = 120;
    std::uint8_t echo_priority = 90;
    std::size_t max_waiting = 48;     // voices on their way; the latest to arrive gives way
    float volume = 1;
};

struct CombatSoundStats {
    std::uint64_t cues = 0;
    std::uint64_t played = 0;
    std::uint64_t echoes = 0;
    std::uint64_t dropped = 0; // too far, no sound, or the queue was full
    std::size_t waiting = 0;
};

class CombatSounds {
  public:
    CombatSounds(Engine& engine, CombatSoundSet sounds, CombatSoundSettings settings = {});

    // Queues the cues; `listener` is where the sound travels to (the latest one).
    void play(std::span<const CombatCue> cues, const Listener& listener);
    // Once per frame: starts what has reached the listener. `dt`: seconds since the last call.
    void update(float dt);
    void clear() { waiting_.clear(); }

    CombatSoundSettings& settings() noexcept { return settings_; }
    const CombatSoundSet& sounds() const noexcept { return sounds_; }
    CombatSoundStats stats() const noexcept {
        CombatSoundStats s = stats_;
        s.waiting = waiting_.size();
        return s;
    }

  private:
    struct Waiting {
        CombatClip clip;
        VoiceParams params;
        float wait = 0;
    };
    void queue(const CombatClip& clip, const VoiceParams& params, float wait);
    const CombatClip* pick(const std::vector<CombatClip>& clips, std::uint32_t seed) const;

    Engine& engine_;
    CombatSoundSet sounds_;
    CombatSoundSettings settings_;
    std::vector<Waiting> waiting_;
    std::array<std::pair<std::uint32_t, double>, 16> fighters_{}; // key, last fight sound
    double clock_ = 0;
    CombatSoundStats stats_;
};

} // namespace oe::audio

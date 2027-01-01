#pragma once
// Sound in the viewer (--audio): plays a map's Sound entities, the original
// game's ambient areas, around the camera, and the fires (audio::FireSounds).

#include "oe/audio/ambience.hpp"
#include "oe/audio/combat.hpp"
#include "oe/audio/engine.hpp"
#include "oe/audio/fire.hpp"
#include "oe/audio/library.hpp"
#include "oe/audio/script_sounds.hpp"
#include "oe/audio/thunder.hpp"
#include "oe/model/fire.hpp"
#include "oe/render/camera.hpp"
#include "game_link.hpp"
#include "oe/vfs/vfs.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace oe::viewer {

class ViewerAudio {
public:
    // Opens the audio device and starts reading the map's sounds in the
    // background. Null (after printing why) if there is no audio device. `engine_data` is the
    // engine's own data folder (docs/presentation.md "Engine data folder", D-123): the sounds the
    // base game lacks, such as thunder, are read from it when the game and its mods have none.
    static std::unique_ptr<ViewerAudio> start(const vfs::Vfs& vfs, const std::string& map_path,
                                              const std::filesystem::path& engine_data = {});
    // The same without a device, for exports: everything of the map is loaded before this returns, and
    // samples are made only by render(). `vfs` must outlive it.
    static std::unique_ptr<ViewerAudio> offline(const vfs::Vfs& vfs, const std::string& map_path,
                                                const std::filesystem::path& engine_data = {});
    virtual ~ViewerAudio() = default;

    // Offline only: mixes exactly these interleaved stereo samples (48000 a second), streams included.
    // With a device it writes silence.
    virtual void render(std::span<float> stereo) = 0;
    // Speed and pitch of the world's sounds, for slow motion: 1 normal, 0.25..2.
    virtual void set_rate(float rate) = 0;
    // After a jump in time: stops the world's sounds that would carry over (ambience and music go on).
    virtual void restart() = 0;

    // Once per frame: moves the listener with the camera, starts areas that have
    // loaded, and plays the fires of `fire` (null: none). `dt`: seconds since the
    // previous call. `from_camera`: heard from the camera itself (photo mode, Studio) instead of from
    // above the point it looks at.
    virtual void update(const render::Camera& camera, const model::FireFrame* fire, float dt, float aspect,
                        bool from_camera) = 0;

    // A lightning bolt hit `position`, `distance` away from the listener, `delay` seconds from now;
    // the thunder follows after the sound has travelled (audio::ThunderSounds). Dropped while the
    // thunder recordings are still loading.
    virtual void thunder(Vec3 position, float distance, float loudness, std::uint32_t seed, float delay) = 0;
    virtual const audio::ThunderSounds* thunder_sounds() const = 0;

    // With --sim, once per frame before update(): the shots, impacts and fist fights of this frame
    // (CombatView::cues), heard after their sound has travelled (audio::CombatSounds). Dropped while
    // the combat sounds are still loading.
    virtual void combat(std::span<const audio::CombatCue> cues) = 0;
    virtual const audio::CombatSounds* combat_sounds() const = 0;

    // With --sim, once per frame before update(): plays the sounds the scripts started, as
    // of `view`, following their objects. `paused`: the simulation stands still.
    // `extra`: sounds the view adds (ContaminationSounds), with ids of their own.
    virtual void script_sounds(const GameLink::View& view, bool paused,
                               std::span<const audio::ScriptSoundState> extra) = 0;
    virtual const audio::ScriptSoundPlayer& script_sound_player() const = 0;

    // Device & listener info.
    virtual std::string device_name() const = 0;
    virtual std::uint32_t device_sample_rate() const = 0;
    virtual std::uint32_t device_buffer_frames() const = 0;
    virtual audio::Listener last_listener() const = 0;

    // Master and per-bus volume / mute.
    virtual float master_volume() const = 0;
    virtual void set_master_volume(float volume) = 0;
    virtual bool master_muted() const = 0;
    virtual void set_master_muted(bool muted) = 0;
    virtual float bus_volume(audio::Bus bus) const = 0;
    virtual void set_bus_volume(audio::Bus bus, float volume) = 0;
    virtual bool bus_muted(audio::Bus bus) const = 0;
    virtual void set_bus_muted(audio::Bus bus, bool muted) = 0;

    // Doppler.
    virtual bool doppler_enabled() const = 0;
    virtual void set_doppler_enabled(bool enabled) = 0;
    virtual float doppler_scale() const = 0;
    virtual void set_doppler_scale(float scale) = 0;

    // Engine, ambience, fire, and library inspection.
    virtual audio::Engine& engine() = 0;
    virtual const audio::Engine& engine() const = 0;
    virtual audio::AmbientField& ambience() = 0;
    virtual const audio::AmbientField& ambience() const = 0;
    virtual audio::FireSounds* fire_sounds() = 0;
    virtual double fire_update_us() const = 0;
    virtual const audio::SoundLibrary& library() const = 0;
};

} // namespace oe::viewer

#pragma once
// Sound in the viewer (--audio): plays a map's Sound entities, the original
// game's ambient areas, around the camera, and the fires (audio::FireSounds).

#include "oe/audio/ambience.hpp"
#include "oe/audio/engine.hpp"
#include "oe/audio/fire.hpp"
#include "oe/audio/library.hpp"
#include "oe/audio/script_sounds.hpp"
#include "oe/model/fire.hpp"
#include "oe/render/camera.hpp"
#include "oe/sim/runner.hpp"
#include "oe/vfs/vfs.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oe::viewer {

class ViewerAudio {
public:
    // Opens the audio device and starts reading the map's sounds in the
    // background. Null (after printing why) if there is no audio device.
    static std::unique_ptr<ViewerAudio> start(const vfs::Vfs& vfs, const std::string& map_path);
    virtual ~ViewerAudio() = default;

    // Once per frame: moves the listener with the camera, starts areas that have
    // loaded, and plays the fires of `fire` (null: none). `dt`: seconds since the
    // previous call.
    virtual void update(const render::OrbitCamera& camera, const model::FireFrame* fire, float dt) = 0;

    // With --sim, once per frame before update(): plays the sounds the scripts started, as
    // of `view`, following their objects. `paused`: the simulation stands still.
    virtual void script_sounds(const sim::SimRunner::View& view, bool paused) = 0;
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

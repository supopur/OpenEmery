// Script sounds (Audio::PlaySample…, GameObject::AttachSound), music and the volume of a
// map's ambient sounds. They are state of the simulation (oe/sim/sounds.hpp, docs/sim.md
// "Script sounds and messages" and "Script camera and sound"): every change is a command,
// and a view plays what it finds there.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <cmath>
#include <string>

namespace oe::legacy_api {
namespace {

bool finite(const Vector& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// The handle of the new sound, or 0: no simulation, no file, or not a sound (**likely** what
// the original answers: IsPlaying is false for it).
int play(const char* file, oe::Vec3 position, bool positional, bool loop) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !file || !*file) {
        return 0;
    }
    const std::string path = file;
    const float length = script::detail::sound_length(path);
    if (length <= 0) {
        return 0;
    }
    const std::uint32_t id = s->next_sound_id();
    bridge::execute(sim::cmd::PlaySound{path, position, positional, loop, length, sim::kNoObject});
    return s->find_sound(id) ? static_cast<int>(id) : 0;
}

bool known(int id) {
    const sim::Simulation* s = bridge::simulation();
    return s && id > 0 && s->find_sound(static_cast<std::uint32_t>(id));
}

void attach_sound(const Actor& a, int id, bool attach) {
    const sim::ObjectId object = bridge::as_object(a);
    if (object && known(id)) {
        bridge::execute(sim::cmd::AttachSound{object, static_cast<std::uint32_t>(id), attach});
    }
}

void set_ambient(const char* name, float volume, bool by_file) {
    if (bridge::simulation() && name && *name && std::isfinite(volume)) {
        bridge::execute(sim::cmd::SetAmbientVolume{name, volume, by_file});
    }
}

} // namespace

int Audio::PlaySample(const char* file) { return play(file, {}, false, false); }

// The third argument loops the sample (the sirens pass true and stop it themselves).
int Audio::PlaySample3D(const char* file, const Vector& position, bool loop) {
    return finite(position) ? play(file, bridge::vec_from_legacy(position), true, loop) : 0;
}

int Audio::PlaySample3D(const char* file, float x, float y, float z) {
    return Audio::PlaySample3D(file, Vector(x, y, z), false);
}

void Audio::PlaySample3D(int id, const Vector& position, bool loop) {
    if (known(id) && finite(position)) {
        const auto mode = loop ? sim::cmd::SoundLoop::Repeat : sim::cmd::SoundLoop::Once;
        bridge::execute(sim::cmd::MoveSound{static_cast<std::uint32_t>(id), bridge::vec_from_legacy(position),
                                           mode});
    }
}

void Audio::StopSample(int id) {
    if (known(id)) {
        bridge::execute(sim::cmd::StopSound{static_cast<std::uint32_t>(id)});
    }
}

bool Audio::IsPlaying(int id) {
    const sim::Simulation* s = bridge::simulation();
    return s && id > 0 && s->sound_playing(static_cast<std::uint32_t>(id));
}

// The third argument's meaning is **unknown** (the sirens pass true); it changes nothing here.
void Audio::UpdatePos(int id, const Vector& position, const bool) {
    if (known(id) && finite(position)) {
        bridge::execute(sim::cmd::MoveSound{static_cast<std::uint32_t>(id), bridge::vec_from_legacy(position)});
    }
}

// **likely**: 0 silent to 1 full.
void Audio::SetVolume(int id, float volume) {
    if (known(id) && std::isfinite(volume)) {
        bridge::execute(sim::cmd::SetSoundVolume{static_cast<std::uint32_t>(id), volume});
    }
}

// The second argument is **likely** the intensity to start at (every call passes 0).
void Audio::PlaySoundtrack(const char* name, float level) {
    if (bridge::simulation() && name) {
        bridge::execute(sim::cmd::PlayMusic{name, level});
    }
}

void Audio::StopSoundtrack() {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::PlayMusic{{}, 0.0f});
    }
}

void Audio::SetMusicLevel(float level) {
    if (bridge::simulation() && std::isfinite(level)) {
        bridge::execute(sim::cmd::SetMusicLevel{level});
    }
}

float Audio::GetMusicLevel() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->script_audio().music_level : 0.0f;
}

void Game::SetAmbientSoundVolumeByName(const char* name, float volume) {
    set_ambient(name, volume, false);
}

void Game::SetAmbientSoundVolumeBySound(const char* file, float volume) { set_ambient(file, volume, true); }

// **likely**: the area falls silent.
void Game::StopAmbientSound(const char* name) { set_ambient(name, 0.0f, false); }

void GameObject::AttachSound(int id) { attach_sound(*this, id, true); }
void GameObject::UnattachSound(int id) { attach_sound(*this, id, false); }
void Actor::AttachSound(int id) { attach_sound(*this, id, true); }
void Actor::UnattachSound(int id) { attach_sound(*this, id, false); }

} // namespace oe::legacy_api

// Script sounds (Audio::PlaySample…, GameObject::AttachSound). They are state of the
// simulation (oe/sim/sounds.hpp, docs/sim.md "Script sounds and messages"): every change is
// a command, and a view plays what it finds there.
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

} // namespace

int Audio::PlaySample(const char* file) { return play(file, {}, false, false); }

// The third argument loops the sample (the sirens pass true and stop it themselves).
int Audio::PlaySample3D(const char* file, const Vector& position, bool loop) {
    return finite(position) ? play(file, bridge::vec_from_legacy(position), true, loop) : 0;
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

void GameObject::AttachSound(int id) { attach_sound(*this, id, true); }
void GameObject::UnattachSound(int id) { attach_sound(*this, id, false); }
void Actor::UnattachSound(int id) { attach_sound(*this, id, false); }

} // namespace oe::legacy_api

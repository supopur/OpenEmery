#include "oe/audio/script_sounds.hpp"
#include "oe/audio/ambience.hpp"
#include "oe/vfs/path.hpp"

#include <cmath>

namespace oe::audio {

void ScriptSoundState::follow(Vec3 from, Vec3 to, float alpha, float seconds, bool continuous) {
    const Vec3 step{to.x - from.x, to.y - from.y, to.z - from.z};
    position = {from.x + step.x * alpha, from.y + step.y * alpha, from.z + step.z * alpha};
    velocity = continuous && seconds > 0 ? Vec3{step.x / seconds, step.y / seconds, step.z / seconds} : Vec3{};
}

void ScriptSoundPlayer::update(std::span<const ScriptSoundState> sounds, bool paused) {
    ++update_;
    for (const ScriptSoundState& s : sounds) {
        Vec3 velocity = s.velocity;
        const float speed =
            std::sqrt(velocity.x * velocity.x + velocity.y * velocity.y + velocity.z * velocity.z);
        if (!(speed <= settings_.max_speed)) {
            velocity = {};
        }
        const bool effect = s.positional && s.bus == Bus::Effects;
        const float volume = paused ? 0.0f : s.volume * (effect ? settings_.positional_effect_gain : 1.f);
        auto [it, added] = voices_.try_emplace(s.id);
        it->second.seen = update_;
        if (added) {
            VoiceParams p;
            p.bus = s.bus;
            p.volume = volume;
            p.priority = settings_.priority;
            // Weather beds use the same mounted ambient clips as the map. Route once
            // on voice creation, not on every volume update during a crossfade.
            if (s.bus == Bus::Effects && s.loop && !s.positional &&
                vfs::fold_case(vfs::parse(s.path).path).starts_with("audio/ambient/")) {
                p.bus = Bus::Ambience;
                p.priority = AmbienceSettings{}.priority;
            }
            p.loop = s.loop;
            p.positional = s.positional;
            p.position = s.position;
            p.velocity = velocity;
            p.attenuation = settings_.attenuation;
            // A missing or broken file gives no clip and so no voice; the entry stays, so
            // that it is not looked up again every frame.
            it->second.id = engine_.play(library_.clip(s.path), p);
        } else if (it->second.id.valid()) {
            engine_.set_loop(it->second.id, s.loop);
            engine_.set_volume(it->second.id, volume);
            if (s.positional) {
                engine_.set_position(it->second.id, s.position, velocity);
            }
        }
    }
    std::erase_if(voices_, [&](const auto& v) {
        if (v.second.seen == update_) {
            return false;
        }
        engine_.stop(v.second.id, settings_.fade_out_seconds);
        return true;
    });
}

void ScriptSoundPlayer::clear() {
    for (const auto& [id, v] : voices_) {
        engine_.stop(v.id, settings_.fade_out_seconds);
    }
    voices_.clear();
}

std::size_t ScriptSoundPlayer::playing() const {
    std::size_t n = 0;
    for (const auto& [id, v] : voices_) {
        n += v.id.valid() && engine_.playing(v.id);
    }
    return n;
}

VoiceId ScriptSoundPlayer::voice(std::uint32_t id) const {
    const auto it = voices_.find(id);
    return it == voices_.end() ? VoiceId{} : it->second.id;
}

} // namespace oe::audio

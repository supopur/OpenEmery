// Script sounds and messages (sounds.hpp; docs/sim.md, "Script sounds and messages").
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/rotor.hpp"
#include "oe/sim/simulation.hpp"

#include "oe/sim/water_air.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {

std::string rotor_path(const model::CompatRules& rules, bool technical, RotorClip clip) {
    const auto it = rules.lists.find(technical ? "technical_rotor_samples" : "rotor_samples");
    if (it != rules.lists.end() && it->second.size() == 3)
        return it->second[static_cast<std::size_t>(clip)];
    const char* suffix = clip == RotorClip::Start ? "02.wav" : clip == RotorClip::Loop ? "01.wav" : "03.wav";
    return std::string(technical ? kTechnicalRotorPrefix : kRotorPrefix) + suffix;
}

namespace {
using SoundCommands = CommandSet<cmd::PlaySound, cmd::StopSound, cmd::MoveSound, cmd::AttachSound,
                                 cmd::SetSoundVolume, cmd::ShowMessage>;

auto find_in(auto& sounds, std::uint32_t id) {
    const auto it = std::lower_bound(sounds.begin(), sounds.end(), id,
                                     [](const ScriptSound& s, std::uint32_t v) { return s.id < v; });
    return it != sounds.end() && it->id == id ? it : sounds.end();
}

} // namespace

const ScriptSound* Simulation::find_sound(std::uint32_t id) const {
    const auto it = find_in(sounds_, id);
    return it == sounds_.end() ? nullptr : &*it;
}

bool Simulation::sound_playing(std::uint32_t id) const {
    const ScriptSound* s = find_sound(id);
    return s && (s->loop || static_cast<double>(tick_ - s->start_tick) * base_dt_ < static_cast<double>(s->length));
}

bool Simulation::apply_sounds(const CommandMessage& msg) {
    return SoundCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!SoundCommands::contains<T>) {
                return false;
            } else {
                auto reject = [&](const char* why) {
                    events_.push_back(
                        event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()), why});
                };
                if (msg.issuer != kSystemPlayer) {
                    reject("sounds and messages are for scripts");
                    return true;
                }
                if constexpr (std::is_same_v<T, cmd::PlaySound>) {
                    if (c.path.empty() || sounds_.size() >= kMaxScriptSounds) {
                        reject(c.path.empty() ? "a sound needs a file" : "too many sounds");
                        return true;
                    }
                    ScriptSound s;
                    s.id = next_sound_id_++;
                    s.path = c.path;
                    s.position = c.position;
                    s.positional = c.positional;
                    s.loop = c.loop;
                    s.length = std::max(0.0f, c.length);
                    s.start_tick = tick_;
                    if (const std::uint32_t slot = world_.slot(c.object); slot != World::kNoSlot) {
                        s.object = c.object;
                        if (!(world_.flags(slot) & kUnplaced)) s.position = world_.position(slot);
                    }
                    sounds_.push_back(std::move(s));
                } else if constexpr (std::is_same_v<T, cmd::ShowMessage>) {
                    if (messages_.size() >= kKeptMessages) {
                        messages_.erase(messages_.begin());
                    }
                    messages_.push_back({++message_seq_, c.kind, c.object, c.text, c.duration, c.color});
                } else {
                    const auto it = find_in(sounds_, c.sound);
                    if (it == sounds_.end()) {
                        return true; // it ended: scripts keep old handles
                    }
                    if constexpr (std::is_same_v<T, cmd::StopSound>) {
                        auto* owner = world_.mover(it->object);
                        if (owner && owner->rotor_sound == it->id)
                            owner->rotor_muted = owner->rotor != Mover::RotorPhase::Idle;
                        if (it->object && (!owner || owner->rotor_sound != it->id) && sound_playing(it->id)) {
                            world_.events().raise({"SoundEnded", it->object, {}, static_cast<int>(it->id),
                                                   0, 0.0f, {}, 0});
                        }
                        sounds_.erase(it);
                    } else if constexpr (std::is_same_v<T, cmd::MoveSound>) {
                        it->position = c.position;
                        if (c.loop != cmd::SoundLoop::Keep && sound_playing(c.sound)) {
                            // A siren finishes its current pass. Preserve the handle so
                            // the script can poll IsPlaying before playing the tail.
                            if (it->loop && c.loop == cmd::SoundLoop::Once && it->length > 0) {
                                const auto ticks = tick_ - it->start_tick;
                                const double elapsed = static_cast<double>(ticks) * base_dt_;
                                const double phase = std::fmod(elapsed, it->length);
                                it->start_tick = tick_ - static_cast<std::uint64_t>(phase / base_dt_);
                            }
                            it->loop = c.loop == cmd::SoundLoop::Repeat;
                        }
                    } else if constexpr (std::is_same_v<T, cmd::SetSoundVolume>) {
                        it->volume = std::clamp(c.volume, 0.0f, 1.0f);
                        if (auto* owner = world_.mover(it->object); owner && owner->rotor_sound == it->id)
                            owner->rotor_volume = it->volume;
                    } else {
                        const std::uint32_t slot = world_.slot(c.object);
                        if (slot == World::kNoSlot) {
                            reject("no such object");
                        } else if (c.attach) {
                            it->object = c.object;
                            if (!(world_.flags(slot) & kUnplaced)) it->position = world_.position(slot);
                        } else if (it->object == c.object) {
                            sounds_.erase(it);
                        }
                    }
                }
                return true;
            }
        },
        msg.command, false);
}

void Simulation::stop_attached_loops(ObjectId object) {
    const Mover* m = world_.mover(object);
    const std::uint32_t rotor = m ? m->rotor_sound : 0; // update_sounds silences it
    std::vector<std::uint32_t> ended;
    for (const auto& s : sounds_) {
        if (s.object == object && s.loop && s.id != rotor) ended.push_back(s.id);
    }
    for (const auto id : ended) apply(CommandMessage{kSystemPlayer, cmd::StopSound{id}});
}

void Simulation::update_sounds() {
    // A helicopter owns one positional voice. Startup can outlast the animation,
    // so crossing the height threshold alone must not replace a playing sample.
    using Phase = Mover::RotorPhase;
    for (auto& m : world_.movers()) {
        if (m.params.mover_class != MoverClass::Airplane && m.rotor == Phase::Idle && !m.rotor_sound)
            continue;
        const auto role = vehicle_type(m.id);
        const bool technical = role == model::vehicle_type::kThwRescueHeli;
        const bool helicopter = is_service_helicopter(role) || role == model::vehicle_type::kTvHeli;
        const auto at = world_.position(m.slot);
        const bool active = helicopter && !(world_.flags(m.slot) & (kUnplaced | kHidden)) &&
                            !fire_.destroyed(m.id);
        const auto stage = !m.actions.empty() && m.actions.front().type == Action::Type::Fly
                               ? m.actions.front().phase : 0;
        const bool aloft = active && at.z > landing_height(at) + kHeliGroundClearance;
        Phase next = Phase::Idle;
        if (active) {
            if (stage == kFlightStarting) next = Phase::Starting;
            else if (stage == kFlightStopping) next = Phase::Stopping;
            else if (aloft || stage == kFlightCruising || stage == kFlightDescending ||
                     stage == kFlightTurning || stage == kFlightGoAround) next = Phase::Flying;
        }
        auto silence = [&] {
            const bool muted = m.rotor_muted;
            if (m.rotor_sound) apply(CommandMessage{kSystemPlayer, cmd::StopSound{m.rotor_sound}});
            m.rotor_sound = 0;
            m.rotor_muted = muted; // changing samples is not a script stop
        };
        const auto& samples = technical ? setup_.technical_rotor : setup_.rotor;
        auto play = [&](RotorClip clip, float length) {
            // A script's volume (a mission fades its helicopter) carries to the next sample.
            const float volume = m.rotor_volume;
            silence();
            if (m.rotor_muted || length <= 0 || sounds_.size() >= kMaxScriptSounds) return;
            auto path = rotor_path(setup_.compat, technical, clip);
            const bool loop = clip == RotorClip::Loop;
            m.rotor_sound = next_sound_id();
            apply(CommandMessage{kSystemPlayer, cmd::PlaySound{std::move(path), at, true, loop, length, m.id}});
            if (volume != 1.f) apply(CommandMessage{kSystemPlayer, cmd::SetSoundVolume{m.rotor_sound, volume}});
        };
        if (m.rotor != next) {
            const auto& clips = setup_.compat.rotor_animations;
            const auto& clip = next == Phase::Starting ? clips.start : next == Phase::Stopping ? clips.stop
                                  : next == Phase::Flying ? clips.loop : clips.idle;
            const auto& current = world_.anim_state(m.id).animation;
            if (current.empty() || m.rotor_animation) {
                apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{m.id, cmd::AnimOp::Play, clip}});
                m.rotor_animation = true;
            }
            if (next == Phase::Idle) m.rotor_muted = false;
            if (next == Phase::Starting || next == Phase::Stopping) {
                events_.push_back(event::RotorDust{m.id, at, time()});
                if (next == Phase::Starting) play(RotorClip::Start, samples.start);
                else play(RotorClip::Stop, samples.stop);
            }
            if (next == Phase::Idle && m.rotor != Phase::Stopping) silence();
            m.rotor = next;
        }
        if (!active && m.rotor_sound) silence();
        if (aloft && next == Phase::Flying && !m.rotor_muted && !sound_playing(m.rotor_sound))
            play(RotorClip::Loop, samples.loop);
        if (m.rotor_sound && !find_sound(m.rotor_sound)) m.rotor_sound = 0;
    }

    std::erase_if(sounds_, [&](ScriptSound& s) {
        if (s.object) {
            if (const std::uint32_t slot = world_.slot(s.object); slot != World::kNoSlot) {
                if (!(world_.flags(slot) & kUnplaced)) s.position = world_.position(slot);
            } else if (s.loop) {
                return true; // nothing would ever stop it
            } else {
                s.object = kNoObject;
            }
        }
        // Notify at the end of playback, before the client replication grace period.
        const auto ticks = tick_ - s.start_tick;
        if (s.object && !s.loop && ticks > 0 && static_cast<double>(ticks - 1) * base_dt_ < s.length &&
            static_cast<double>(ticks) * base_dt_ >= s.length) {
            const auto* owner = world_.mover(s.object);
            if (!owner || owner->rotor_sound != s.id)
                world_.events().raise({"SoundEnded", s.object, {}, static_cast<int>(s.id), 1, 0.0f, {}, 0});
        }
        return !s.loop && static_cast<double>(ticks) * base_dt_ >= static_cast<double>(s.length + kScriptSoundLinger);
    });
}

} // namespace oe::sim

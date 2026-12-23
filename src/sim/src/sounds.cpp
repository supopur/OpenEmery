// Script sounds and messages (sounds.hpp; docs/sim.md, "Script sounds and messages").
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace oe::sim {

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
    return s && (s->loop || static_cast<double>(tick_ - s->start_tick) * dt_ < static_cast<double>(s->length));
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
                        event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(msg.command.index()), why});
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
                        if (it->object && sound_playing(it->id)) {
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

void Simulation::update_sounds() {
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
        if (s.object && !s.loop && ticks > 0 && static_cast<double>(ticks - 1) * dt_ < s.length &&
            static_cast<double>(ticks) * dt_ >= s.length) {
            world_.events().raise({"SoundEnded", s.object, {}, static_cast<int>(s.id), 1, 0.0f, {}, 0});
        }
        return !s.loop && static_cast<double>(ticks) * dt_ >= static_cast<double>(s.length + kScriptSoundLinger);
    });
}

} // namespace oe::sim

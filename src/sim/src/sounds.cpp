// Script sounds and messages (sounds.hpp; docs/sim.md, "Script sounds and messages").
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <type_traits>

namespace oe::sim {

namespace {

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
    return std::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!std::is_same_v<T, cmd::PlaySound> && !std::is_same_v<T, cmd::StopSound> &&
                          !std::is_same_v<T, cmd::MoveSound> && !std::is_same_v<T, cmd::AttachSound> &&
                          !std::is_same_v<T, cmd::SetSoundVolume> && !std::is_same_v<T, cmd::ShowMessage>) {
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
                        s.position = world_.position(slot);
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
                        sounds_.erase(it);
                    } else if constexpr (std::is_same_v<T, cmd::MoveSound>) {
                        it->position = c.position;
                    } else if constexpr (std::is_same_v<T, cmd::SetSoundVolume>) {
                        it->volume = std::clamp(c.volume, 0.0f, 1.0f);
                    } else {
                        const std::uint32_t slot = world_.slot(c.object);
                        if (slot == World::kNoSlot) {
                            reject("no such object");
                        } else if (c.attach) {
                            it->object = c.object;
                            it->position = world_.position(slot);
                        } else if (it->object == c.object) {
                            sounds_.erase(it);
                        }
                    }
                }
                return true;
            }
        },
        msg.command);
}

void Simulation::update_sounds() {
    std::erase_if(sounds_, [&](ScriptSound& s) {
        if (s.object) {
            if (const std::uint32_t slot = world_.slot(s.object); slot != World::kNoSlot) {
                s.position = world_.position(slot);
            } else if (s.loop) {
                return true; // nothing would ever stop it
            } else {
                s.object = kNoObject;
            }
        }
        return !s.loop && static_cast<double>(tick_ - s.start_tick) * dt_ >=
                              static_cast<double>(s.length + kScriptSoundLinger);
    });
}

} // namespace oe::sim

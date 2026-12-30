// Effects a script places in the world (effects.hpp). The simulation only keeps them: it ends them
// with their time or their object, and every client draws them. No tick step: an ended effect is
// skipped by every read and dropped at the next command.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::sim {
namespace {

bool finite3(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool colour_ok(Vec3 c) {
    return finite3(c) && c.x >= 0 && c.x <= 1 && c.y >= 0 && c.y <= 1 && c.z >= 0 && c.z <= 1;
}

bool strength_ok(model::PlacedKind kind, float strength) {
    return std::isfinite(strength) && strength >= 0 &&
           strength <= (kind == model::PlacedKind::Light ? kMaxLightStrength : 1.0f);
}

// What GetColor answers for particles nobody tinted (the view draws the kind's own gradient).
Vec3 own_colour(model::PlacedKind kind) {
    switch (kind) {
    case model::PlacedKind::Steam:
        return {0.85f, 0.87f, 0.90f};
    case model::PlacedKind::Dust:
        return {0.42f, 0.36f, 0.28f};
    case model::PlacedKind::Sparks:
        return {1.0f, 0.65f, 0.2f};
    case model::PlacedKind::Flames:
        return {1.0f, 0.45f, 0.1f};
    default:
        return {0.20f, 0.18f, 0.16f};
    }
}

} // namespace

bool Simulation::effect_live(const PlacedScriptEffect& e) const {
    return e.end > time() && (!e.shown.object || world_.exists(e.shown.object));
}

// PushActionEmitParticles: the effect lives a moment longer than each tick of the work, so it ends by
// itself however the action ends. Action::path is the effect, 0 before the first tick.
void Simulation::keep_work_dust(const Mover& m, Action& a) {
    constexpr float kLinger = 0.3f, kReach = 60;
    const auto at = std::ranges::find(effects_, a.path, [](const PlacedScriptEffect& e) { return e.shown.id; });
    if (a.path && at != effects_.end()) {
        at->end = time() + kLinger;
        return;
    }
    if (a.path) return; // stopped by a script, or there was no room for it
    const auto before = last_effect_;
    std::erase_if(effects_, [this](const PlacedScriptEffect& e) { return !effect_live(e); });
    cmd::PlaceEffect c;
    c.kind = a.agent;
    c.object = m.id;
    c.position = {kReach, 0, 10}; // on the ground in front of it
    c.size = 40;
    c.strength = 0.5f;
    c.seconds = kLinger;
    a.path = place_effect(c) || last_effect_ == before ? ~0u : last_effect_;
}

const ScriptEffect* Simulation::effect(std::uint32_t id) const {
    const auto at = std::lower_bound(effects_.begin(), effects_.end(), id,
                                     [](const PlacedScriptEffect& e, std::uint32_t i) { return e.shown.id < i; });
    return at != effects_.end() && at->shown.id == id && effect_live(*at) ? &at->shown : nullptr;
}

Vec3 Simulation::effect_position(const ScriptEffect& e) const {
    if (!e.object || !world_.exists(e.object)) {
        return e.position;
    }
    const std::uint32_t slot = world_.slot(e.object);
    const Mat3& r = world_.rotation(slot);
    const Vec3 at = world_.position(slot), o = e.position;
    return {at.x + r.m[0][0] * o.x + r.m[0][1] * o.y + r.m[0][2] * o.z,
            at.y + r.m[1][0] * o.x + r.m[1][1] * o.y + r.m[1][2] * o.z,
            at.z + r.m[2][0] * o.x + r.m[2][1] * o.y + r.m[2][2] * o.z};
}

bool Simulation::apply_effects(const CommandMessage& msg) {
    using Effects = CommandSet<cmd::PlaceEffect, cmd::ChangeEffect, cmd::StopEffect, cmd::SwitchParticles>;
    return Effects::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!Effects::contains<T>) {
                return false;
            } else {
                const char* why = nullptr;
                if (msg.issuer != kSystemPlayer) {
                    why = "only the game may do this";
                } else {
                    std::erase_if(effects_, [this](const PlacedScriptEffect& e) { return !effect_live(e); });
                    if constexpr (std::is_same_v<T, cmd::PlaceEffect>) {
                        why = place_effect(c);
                    } else if constexpr (std::is_same_v<T, cmd::ChangeEffect>) {
                        why = change_effect(c);
                    } else if constexpr (std::is_same_v<T, cmd::SwitchParticles>) {
                        if (world_.exists(c.object)) {
                            particles_[c.object.value] = c.on;
                        } else {
                            why = "no such object";
                        }
                    } else {
                        why = stop_effect(c);
                    }
                }
                if (why) {
                    rejection_ = why;
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), why});
                }
                return true;
            }
        },
        msg.command, false);
}

const char* Simulation::place_effect(const cmd::PlaceEffect& c) {
    if (c.kind > static_cast<std::uint8_t>(model::PlacedKind::Flames)) {
        return "there is no such effect";
    }
    const auto kind = static_cast<model::PlacedKind>(c.kind);
    const bool light = kind == model::PlacedKind::Light;
    if (c.object && !world_.exists(c.object)) {
        return "no such object";
    }
    if (!finite3(c.position) || !std::isfinite(c.size) || !std::isfinite(c.seconds) ||
        !strength_ok(kind, c.strength) || ((light || c.tinted) && !colour_ok(c.color))) {
        return "bad effect values";
    }
    if (c.object && (std::abs(c.position.x) > kMaxEffectOffset || std::abs(c.position.y) > kMaxEffectOffset ||
                     std::abs(c.position.z) > kMaxEffectOffset)) {
        return "the offset is too far";
    }
    if (c.size < (light ? kMinLightRadius : 1.0f) || c.size > (light ? kMaxLightRadius : kMaxEffectSize) ||
        c.seconds > kMaxEffectSeconds) {
        return "bad effect size or time";
    }
    if (effects_.size() >= kMaxEffects) {
        return "too many effects";
    }
    PlacedScriptEffect e;
    e.shown = {++last_effect_, kind, light || c.tinted, c.object, c.position,
               light || c.tinted ? c.color : own_colour(kind), c.size, c.strength};
    e.end = c.seconds > 0 ? time() + c.seconds : std::numeric_limits<double>::infinity();
    effects_.push_back(e);
    return nullptr;
}

const char* Simulation::change_effect(const cmd::ChangeEffect& c) {
    const auto at = std::find_if(effects_.begin(), effects_.end(),
                                 [&](const PlacedScriptEffect& e) { return e.shown.id == c.effect; });
    if (at == effects_.end()) {
        return "no such effect";
    }
    ScriptEffect& e = at->shown;
    if (c.what == 0 && finite3(c.value)) {
        e.position = c.value;
        e.object = {};
    } else if (c.what == 1 && strength_ok(e.kind, c.value.x)) {
        e.strength = c.value.x;
    } else if (c.what == 2 && colour_ok(c.value)) {
        e.color = c.value;
        e.tinted = true;
    } else {
        return "bad effect values";
    }
    return nullptr;
}

const char* Simulation::stop_effect(const cmd::StopEffect& c) {
    if (c.effect) {
        return std::erase_if(effects_, [&](const PlacedScriptEffect& e) { return e.shown.id == c.effect; })
                   ? nullptr
                   : "no such effect";
    }
    if (!c.object) {
        return "no such effect";
    }
    forget_effects(c.object);
    return nullptr;
}

void Simulation::forget_effects(ObjectId object) {
    std::erase_if(effects_, [object](const PlacedScriptEffect& e) { return e.shown.object == object; });
}

bool Simulation::particles_on(ObjectId object) const {
    const auto at = particles_.find(object.value);
    return at == particles_.end() || at->second;
}

void Simulation::write_effects(Snapshot& out) const {
    out.particle_switches.clear();
    for (const auto& [id, on] : particles_) {
        out.particle_switches.push_back({ObjectId{id}, on});
    }
    out.effects.clear();
    for (const PlacedScriptEffect& e : effects_) {
        if (!effect_live(e)) {
            continue;
        }
        // Nothing is drawn on an object that is not to be seen.
        if (e.shown.object && (world_.flags(world_.slot(e.shown.object)) & (kHidden | kUnplaced))) {
            continue;
        }
        out.effects.push_back(e.shown);
    }
}

} // namespace oe::sim

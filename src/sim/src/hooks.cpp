// Hooks (hooks.hpp, docs/sim.md "Hooks"): registrations, asking, and what each decision of the
// engine passes to a mod's script. Everything runs on the simulation thread, outside any
// parallel section, and never while a command is applied.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {

constexpr std::array<const char*, kHookKinds> kHookNames{"Damage", "Injure", "Ignite",
                                                         "Arrest", "AutoAttack", "Order"};
// HookTable::memory slots above the damage causes.
constexpr std::uint32_t kInjureSlot = 64, kIgniteSlot = 65;

} // namespace

const char* hook_name(HookKind kind) {
    const auto i = static_cast<std::size_t>(kind);
    return i < kHookKinds ? kHookNames[i] : "";
}

std::size_t hook_kind(std::string_view name) {
    std::size_t i = 0;
    while (i < kHookKinds && name != kHookNames[i]) {
        ++i;
    }
    return i;
}

bool HookTable::set(HookKind kind, std::uint32_t script, std::string_view callback) {
    const auto k = static_cast<std::size_t>(kind);
    if (k >= kHookKinds || callback.empty() || callback.size() > kMaxHookCallbackLength) {
        return false;
    }
    auto& hooks = list[k];
    const auto it = std::find_if(hooks.begin(), hooks.end(), [&](const HookRegistration& r) {
        return r.script == script;
    });
    if (it != hooks.end()) {
        it->callback = std::string(callback);
        it->failures = 0;
    } else {
        if (hooks.size() >= kMaxHooksPerKind) {
            return false;
        }
        hooks.push_back({script, std::string(callback), 0});
    }
    mask |= 1u << k;
    memory.clear(); // the new hook is asked at once
    attacks.clear();
    return true;
}

bool HookTable::clear(HookKind kind, std::uint32_t script, std::string_view callback) {
    const auto k = static_cast<std::size_t>(kind);
    if (k >= kHookKinds) {
        return false;
    }
    for (std::size_t i = 0; i < list[k].size(); ++i) {
        if (list[k][i].script == script && list[k][i].callback == callback) {
            erase(kind, i);
            return true;
        }
    }
    return false;
}

void HookTable::erase(HookKind kind, std::size_t index) {
    const auto k = static_cast<std::size_t>(kind);
    list[k].erase(list[k].begin() + static_cast<std::ptrdiff_t>(index));
    if (list[k].empty()) {
        mask &= ~(1u << k);
    }
    memory.clear();
    attacks.clear();
}

void HookTable::forget(ObjectId object) {
    auto it = memory.lower_bound({object.value, 0});
    while (it != memory.end() && it->first.first == object.value) {
        it = memory.erase(it);
    }
    std::erase_if(attacks, [&](const auto& entry) {
        return entry.first.first == object.value || entry.first.second == object.value;
    });
}

void HookTable::expire(std::uint64_t tick) {
    std::erase_if(memory, [&](const auto& entry) { return entry.second.until <= tick; });
    std::erase_if(attacks, [&](const auto& entry) { return entry.second <= tick; });
}

bool Simulation::hooks_open(HookKind kind) const {
    return hooks_.has(kind) && hook_mute_ == 0 && !in_hook_ && hook_handler_;
}

std::uint64_t Simulation::hook_keep_ticks() const {
    const auto second = std::llround(1.0 / std::max(base_dt_, 1e-4f));
    return std::max<std::uint64_t>(1, static_cast<std::uint64_t>(second));
}

bool Simulation::apply_hooks(const CommandMessage& msg) {
    const auto* set = msg.command.get_if<cmd::SetHook>();
    const auto* clear = msg.command.get_if<cmd::ClearHook>();
    if (!set && !clear) {
        return false;
    }
    const auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
    } else if (set) {
        if (!hooks_.set(set->hook, set->script, set->callback)) {
            reject("no such hook, a bad callback name or too many hooks");
        }
        refresh_hook_gates();
    } else {
        if (!hooks_.clear(clear->hook, clear->script, clear->callback)) {
            reject("no such hook is set");
        }
        refresh_hook_gates();
    }
    return true;
}

// The person and fire systems get their gates only while somebody hooks them, so an unhooked
// decision costs one empty test.
void Simulation::refresh_hook_gates() {
    DamageGate damage;
    if (hooks_.has(HookKind::Damage)) {
        damage = [this](ObjectId object, ObjectId attacker, std::uint8_t cause, float amount, bool continuous,
                        float seconds, Vec3 point) {
            return hooked_damage(object, attacker, cause, amount, continuous, seconds, point);
        };
    }
    persons_.set_damage_gate(damage);
    fire_.set_damage_gate(std::move(damage));
    if (hooks_.has(HookKind::Injure)) {
        persons_.set_collapse_gate(
            [this](ObjectId person, std::uint8_t reason) { return hook_allows_collapse(person, reason); });
    } else {
        persons_.set_collapse_gate({});
    }
    if (hooks_.has(HookKind::Ignite)) {
        fire_.set_ignite_gate([this](ObjectId object) { return hook_allows_ignite(object); });
    } else {
        fire_.set_ignite_gate({});
    }
}

// Asks every registration in turn. A refusal ends the round; amounts go from one hook to the
// next. The script cannot change the registrations meanwhile (commands are refused).
Simulation::HookOutcome Simulation::run_hook(HookCall call) {
    HookOutcome out;
    out.amount = call.amount;
    if (!hooks_open(call.hook)) {
        return out;
    }
    const std::uint32_t slot = world_.slot(call.subject);
    if (slot != World::kNoSlot && call.point == Vec3{}) {
        call.point = world_.position(slot);
    }
    in_hook_ = true;
    ++hook_serial_;
    const auto kind = static_cast<std::size_t>(call.hook);
    std::size_t i = 0;
    while (i < hooks_.list[kind].size() && !out.denied) {
        call.script = hooks_.list[kind][i].script;
        call.callback = hooks_.list[kind][i].callback;
        call.amount = out.amount;
        const HookAnswer answer = hook_handler_(call);
        if (i >= hooks_.list[kind].size()) {
            break;
        }
        if (answer.status == HookAnswer::Status::Gone) {
            hooks_.erase(call.hook, i);
            continue;
        }
        if (answer.status == HookAnswer::Status::Failed) {
            if (++hooks_.list[kind][i].failures >= kMaxHookFailures) {
                call.dropped = true;
                (void)hook_handler_(call);
                call.dropped = false;
                hooks_.erase(call.hook, i);
                continue;
            }
        } else if (answer.status == HookAnswer::Status::Ok) {
            hooks_.list[kind][i].failures = 0;
            out.denied = answer.deny;
            if (std::isfinite(answer.amount) && answer.amount >= 0) {
                out.amount = answer.amount;
            }
        }
        ++i;
    }
    in_hook_ = false;
    if (!hooks_.has(call.hook)) {
        refresh_hook_gates(); // the last one was dropped
    }
    return out;
}

float Simulation::hooked_damage(ObjectId object, ObjectId attacker, std::uint8_t cause, float amount,
                                bool continuous, float seconds, Vec3 point) {
    if (!(amount > 0) || !hooks_open(HookKind::Damage)) {
        return amount;
    }
    HookCall call;
    call.hook = HookKind::Damage;
    call.subject = object;
    call.other = attacker;
    call.kind = cause;
    call.point = point;
    if (!continuous) {
        call.amount = amount;
        const HookOutcome out = run_hook(std::move(call));
        return out.denied ? 0.0f : out.amount;
    }
    // Asked at most once a second for this object and cause; the script sees what one second
    // would take, and the share it leaves holds until the next ask.
    const std::pair<std::uint32_t, std::uint32_t> key{object.value, cause};
    if (const auto it = hooks_.memory.find(key); it != hooks_.memory.end() && it->second.until > tick_) {
        return amount * it->second.factor;
    }
    const float rate = amount / (seconds > 0 ? seconds : dt_ > 0 ? dt_ : base_dt_);
    if (!(rate > 0) || !std::isfinite(rate)) {
        return amount;
    }
    call.amount = rate;
    const HookOutcome out = run_hook(std::move(call));
    const float factor = out.denied ? 0.0f : out.amount == rate ? 1.0f : out.amount / rate;
    hooks_.memory[key] = {tick_ + hook_keep_ticks(), std::isfinite(factor) ? factor : 1.0f};
    return amount * hooks_.memory[key].factor;
}

// A refused collapse or ignition is not asked again for the same object for a second.
bool Simulation::hook_allows_once(HookCall call, std::uint32_t slot) {
    const std::pair<std::uint32_t, std::uint32_t> key{call.subject.value, slot};
    if (const auto it = hooks_.memory.find(key); it != hooks_.memory.end() && it->second.until > tick_) {
        return false;
    }
    if (!run_hook(std::move(call)).denied) {
        return true;
    }
    hooks_.memory[key] = {tick_ + hook_keep_ticks(), 0.0f};
    return false;
}

bool Simulation::hook_allows_collapse(ObjectId person, std::uint8_t reason) {
    if (!hooks_open(HookKind::Injure)) {
        return true;
    }
    HookCall call;
    call.hook = HookKind::Injure;
    call.subject = person;
    call.other = persons_.damage_source().attacker;
    call.kind = reason;
    return hook_allows_once(std::move(call), kInjureSlot);
}

bool Simulation::hook_allows_ignite(ObjectId object) {
    if (!hooks_open(HookKind::Ignite)) {
        return true;
    }
    HookCall call;
    call.hook = HookKind::Ignite;
    call.subject = object;
    return hook_allows_once(std::move(call), kIgniteSlot);
}

bool Simulation::hook_allows_arrest(ObjectId suspect, ObjectId officer) {
    if (!hooks_open(HookKind::Arrest)) {
        return true;
    }
    HookCall call;
    call.hook = HookKind::Arrest;
    call.subject = suspect;
    call.other = officer;
    return !run_hook(std::move(call)).denied;
}

bool Simulation::hook_allows_attack(ObjectId attacker, ObjectId target, HookAttack how) {
    if (!hooks_open(HookKind::AutoAttack)) {
        return true;
    }
    const std::pair<std::uint32_t, std::uint32_t> key{attacker.value, target.value};
    if (const auto it = hooks_.attacks.find(key); it != hooks_.attacks.end() && it->second > tick_) {
        return false;
    }
    HookCall call;
    call.hook = HookKind::AutoAttack;
    call.subject = attacker;
    call.other = target;
    call.kind = static_cast<std::int32_t>(how);
    if (!run_hook(std::move(call)).denied) {
        return true;
    }
    hooks_.attacks[key] = tick_ + hook_keep_ticks();
    return false;
}

bool Simulation::allow_order(std::string_view command, ObjectId unit, ObjectId target, Vec3 point,
                             PlayerId player) {
    if (!hooks_open(HookKind::Order)) {
        return true;
    }
    HookCall call;
    call.hook = HookKind::Order;
    call.subject = unit;
    call.other = target;
    call.text = std::string(command);
    call.point = point;
    call.player = player;
    return !run_hook(std::move(call)).denied;
}

} // namespace oe::sim

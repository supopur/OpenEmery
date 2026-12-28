// Actions of mods (custom_action.hpp, docs/sim.md "Actions of mods"). The queue entry walks up,
// turns and works here; how it ended is told at the end of the tick from the simulation's own
// records, so that every way of losing a queue entry counts as a cancellation.
#include "vehicle_math.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace oe::sim {
namespace {

constexpr float kArrivalSlack = 120; // a walk that ends this far short of the reach still works
constexpr float kReplanAt = 150;     // the target moved this far since the way was planned
constexpr float kVehicleTurnRate = 1.5f;
constexpr float kFacing = 0.02f; // radians

bool engine_name(const std::string& name) {
    constexpr std::string_view kPrefix = "eaction";
    return name.size() >= kPrefix.size() &&
           std::equal(kPrefix.begin(), kPrefix.end(), name.begin(), [](char want, char have) {
               return want == (have >= 'A' && have <= 'Z' ? static_cast<char>(have - 'A' + 'a') : have);
           });
}

} // namespace

bool Simulation::custom_unit_fit(ObjectId unit) const {
    const Mover* m = world_.mover(unit);
    if (!m || world_.slot(unit) == World::kNoSlot || m->loaded_on) {
        return false;
    }
    const PersonState* p = persons_.find(unit);
    return !p || (!p->dead && !p->injured && !p->carried_by && !p->led_by && !p->arrest_by && !(p->gave_up > 0));
}

bool Simulation::custom_target_there(ObjectId target) const {
    const std::uint32_t s = world_.slot(target);
    return s != World::kNoSlot && !(world_.flags(s) & (kHidden | kInVehicle));
}

// A ladder that is set up and hoses on the connectors keep a vehicle where it is (start_action).
bool Simulation::custom_can_drive(const Mover& m) const {
    if (m.params.mover_class == MoverClass::Airplane) {
        return false;
    }
    if (!m.vehicle_like()) {
        return true;
    }
    if (world_.ladder(m.id).installed || (aerial(m.id) && (aerial(m.id)->active() || hose_of(m.id)))) {
        return false;
    }
    const WaterTank* tank = water_tank(m.id);
    return (setup_.hoses.vehicle_drives_with_hoses && !tank) || (!(tank && tank->attendant) && !hose_at(m.id));
}

const char* Simulation::custom_action_refusal(ObjectId unit, const CustomAction& action) const {
    if (action.name.empty() || action.name.size() > kMaxCustomActionName || engine_name(action.name)) {
        return "the name must be 1 to 64 bytes and not start with EAction";
    }
    if (action.callback.size() > kMaxCustomActionCallback) {
        return "the callback's name is too long";
    }
    if (!std::isfinite(action.seconds) || !std::isfinite(action.reach)) {
        return "seconds and reach must be numbers";
    }
    if (!custom_unit_fit(unit)) {
        return "the unit cannot act";
    }
    if (action.target && (action.target == unit || !custom_target_there(action.target))) {
        return "there is no such target";
    }
    const Mover& m = *world_.mover(unit);
    if (action.target && action.reach > 0 && m.params.mover_class == MoverClass::Airplane) {
        return "aircraft cannot walk up to a target";
    }
    if (custom_actions_.size() >= kMaxCustomActions) {
        return "too many actions of mods at once";
    }
    return nullptr;
}

const Action* Simulation::current_custom_action(ObjectId unit) const {
    const Mover* m = world_.mover(unit);
    if (!m || m->actions.empty() || !m->actions.front().custom) {
        return nullptr;
    }
    return &m->actions.front();
}

bool Simulation::apply_custom_action(const CommandMessage& msg) {
    const auto* push = msg.command.get_if<cmd::PushCustomAction>();
    const auto* finish = msg.command.get_if<cmd::FinishCustomAction>();
    if (!push && !finish) {
        return false;
    }
    const auto reject = [&](std::string why) {
        rejection_ = why;
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                 std::move(why)});
    };
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
        return true;
    }
    if (finish) {
        Mover* m = world_.mover(finish->object);
        const Action* a = current_custom_action(finish->object);
        if (!m || !a || !a->started || a->phase != kCustomWorking) {
            reject("no action of its own to finish");
            return true;
        }
        finish_action(*m, true);
        return true;
    }

    auto state = std::make_shared<CustomAction>();
    state->name = push->name;
    state->callback = push->callback;
    state->script = push->script;
    state->user = push->user;
    state->target = push->target;
    state->seconds = push->seconds;
    state->reach = push->reach;
    if (std::isfinite(state->seconds)) {
        state->seconds = std::clamp(state->seconds, 0.0f, kMaxCustomActionSeconds);
    }
    if (std::isfinite(state->reach)) {
        state->reach = std::clamp(state->reach, 0.0f, kMaxCustomActionReach);
    }
    if (const char* why = custom_action_refusal(push->object, *state)) {
        reject(why);
        return true;
    }
    Mover& m = *world_.mover(push->object);
    // Somebody inside a vehicle can be told what to do after getting out.
    if (m.vehicle && !(push->insert == ActionInsert::Append &&
                       std::ranges::any_of(m.actions, [](const Action& a) {
                           return a.type == Action::Type::LeaveVehicle;
                       }))) {
        reject("the unit is inside a vehicle");
        return true;
    }
    const bool person = world_.kind(m.slot) == ObjectKind::Person;
    if (person && !push->animation.empty() &&
        (push->animation.size() > kMaxCustomActionName ||
         (!setup_.person_actions.clip_seconds.empty() && !has_person_clip(push->animation)))) {
        reject("no such animation");
        return true;
    }

    Action action;
    action.type = Action::Type::Custom;
    action.other = push->target;
    action.value = state->seconds;
    action.path = person ? animation_index(push->animation) : 0;
    action.custom = state;
    const std::uint64_t before = action_serial_;
    push_action(push->object, std::move(action), push->insert);
    if (action_serial_ == before) {
        reject("the unit's current action cannot be replaced");
        return true;
    }
    custom_actions_.push_back({push->object, std::move(state)});
    return true;
}

// Action::phase 0: walking up, 1: turning, kCustomWorking. `target` holds where the way was
// planned to and `rounds` whether it was.
void Simulation::custom_step(Mover& m, Action& a) {
    CustomAction& c = *a.custom;
    if (a.other && !custom_target_there(a.other)) {
        m.speed = 0;
        finish_action(m, false);
        return;
    }
    if (a.phase == 0) {
        if (a.other && c.reach > 0) {
            const std::uint32_t ts = world_.slot(a.other);
            const Vec3 there = world_.position(ts);
            const auto gap = [&] {
                return distance_xy(world_.position(m.slot), there) - world_.radius_xy(ts) -
                       (m.vehicle_like() ? world_.radius_xy(m.slot) : 0.0f);
            };
            if (gap() > c.reach) {
                if (!custom_can_drive(m)) {
                    finish_action(m, false);
                    return;
                }
                if (!a.rounds || distance_xy(there, a.target) > kReplanAt) {
                    a.target = there;
                    a.rounds = 1;
                    if (!plan_move(m, there)) {
                        finish_action(m, false);
                    }
                    return;
                }
                if (!(m.vehicle_like() ? drive(m) : walk(m, 1.0f))) {
                    return;
                }
                if (gap() > c.reach + kArrivalSlack) { // it cannot get there
                    finish_action(m, false);
                    return;
                }
            }
        }
        m.route.clear();
        m.next = 0;
        m.planning = 0;
        m.speed = 0;
        a.phase = 1;
    }
    m.speed = 0;
    if (a.phase == 1) {
        if (a.other && m.params.mover_class != MoverClass::Airplane) {
            const Vec3 at = world_.position(m.slot);
            const Vec3 there = world_.position(world_.slot(a.other));
            if (distance_xy(at, there) > 1) {
                const float err = wrap_angle(heading_to(at, there) - m.heading);
                const float rate = m.vehicle_like() ? kVehicleTurnRate : m.params.turn_rate;
                const float heading = wrap_angle(m.heading + std::clamp(err, -rate * dt_, rate * dt_));
                // A vehicle with no room to turn works as it stands.
                if (!(m.ground_vehicle() && collides(m, at, at, heading))) {
                    m.heading = heading;
                    world_.set_rotation(m.slot, rotation_z(heading));
                    world_.set_flags(m.slot, world_.flags(m.slot) | kUpright);
                    if (std::abs(wrap_angle(heading_to(at, there) - heading)) >= kFacing) {
                        return;
                    }
                }
            }
        }
        a.phase = kCustomWorking;
        c.working = true;
        if (a.path) {
            ++m.anim_serial; // the clip from its start
        }
        return;
    }
    if (c.seconds > 0) {
        a.value -= dt_;
        if (a.value <= 0) {
            finish_action(m, true);
        }
    }
}

void Simulation::dispatch_custom_actions() {
    if (custom_actions_.empty()) {
        return;
    }
    std::vector<CustomActionCall> calls;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < custom_actions_.size(); ++i) {
        CustomActionRecord& r = custom_actions_[i];
        CustomAction& c = *r.state;
        bool queued = false;
        if (Mover* m = world_.mover(r.unit)) {
            const auto it = std::ranges::find(m->actions, r.state, &Action::custom);
            queued = it != m->actions.end();
            // Whatever it waits behind, it ends at once for a unit that can no longer act, one
            // that left it for a vehicle, or a target that is gone.
            if (queued && !c.finished &&
                (!custom_unit_fit(r.unit) || (m->vehicle && it->has_run) ||
                 (c.target && !custom_target_there(c.target)))) {
                if (it->has_run) {
                    queue_action_call(MissionCall::Kind::AbortAction, *m, *it);
                }
                remove_finished_action(*m, static_cast<std::size_t>(it - m->actions.begin()), false);
                queued = false;
            }
        }
        if (c.working && !c.told_started) {
            c.told_started = true;
            calls.push_back({r.state, r.unit, CustomActionEvent::Started});
        }
        if (!queued) {
            calls.push_back({r.state, r.unit,
                             c.finished ? CustomActionEvent::Finished : CustomActionEvent::Cancelled});
            continue;
        }
        if (kept != i) {
            custom_actions_[kept] = std::move(r);
        }
        ++kept;
    }
    custom_actions_.resize(kept);
    // After the walk over the records: a callback may push the next action.
    if (custom_action_handler_) {
        for (const CustomActionCall& call : calls) {
            custom_action_handler_(call);
        }
    }
}

} // namespace oe::sim

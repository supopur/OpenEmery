// Campaign missions: objectives, named timers, countdown, counters, cut-scene flags,
// map triggers and the calls the MissionScript is asked for (docs/sim.md "Missions").
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>
#include <variant>

namespace oe::sim {
namespace {

std::string fold(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

bool same_ci(std::string_view a, std::string_view b) { return fold(a) == fold(b); }

CasualtyGroup group_of(PersonRole role) {
    switch (role) {
    case PersonRole::Squad: return CasualtyGroup::Squads;
    case PersonRole::Gangster: return CasualtyGroup::Gangsters;
    case PersonRole::Animal: return CasualtyGroup::Animals;
    default: return CasualtyGroup::Civilians;
    }
}

// "civil", "squad", ... as the counter names begin; nullopt: all persons.
std::optional<CasualtyGroup> group_named(std::string_view word) {
    if (word.starts_with("civil")) return CasualtyGroup::Civilians;
    if (word.starts_with("squad")) return CasualtyGroup::Squads;
    if (word.starts_with("gangster")) return CasualtyGroup::Gangsters;
    if (word.starts_with("animal")) return CasualtyGroup::Animals;
    return std::nullopt;
}

// A mission action's parameters (ActionCallback::Parameters; **likely**: [0] and [3] the
// object the action is on, [1] the person put somewhere, [2] the equipment).
void fill_params(MissionCall& call, const Action& a, const Mover& m) {
    const auto id = [](ObjectId o) { return static_cast<std::int32_t>(o.value); };
    const ObjectId target = a.other;
    call.params[0] = id(target);
    call.params[1] = id(a.subject ? a.subject : m.linked);
    call.params[2] = a.type == Action::Type::GetEquipment ? static_cast<std::int32_t>(a.path)
                                                          : static_cast<std::int32_t>(m.equipment);
    call.params[3] = id(target);
}

} // namespace

std::string_view action_class_name(const Action& action) {
    using T = Action::Type;
    switch (action.type) {
    case T::Order: {
        static constexpr const char* kNames[kOrderKindCount] = {
            "EActionHalt",   "EActionRedirect",     "EActionRedirectCar", "EActionNegotiate",
            "EActionAskPerson", "EActionSendPeople", "EActionEvacuate",   "EActionEvacuatePerson",
            "EActionTag",    "EActionPickUp",       "EActionDrop",
            // likely names; no script tests them
            "EActionPull",   "EActionStopPulling",  "EActionLoadUp",      "EActionUnload",
            "EActionLiftWithCrane", "EActionDropWithCrane", "EActionPutInBase", "EActionFollow",
            "EActionUse"};
        return action.mode < kOrderKindCount ? kNames[action.mode] : "";
    }
    case T::Ladder: {
        static constexpr const char* kNames[kLadderOpCount] = {
            "EActionBasketUp", "EActionBasketDown", "EActionEnterBasket", "EActionStopUseCannon",
            "EActionWaterOn",  "EActionWaterOff",   "EActionInstall",     "EActionDeinstall",
            "EActionMoveBucket"};
        return action.mode < kLadderOpCount ? kNames[action.mode] : "";
    }
    case T::Move: return "EActionMove";
    case T::FollowPath: return "EActionUsePath";
    case T::Wait: return "EActionWait";
    case T::TurnTo: return "EActionTurnTo";
    case T::EnterVehicle: return "EActionEnterCar";
    case T::LeaveVehicle: return "EActionLeaveCar";
    case T::Flee: return "EActionFlee";
    case T::Pursue: return "EActionMove";
    case T::Evade: return "EActionUsePath";
    case T::Extinguish: return "EActionExtinguish";
    case T::Fly: return "EActionFlyTo";
    case T::EnterHouse: return "EActionEnterHouse";
    case T::LeaveHouse: return "EActionLeaveHouse";
    case T::PutInVehicle: return "EActionPutInCar";
    case T::ReturnToBase: return "EActionReturnToBase";
    case T::DeleteOwner: return "EActionDeleteOwner";
    case T::SwitchAnim: return "EActionSwitchAnim";
    case T::GetEquipment: return "EActionGetEquipment";
    case T::RemoveEquipment: return "EActionRemoveEquipment";
    case T::UseEquipment: return "EActionUseEquipment";
    case T::CheckFreeConnector: return "EActionCheckFreeConnector";
    case T::MoveWithHose: return "EActionMoveWithHose";
    case T::Cool: return "EActionCool";
    case T::TurnBase: return "EActionTurnBase";
    case T::Heal: return "EActionTreatPerson"; // as BFERF and KH test it
    case T::Lift: return "EActionLiftPerson";  // likely; no script tests it
    case T::UnloadPerson: return "EActionUnloadPerson";
    case T::ExecuteCommand: return "EActionExecuteCommand";
    case T::Arrest: return "EActionArrestPerson";
    case T::Release: return "EActionRelease"; // likely
    case T::CallDog: return "EActionCallDog"; // likely names; no script tests them
    case T::DogSearch: return "EActionDogSearch";
    case T::EquipWeapon: return "EActionEquipWeapon"; // likely; no script tests it
    case T::Shoot: return "EActionShoot";             // as Aim.script tests it
    case T::FistFight: return "EActionFistFight";     // likely
    case T::Throw: return "EActionThrow";             // likely
    case T::PrepareAim: return "EActionPrepareAim";   // likely
    case T::AimEnd: return "EActionAimEnd";           // likely
    case T::LightOn: return "EActionLightOn";         // likely
    case T::ShowHide: return "EActionShowHide";       // likely; no script tests it
    case T::WaterAir: { // likely names; no script tests them
        static constexpr const char* kWater[kWaterAirKindCount] = {
            "EActionDive", "EActionEmptyBoat", "EActionLiftWithRope", "EActionLetDownEngineer",
            "EActionHeliFollow"};
        return action.mode < kWaterAirKindCount ? kWater[action.mode] : "";
    }
    }
    return "";
}

// --- Commands --------------------------------------------------------------------

bool Simulation::apply_mission(const CommandMessage& msg) {
    const bool ours = std::visit(
        [](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            return std::is_same_v<T, cmd::AddMissionObjective> || std::is_same_v<T, cmd::RemoveMissionObjective> ||
                   std::is_same_v<T, cmd::RemoveAllMissionObjectives> ||
                   std::is_same_v<T, cmd::SetMissionObjectiveState> || std::is_same_v<T, cmd::StartMissionTimer> ||
                   std::is_same_v<T, cmd::StopMissionTimer> || std::is_same_v<T, cmd::SetMissionTimerPaused> ||
                   std::is_same_v<T, cmd::StartMissionCountdown> || std::is_same_v<T, cmd::StopMissionCountdown> ||
                   std::is_same_v<T, cmd::SetMissionCountdownColor> || std::is_same_v<T, cmd::IncMissionCounter> ||
                   std::is_same_v<T, cmd::SetMissionCounter> || std::is_same_v<T, cmd::SetTriggerActive> ||
                   std::is_same_v<T, cmd::SetMissionCommentPlaying> || std::is_same_v<T, cmd::SetMissionActive> ||
                   std::is_same_v<T, cmd::ResetMissionCounters> || std::is_same_v<T, cmd::PauseMissionCountdown> ||
                   std::is_same_v<T, cmd::ModifyMissionTimer> || std::is_same_v<T, cmd::SetMissionCutscene> ||
                   std::is_same_v<T, cmd::SetMissionBlackBars> || std::is_same_v<T, cmd::EndMission> ||
                   std::is_same_v<T, cmd::SetMissionUpdateOnPause> || std::is_same_v<T, cmd::AnnounceSquadArrival>;
        },
        msg.command);
    if (!ours) {
        return false;
    }
    const auto reject = [&](std::string why) {
        events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint8_t>(msg.command.index()),
                                                 std::move(why)});
    };
    if (msg.issuer != kSystemPlayer) {
        reject("only the game may do this");
        return true;
    }

    if (const auto* c = std::get_if<cmd::AddMissionObjective>(&msg.command)) {
        if (c->key.empty()) {
            return true;
        }
        const auto it = std::find_if(mission_.objectives.begin(), mission_.objectives.end(),
                                     [&](const MissionObjective& o) { return o.key == c->key; });
        if (it == mission_.objectives.end()) {
            mission_.objectives.push_back({c->key, c->comment, c->hint, false, false});
        } else {
            it->comment = c->comment;
            it->hint = c->hint;
            it->accomplished = false;
            it->failed = false;
        }
        mission_.had_objective = true;
        if (c->play_comment && !c->comment.empty()) {
            apply(CommandMessage{kSystemPlayer,
                                 cmd::ShowMessage{MessageKind::Ticker, kNoObject, c->comment, -1.0f, {1, 1, 1}}});
        }
    } else if (const auto* r = std::get_if<cmd::RemoveMissionObjective>(&msg.command)) {
        std::erase_if(mission_.objectives, [&](const MissionObjective& o) { return o.key == r->key; });
    } else if (std::holds_alternative<cmd::RemoveAllMissionObjectives>(msg.command)) {
        mission_.objectives.clear();
    } else if (const auto* s = std::get_if<cmd::SetMissionObjectiveState>(&msg.command)) {
        for (MissionObjective& o : mission_.objectives) {
            if (o.key == s->key) {
                o.accomplished = s->accomplished;
                o.failed = s->failed;
            }
        }
    } else if (const auto* t = std::get_if<cmd::StartMissionTimer>(&msg.command)) {
        if (t->name.empty() || !std::isfinite(t->seconds) || t->seconds < 0.0f || t->seconds > 1.0e7f) {
            reject("bad mission timer");
            return true;
        }
        const auto ticks = std::max<std::uint64_t>(
            1, static_cast<std::uint64_t>(std::ceil(static_cast<double>(t->seconds) / dt_)));
        std::erase_if(mission_.timers, [&](const MissionTimer& x) { return x.name == t->name; });
        MissionTimer timer;
        timer.name = t->name;
        timer.duration_seconds = t->seconds;
        timer.interval_ticks = t->repeat ? static_cast<std::uint32_t>(ticks) : 0u;
        timer.paused = t->start_paused;
        timer.due_tick = tick_ + ticks;
        timer.paused_remaining_ticks = t->start_paused ? ticks : 0;
        mission_.timers.push_back(std::move(timer));
    } else if (const auto* st = std::get_if<cmd::StopMissionTimer>(&msg.command)) {
        std::erase_if(mission_.timers, [&](const MissionTimer& x) { return x.name == st->name; });
    } else if (const auto* p = std::get_if<cmd::SetMissionTimerPaused>(&msg.command)) {
        for (MissionTimer& x : mission_.timers) {
            if (x.name != p->name) {
                continue;
            }
            if (p->paused && !x.paused) {
                x.paused_remaining_ticks = x.due_tick > tick_ ? x.due_tick - tick_ : 1;
                x.paused = true;
            } else if (!p->paused && x.paused) {
                x.due_tick = tick_ + std::max<std::uint64_t>(1, x.paused_remaining_ticks);
                x.paused = false;
            }
        }
    } else if (const auto* m = std::get_if<cmd::ModifyMissionTimer>(&msg.command)) {
        if (!std::isfinite(m->seconds)) {
            reject("bad mission timer");
            return true;
        }
        const auto delta = static_cast<std::int64_t>(std::llround(static_cast<double>(m->seconds) / dt_));
        const auto add = [delta](std::uint64_t left) {
            return static_cast<std::uint64_t>(
                std::max<std::int64_t>(1, static_cast<std::int64_t>(left) + delta));
        };
        for (MissionTimer& x : mission_.timers) {
            if (x.name != m->name) {
                continue;
            }
            if (x.paused) {
                x.paused_remaining_ticks = add(x.paused_remaining_ticks);
            } else {
                x.due_tick = tick_ + add(x.due_tick > tick_ ? x.due_tick - tick_ : 0);
            }
        }
    } else if (const auto* cd = std::get_if<cmd::StartMissionCountdown>(&msg.command)) {
        mission_.countdown.active = cd->seconds > 0;
        mission_.countdown.paused = false;
        mission_.countdown.remaining_seconds = std::max<std::int32_t>(0, cd->seconds);
        mission_.countdown.tick_accum = 0;
    } else if (std::holds_alternative<cmd::StopMissionCountdown>(msg.command)) {
        mission_.countdown.active = false;
        mission_.countdown.paused = false;
        mission_.countdown.tick_accum = 0;
    } else if (const auto* pc = std::get_if<cmd::PauseMissionCountdown>(&msg.command)) {
        mission_.countdown.paused = pc->paused;
    } else if (const auto* color = std::get_if<cmd::SetMissionCountdownColor>(&msg.command)) {
        mission_.countdown.color = color->color;
    } else if (const auto* inc = std::get_if<cmd::IncMissionCounter>(&msg.command)) {
        if (!inc->name.empty()) {
            mission_.counter_offsets[fold(inc->name)] += inc->delta;
        }
    } else if (const auto* set = std::get_if<cmd::SetMissionCounter>(&msg.command)) {
        if (!set->name.empty()) { // the live count goes on from the value set
            std::int32_t& offset = mission_.counter_offsets[fold(set->name)];
            offset = 0;
            offset = set->value - mission_counter(set->name);
        }
    } else if (std::holds_alternative<cmd::ResetMissionCounters>(msg.command)) {
        mission_.counter_offsets.clear();
        mission_.injuries = {};
        mission_.deaths = {};
    } else if (const auto* trigger = std::get_if<cmd::SetTriggerActive>(&msg.command)) {
        for (MapTrigger& x : triggers_) {
            if (same_ci(x.name, trigger->name)) {
                x.active = trigger->active;
            }
        }
    } else if (const auto* comment = std::get_if<cmd::SetMissionCommentPlaying>(&msg.command)) {
        mission_.comment_ticks = comment->ticks;
    } else if (const auto* active = std::get_if<cmd::SetMissionActive>(&msg.command)) {
        if (active->active) {
            mission_ = {};
            mission_.status.active = true;
            mission_.started_tick = tick_;
            trigger_occupants_.clear();
            mission_calls_.clear();
        } else {
            mission_.status.active = false;
            mission_.timers.clear();
            mission_.countdown = {};
            mission_calls_.clear();
        }
    } else if (const auto* scene = std::get_if<cmd::SetMissionCutscene>(&msg.command)) {
        mission_.status.cutscene = scene->running;
        if (scene->running) {
            const PlayerId target = scene->player != kNoPlayer ? scene->player : camera_player();
            if (target.value <= kMaxPlayerId) {
                edit_view(target).camera.cutscene = true;
            }
        } else {
            end_cutscene_cameras();
        }
    } else if (const auto* bars = std::get_if<cmd::SetMissionBlackBars>(&msg.command)) {
        mission_.status.black_bars = bars->shown;
    } else if (const auto* end = std::get_if<cmd::EndMission>(&msg.command)) {
        if (!mission_.status.active || mission_.status.result != MissionResult::Running || end->result == 0 ||
            end->result >= kMissionResultCount) {
            reject("no mission to end");
            return true;
        }
        mission_.status.result = static_cast<MissionResult>(end->result);
        mission_.status.fail_reason = end->fail_reason;
        mission_.status.comment = end->comment;
        mission_.status.rating = std::isfinite(end->rating) ? end->rating : 0.0f;
        mission_.status.cutscene = false;
        end_cutscene_cameras();
        mission_.status.black_bars = false;
        mission_.timers.clear();
        mission_.countdown = {};
        // The original only writes a line into the ticker and plays a sound (maintainer, 2026-12-17);
        // which file is likely: the engine names failed.wav and points.wav (docs/legacy/behaviour.md).
        if (!end->comment.empty()) {
            const Vec3 line_color = end->result == static_cast<std::uint8_t>(MissionResult::Failed) ? Vec3{1, 0.4f, 0.4f}
                                                                                                : Vec3{1, 1, 1};
            apply(CommandMessage{kSystemPlayer,
                                 cmd::ShowMessage{MessageKind::Ticker, kNoObject, end->comment, -1.0f, line_color}});
        }
        const bool failed = end->result == static_cast<std::uint8_t>(MissionResult::Failed);
        apply(CommandMessage{kSystemPlayer,
                             cmd::PlaySound{failed ? "mod:Audio/FX/misc/failed.wav" : "mod:Audio/FX/misc/points.wav",
                                            {}, false, false, 3.0f, kNoObject}});
    } else if (const auto* pause = std::get_if<cmd::SetMissionUpdateOnPause>(&msg.command)) {
        mission_.update_on_pause = pause->enabled;
    } else if (const auto* arrived = std::get_if<cmd::AnnounceSquadArrival>(&msg.command)) {
        const std::uint32_t slot = world_.slot(arrived->object);
        if (slot == World::kNoSlot) {
            reject("no such object");
            return true;
        }
        MissionCall call;
        call.kind = world_.kind(slot) == ObjectKind::Person ? MissionCall::Kind::SquadArrived
                                                            : MissionCall::Kind::SquadVehicleArrived;
        call.object = arrived->object;
        queue_mission_call(std::move(call));
    }
    return true;
}

// --- Queries ---------------------------------------------------------------------

bool Simulation::has_mission_objective(std::string_view key) const {
    return std::any_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [&](const MissionObjective& o) { return o.key == key; });
}

bool Simulation::is_mission_objective_accomplished(std::string_view key) const {
    return std::any_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [&](const MissionObjective& o) { return o.key == key && o.accomplished; });
}

bool Simulation::all_mission_objectives_accomplished() const {
    return std::all_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [](const MissionObjective& o) { return o.accomplished; });
}

bool Simulation::is_mission_timer_started(std::string_view name) const {
    return std::any_of(mission_.timers.begin(), mission_.timers.end(),
                       [&](const MissionTimer& t) { return t.name == name; });
}

float Simulation::mission_timer_left(std::string_view name) const {
    for (const MissionTimer& t : mission_.timers) {
        if (t.name == name) {
            const std::uint64_t left =
                t.paused ? t.paused_remaining_ticks : (t.due_tick > tick_ ? t.due_tick - tick_ : 0);
            return static_cast<float>(left) * dt_;
        }
    }
    return 0;
}

double Simulation::mission_time() const {
    return mission_.status.active ? static_cast<double>(tick_ - mission_.started_tick) * dt_ : 0.0;
}

std::int32_t Simulation::mission_counter(std::string_view name) const {
    const std::string key = fold(name);
    std::int32_t count = 0;
    // Hidden things do not count (they are not there); people carried or inside a vehicle
    // or a house still do.
    const auto there = [&](std::uint32_t slot) {
        if ((world_.flags(slot) & kHidden) == 0) {
            return true;
        }
        const Mover* m = world_.mover(world_.id(slot));
        return m && (m->vehicle || m->house);
    };
    const auto count_persons = [&](std::optional<CasualtyGroup> group, auto&& test) {
        for (const PersonState& p : persons_.all()) {
            const std::uint32_t slot = world_.slot(p.id);
            if (slot != World::kNoSlot && (there(slot) || p.carried_by) &&
                (!group || group_of(p.role) == *group) && test(p)) {
                ++count;
            }
        }
    };
    const auto total = [&](const std::array<std::int32_t, kCasualtyGroupCount>& totals,
                           std::optional<CasualtyGroup> group) {
        for (std::size_t i = 0; i < totals.size(); ++i) {
            if (!group || static_cast<std::size_t>(*group) == i) {
                count += totals[i];
            }
        }
    };
    const auto count_objects = [&](auto&& test) {
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            if (test(world_.kind(s), world_.id(s)) && there(s)) {
                ++count;
            }
        }
    };
    const auto house = [](ObjectKind k) { return k == ObjectKind::House || k == ObjectKind::OpenHouse; };
    const auto burnt = [&](ObjectId id) { return fire_.max_energy(id) > 0.0f && fire_.energy(id) <= 0.0f; };

    if (key == "burning objects") {
        count_objects([&](ObjectKind k, ObjectId id) { return !house(k) && fire_.is_burning(id); });
    } else if (key == "burning houses") {
        count_objects([&](ObjectKind k, ObjectId id) { return house(k) && fire_.is_burning(id); });
    } else if (key == "burnt objects") {
        count_objects([&](ObjectKind k, ObjectId id) { return k == ObjectKind::Object && burnt(id); });
    } else if (key == "burnt houses") {
        count_objects([&](ObjectKind k, ObjectId id) { return house(k) && burnt(id); });
    } else if (key == "burnt vehicles") {
        count_objects([&](ObjectKind k, ObjectId id) { return k == ObjectKind::Vehicle && burnt(id); });
    } else if (key == "drowning" || key == "drowning persons") {
        count_persons(std::nullopt, [](const PersonState& p) { return p.drowning(); });
    } else if (key.starts_with("contaminated")) {
        count_persons(group_named(key.substr(std::min(key.size(), std::string_view("contaminated ").size()))),
                      [](const PersonState& p) { return p.contamination != 0; });
    } else if (key.starts_with("injured")) {
        count_persons(group_named(key.substr(std::min(key.size(), std::string_view("injured ").size()))),
                      [](const PersonState& p) { return p.injured && !p.dead; });
    } else if (key.starts_with("dead")) {
        count_persons(group_named(key.substr(std::min(key.size(), std::string_view("dead ").size()))),
                      [](const PersonState& p) { return p.dead; });
    } else if (key.ends_with("injuries")) { // running totals: "Person injuries", "Civil injuries"
        total(mission_.injuries, group_named(key));
    } else if (key.ends_with("deaths")) {
        total(mission_.deaths, group_named(key));
    }

    if (const auto it = mission_.counter_offsets.find(key); it != mission_.counter_offsets.end()) {
        count += it->second;
    }
    return std::max<std::int32_t>(0, count);
}

// --- Triggers --------------------------------------------------------------------

bool Simulation::is_in_trigger(std::string_view name, Vec3 pos) const {
    return std::any_of(triggers_.begin(), triggers_.end(), [&](const MapTrigger& t) {
        return t.active && same_ci(t.name, name) && point_in_area(t.polygon, pos);
    });
}

bool Simulation::is_trigger_active(std::string_view name) const {
    return std::any_of(triggers_.begin(), triggers_.end(),
                       [&](const MapTrigger& t) { return t.active && same_ci(t.name, name); });
}

bool Simulation::has_trigger(std::string_view name) const {
    return std::any_of(triggers_.begin(), triggers_.end(),
                       [&](const MapTrigger& t) { return same_ci(t.name, name); });
}

bool Simulation::is_triggering(ObjectId object, std::string_view name) const {
    const std::uint32_t s = world_.slot(object);
    return s != World::kNoSlot && (world_.flags(s) & kHidden) == 0 &&
           std::any_of(triggers_.begin(), triggers_.end(), [&](const MapTrigger& t) {
               return t.active && same_ci(t.name, name) && touches_polygon(s, t.polygon);
           });
}

std::vector<ObjectId> Simulation::trigger_objects(std::string_view name, std::uint32_t kind_mask) const {
    std::vector<ObjectId> out;
    for (const MapTrigger& t : triggers_) {
        if (!t.active || !same_ci(t.name, name)) {
            continue;
        }
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const std::uint32_t bit = 1u << static_cast<std::uint32_t>(world_.kind(s));
            if ((kind_mask & bit) != 0 && (world_.flags(s) & kHidden) == 0 && touches_polygon(s, t.polygon)) {
                out.push_back(world_.id(s));
            }
        }
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// Persons and vehicles entering an active trigger raise OnTrigger (**likely**: scenery
// that stands in a trigger from the start does not).
void Simulation::update_trigger_events() {
    std::vector<std::pair<std::uint32_t, ObjectId>> current;
    for (std::uint32_t i = 0; i < triggers_.size(); ++i) {
        const MapTrigger& t = triggers_[i];
        if (!t.active || t.polygon.empty()) {
            continue;
        }
        for (const Mover& m : world_.movers()) {
            if ((world_.flags(m.slot) & kHidden) == 0 && touches_polygon(m.slot, t.polygon)) {
                current.emplace_back(i, m.id);
            }
        }
    }
    std::sort(current.begin(), current.end());
    std::vector<std::pair<std::uint32_t, ObjectId>> entered;
    std::set_difference(current.begin(), current.end(), trigger_occupants_.begin(), trigger_occupants_.end(),
                        std::back_inserter(entered));
    trigger_occupants_ = std::move(current);
    for (const auto& [index, id] : entered) {
        MissionCall call;
        call.kind = MissionCall::Kind::Trigger;
        call.name = triggers_[index].name;
        call.object = id;
        queue_mission_call(std::move(call));
    }
}

// --- Calls into the mission script -----------------------------------------------

bool Simulation::mission_running() const {
    return mission_handler_ && mission_.status.active && mission_.status.result == MissionResult::Running;
}

void Simulation::queue_mission_call(MissionCall call) {
    if (mission_running()) {
        mission_calls_.push_back(std::move(call));
    }
}

void Simulation::queue_action_call(MissionCall::Kind kind, const Mover& m, const Action& a) {
    if (!mission_running()) {
        return;
    }
    MissionCall call;
    call.kind = kind;
    call.name = std::string(action_class_name(a));
    call.object = m.id;
    fill_params(call, a, m);
    mission_calls_.push_back(std::move(call));
}

int Simulation::call_mission(const MissionCall& call) {
    ++mission_calls_made_[static_cast<std::size_t>(call.kind)];
    return mission_handler_(call);
}

void Simulation::dispatch_mission_calls() {
    // What a call causes in its turn (a new action list aborting the old one) goes out too,
    // a few rounds deep.
    for (int round = 0; round < 4 && !mission_calls_.empty(); ++round) {
        std::vector<MissionCall> calls;
        calls.swap(mission_calls_);
        for (const MissionCall& call : calls) {
            if (!mission_running()) {
                return;
            }
            (void)call_mission(call);
        }
    }
}

// OnPreAction for every action about to start; answering "skip" removes it. Outside the
// movement loop, so the script may change anything.
void Simulation::mission_pre_actions() {
    if (!mission_running()) {
        return;
    }
    std::vector<ObjectId> starting;
    for (const Mover& m : world_.movers()) {
        if (!m.actions.empty() && !m.actions.front().started) {
            starting.push_back(m.id);
        }
    }
    for (const ObjectId id : starting) {
        const Mover* m = world_.mover(id);
        if (!m || m->actions.empty() || m->actions.front().started || !mission_running()) {
            continue;
        }
        const Action& a = m->actions.front();
        MissionCall call;
        call.kind = MissionCall::Kind::PreAction;
        call.name = std::string(action_class_name(a));
        call.object = id;
        fill_params(call, a, *m);
        const Action::Type type = a.type;
        const std::uint8_t mode = a.mode;
        if (call_mission(call) != 1) {
            continue;
        }
        Mover* again = world_.mover(id);
        if (again && !again->actions.empty() && !again->actions.front().started &&
            again->actions.front().type == type && again->actions.front().mode == mode) {
            again->actions.erase(again->actions.begin());
            again->route.clear();
            again->next = 0;
            again->speed = 0;
        }
    }
}

// The tick's events the mission script hears of, and the casualty totals.
void Simulation::mission_events() {
    if (!mission_.status.active) {
        return;
    }
    const auto call = [&](MissionCall::Kind kind, ObjectId object, ObjectId other = {}, Vec3 position = {}) {
        MissionCall c;
        c.kind = kind;
        c.object = object;
        c.other = other;
        c.position = position;
        queue_mission_call(std::move(c));
    };
    for (const Event& e : events_) {
        std::visit(
            [&](const auto& ev) {
                using T = std::decay_t<decltype(ev)>;
                if constexpr (std::is_same_v<T, event::PersonInjured> || std::is_same_v<T, event::PersonDied>) {
                    const PersonState* p = persons_.find(ev.object);
                    const auto group = static_cast<std::size_t>(group_of(p ? p->role : PersonRole::Civilian));
                    if constexpr (std::is_same_v<T, event::PersonInjured>) {
                        ++mission_.injuries[group];
                        call(MissionCall::Kind::PersonInjured, ev.object);
                    } else {
                        ++mission_.deaths[group];
                        call(MissionCall::Kind::PersonKilled, ev.object);
                    }
                } else if constexpr (std::is_same_v<T, event::Ignited>) {
                    if (ev.object && mission_.burning.insert(ev.object).second) {
                        call(MissionCall::Kind::StartBurning, ev.object);
                    }
                } else if constexpr (std::is_same_v<T, event::Extinguished>) {
                    if (ev.object && !fire_.is_burning(ev.object) && mission_.burning.erase(ev.object) > 0) {
                        call(MissionCall::Kind::StopBurning, ev.object);
                    }
                } else if constexpr (std::is_same_v<T, event::BurntOut>) {
                    if (ev.object && !fire_.is_burning(ev.object)) {
                        if (mission_.burning.erase(ev.object) > 0) {
                            call(MissionCall::Kind::StopBurning, ev.object);
                        }
                        if (fire_.max_energy(ev.object) > 0.0f && fire_.energy(ev.object) <= 0.0f) {
                            call(MissionCall::Kind::FullBurned, ev.object);
                        }
                    }
                } else if constexpr (std::is_same_v<T, event::Exploded>) {
                    if (ev.object) {
                        call(MissionCall::Kind::Explode, ev.object);
                    }
                } else if constexpr (std::is_same_v<T, event::ActionTag>) {
                    MissionCall c;
                    c.kind = MissionCall::Kind::ActionTag;
                    c.name = ev.tag;
                    c.object = ev.object;
                    queue_mission_call(std::move(c));
                } else if constexpr (std::is_same_v<T, event::ShotFired>) {
                    if (ev.hit) {
                        call(MissionCall::Kind::Hit, ev.hit, ev.shooter, ev.impact);
                    }
                } else if constexpr (std::is_same_v<T, event::FistHit>) {
                    const std::uint32_t s = world_.slot(ev.victim);
                    call(MissionCall::Kind::Hit, ev.victim, ev.attacker,
                         s != World::kNoSlot ? world_.position(s) : Vec3{});
                } else if constexpr (std::is_same_v<T, event::PhysicsEvent>) {
                    call(MissionCall::Kind::PhysicsEvent, ev.object);
                } else if constexpr (std::is_same_v<T, event::Contact>) {
                    call(MissionCall::Kind::Collision, ev.a, ev.b);
                }
            },
            e);
    }
}

// Timers, the countdown and Update(), after everything of the tick moved.
void Simulation::update_mission() {
    if (!mission_.status.active) {
        return;
    }
    if (mission_.comment_ticks > 0) {
        --mission_.comment_ticks;
    }
    if (!mission_running()) {
        return;
    }
    mission_events();
    update_trigger_events();
    dispatch_mission_calls();

    // Due timers one at a time, so that one stopping or restarting another takes effect. A
    // timer started now is due a later tick at the earliest, so this ends.
    for (;;) {
        const auto it = std::find_if(mission_.timers.begin(), mission_.timers.end(), [&](const MissionTimer& t) {
            return !t.paused && tick_ >= t.due_tick;
        });
        if (it == mission_.timers.end() || !mission_running()) {
            break;
        }
        MissionCall call;
        call.kind = MissionCall::Kind::Timer;
        call.name = it->name;
        call.value = it->duration_seconds;
        if (it->interval_ticks > 0) {
            it->due_tick = tick_ + it->interval_ticks;
        } else {
            mission_.timers.erase(it);
        }
        (void)call_mission(call);
    }

    if (mission_.countdown.active && !mission_.countdown.paused && mission_running()) {
        const auto per_second = static_cast<std::uint32_t>(std::max(1.0f, std::round(1.0f / dt_)));
        if (++mission_.countdown.tick_accum >= per_second) {
            mission_.countdown.tick_accum = 0;
            if (--mission_.countdown.remaining_seconds <= 0) {
                mission_.countdown.remaining_seconds = 0;
                mission_.countdown.active = false;
                MissionCall call;
                call.kind = MissionCall::Kind::CountDownEnded;
                (void)call_mission(call);
            }
        }
    }
    // Counters of what is there now are counted anew each tick, as the original does
    // (**likely**): the scripts add the people still waiting for rescue to "Injured Persons"
    // before every check, so what IncCounter added to them does not stay. Running totals
    // ("... deaths", "... injuries") and the scripts' own counters keep theirs.
    std::erase_if(mission_.counter_offsets, [](const auto& entry) {
        const std::string_view key = entry.first;
        return key.starts_with("burning") || key.starts_with("burnt") || key.starts_with("drowning") ||
               key.starts_with("contaminated") || key.starts_with("injured") || key.starts_with("dead");
    });
    if (mission_running()) {
        MissionCall call;
        call.kind = MissionCall::Kind::Update;
        (void)call_mission(call);
    }
    // GetMissionState four times a second (**likely**: the original polls every frame).
    const auto every = static_cast<std::uint64_t>(std::max(1.0f, std::round(0.25f / dt_)));
    if (mission_running() && tick_ % every == 0) {
        MissionCall call;
        call.kind = MissionCall::Kind::State;
        (void)call_mission(call);
    }
    dispatch_mission_calls();
}

} // namespace oe::sim

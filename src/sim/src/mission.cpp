// Campaign missions: objectives, named timers, countdown, counters, cut-scene flags,
// map triggers and the calls the MissionScript is asked for (docs/sim.md "Missions").
#include "oe/model/vehicle_type.hpp"
#include "oe/sim/mission_flags.hpp"
#include "oe/sim/person_presence.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string_view>
#include <utility>
#include <variant>

namespace oe::sim {
namespace {

// Integer division avoids losing a second at exact boundaries such as 25 * 0.04f.
std::uint64_t physics_sample_ms(std::uint64_t steps, int rate) {
    return steps / static_cast<std::uint64_t>(std::clamp(rate, 1, 1000)) * 1000;
}

std::string fold(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

bool same_ci(std::string_view a, std::string_view b) {
    return same_command_name(a, b);
}

CasualtyGroup group_of(PersonRole role) {
    switch (role) {
    case PersonRole::Squad: return CasualtyGroup::Squads;
    case PersonRole::Gangster: return CasualtyGroup::Gangsters;
    case PersonRole::Animal: return CasualtyGroup::Animals;
    default: return CasualtyGroup::Civilians;
    }
}

CasualtyGroup casualty_group(const PersonState& p) {
    return p.animal_casualty() ? CasualtyGroup::Animals : group_of(p.role);
}

// Keep the names exact. A script can have its own "Dead witnesses" or "Burning time".
enum class Count {
    Custom, Population, Injured, Dead, Contaminated, Injuries, Deaths, Drowning,
    Askable, Wounded, Dogs, Pickable, Objects, Houses, Vehicles, SquadVehicles, Exploded,
    Smoking, Repairable, JumpSites, JumpPads, BurningHouses, BurningObjects, BurntHouses,
    BurntObjects, BurntVehicles, Flag, NormalFlag, Coolable, Extinguishable, Cutable, AccessibleHouses,
    LockedHouses, Enclosed, FreeHose, FreeLadders, Roadblocks, FreeBoats, FreeTrailers, EmptyLoaders,
    EmptyTrailers
};

struct Counter {
    Count kind;
    std::optional<CasualtyGroup> group = std::nullopt;
    std::uint32_t flag = 0;
};

Counter counter_for(std::string_view key) {
    using enum Count;
    if (key == "drowning" || key == "drowning persons") return {Drowning};
    if (key == "askable persons") return {Askable};
    if (key == "wounded squads") return {Wounded};
    if (key == "free rescue dogs") return {Dogs};
    if (key == "pickableanimal") return {Pickable};
    if (key == "objects") return {Objects};
    if (key == "houses") return {Houses};
    if (key == "vehicles") return {Vehicles};
    if (key == "squad vehicles" || key == "squad_vehicles") return {SquadVehicles};
    if (key == "vehicles_exploded") return {Exploded};
    if (key == "smoking vehicles") return {Smoking};
    if (key == "repairable cars") return {Repairable};
    if (key == "houses for jumppad") return {JumpSites};
    if (key == "installed jumppads") return {JumpPads};
    if (key == "burning houses") return {BurningHouses};
    if (key == "burning objects") return {BurningObjects};
    if (key == "burnt houses") return {BurntHouses};
    if (key == "burnt objects") return {BurntObjects};
    if (key == "burnt vehicles") return {BurntVehicles};

    if (key == "coolable_objects") return {Coolable};
    if (key == "extinguishable objects") return {Extinguishable};
    if (key == "cutable_objects") return {Cutable};
    if (key == "accessible houses") return {AccessibleHouses};
    if (key == "locked houses") return {LockedHouses};
    if (key == "car with enclosed person") return {Enclosed};
    if (key == "free hose connections") return {FreeHose};
    if (key == "free dlks") return {FreeLadders};
    if (key == "installed roadblocks") return {Roadblocks};
    if (key == "free fmb") return {FreeBoats};
    if (key == "free tfmb") return {FreeTrailers};
    if (key == "empty fgrr_rl") return {EmptyLoaders};
    if (key == "empty fgrr_trl") return {EmptyTrailers};
    for (const auto& entry : kMissionFlags) {
        if (key == entry.all) return {Flag, {}, entry.bit};
        if (key == entry.normal) return {NormalFlag, {}, entry.bit};
    }

    // Native map conditions use underscores and the longer spelling "civilians".
    Count kind = Population;
    const auto split = key.find_first_of(" _");
    if (split != key.npos) {
        const auto first = key.substr(0, split);
        const auto last = key.substr(split + 1);
        if (first == "injured") kind = Injured;
        else if (first == "dead") kind = Dead;
        else if (first == "contaminated") kind = Contaminated;
        else if (last == "injuries") kind = Injuries;
        else if (last == "deaths") kind = Deaths;
        else return {Custom};
        key = kind == Injuries || kind == Deaths ? first : last;
    }
    if (key == "persons" || key == "person") return {kind};
    if (key == "civils" || key == "civilians" || key == "civil") return {kind, CasualtyGroup::Civilians};
    if (key == "squads" || key == "squad") return {kind, CasualtyGroup::Squads};
    if (key == "gangsters" || key == "gangster") return {kind, CasualtyGroup::Gangsters};
    if (key == "animals" || key == "animal") return {kind, CasualtyGroup::Animals};
    return {Custom};
}

// Counter arithmetic wraps at 32 bits, including the offset of a negative assignment.
std::int32_t counter_sum(std::int32_t a, std::int32_t b) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(a) + static_cast<std::uint32_t>(b));
}

// A mission action's parameters (ActionCallback::Parameters; **likely**: [0] and [3] the
// object the action is on, [1] the person put somewhere, [2] the equipment).
void fill_params(MissionCall& call, const Action& a, const Mover& m) {
    const auto id = [](ObjectId o) { return static_cast<std::int32_t>(o.value); };
    ObjectId target = a.type == Action::Type::LeaveVehicle && !a.other ? m.vehicle : a.other;
    if (a.type == Action::Type::Order && !m.carried_objects.empty() &&
        (static_cast<OrderKind>(a.mode) == OrderKind::DropWithCrane ||
         static_cast<OrderKind>(a.mode) == OrderKind::Unload)) {
        target = m.carried_objects.front();
    }
    call.params[0] = id(target);
    if (a.type == Action::Type::Order && static_cast<OrderKind>(a.mode) == OrderKind::ScoutHouse && !target)
        call.params[0] = -2; // area scan
    call.params[1] = id(a.subject ? a.subject : m.linked);
    const bool saved_item = a.type == Action::Type::GetEquipment ||
                            (a.type == Action::Type::UseEquipment && a.phase == 2);
    call.params[2] = static_cast<std::int32_t>(saved_item ? a.path : m.equipment);
    // The first two campaign missions read the requested item in slot 1.
    if (a.type == Action::Type::GetEquipment) call.params[1] = call.params[2];
    if (a.type == Action::Type::Arrest) call.params[1] = a.agent;
    if (a.type == Action::Type::WaterAir && static_cast<WaterAirKind>(a.mode) == WaterAirKind::LiftWithRope)
        call.value = a.agent; // Ignore the patient's building for this pickup only.
    if (a.type == Action::Type::ShowHide) call.params[0] = a.value != 0 ? 1 : 0;
    call.params[3] = id(target);
    if (a.type == Action::Type::UseEquipment && m.equipment == model::kEquipShears) {
        call.params[3] = id(a.subject);
    }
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
            "EActionPull",   "EActionStopPulling",  "EActionLoadUp",      "EActionUnload",
            "EActionLiftWithCrane", "EActionDropWithCrane", "EActionPutInBase", "EActionFindPath",
            "EActionUse", "EActionJump", "EActionScout", "EActionTurnTo", "EActionRepair"};
        return action.mode < kOrderKindCount ? kNames[action.mode] : "";
    }
    case T::Ladder: {
        static constexpr const char* kNames[kLadderOpCount] = {
            "EActionBasketUp", "EActionBasketDown", "EActionEnterBasket", "EActionStopUseCannon",
            "EActionWaterOn",  "EActionWaterOff",   "EActionInstall",     "EActionDeinstall",
            "EActionMoveBucket", "EActionUseCannon"};
        return action.mode < kLadderOpCount ? kNames[action.mode] : "";
    }
    case T::Move: return "EActionMove";
    case T::FollowPath: return "EActionUsePath";
    case T::Wait:
        switch (static_cast<cmd::WaitKind>(action.mode)) {
        case cmd::WaitKind::Wait: return "EActionWait";
        case cmd::WaitKind::Nop: return "EActionNOP";
        case cmd::WaitKind::DogDig: return "EActionDogDig";
        case cmd::WaitKind::Scout: return "EActionScout";
        case cmd::WaitKind::EmitParticles: return "EActionEmitParticles";
        }
        return "";
    case T::RotateTarget: return "EActionRotateTarget";
    case T::ContaminationByObject: return "EActionContaminationByObject";
    case T::Scene: return "EActionScene";
    case T::Custom: return "EActionCustom";
    case T::TurnTo: return "EActionTurnTo";
    case T::OperatePump: return "EActionOperatePump";
    case T::CoupleHose: return "EActionCoupleHose";
    case T::UncoupleHose: return "EActionUncoupleHose";
    case T::MoveToPoint: return "EActionMoveToPoint"; // as the base game's mission 11 tests it
    case T::EnterVehicle: return "EActionEnterCar";
    case T::LeaveVehicle: return "EActionLeaveCar";
    case T::Flee: return "EActionFlee";
    case T::Pursue: return "EActionFindPath"; // vehicle PushActionMoveFollow
    case T::Evade: return "EActionUsePath";
    case T::Extinguish:
        switch (static_cast<ExtinguishMode>(action.mode)) {
        case ExtinguishMode::Hand: return "EActionExtinguish";
        case ExtinguishMode::Cannon: return action.plain_order ? "EActionExtinguish" : "EActionCannonExtinguish";
        case ExtinguishMode::Air: return "EActionAirExtinguish";
        }
        return "";
    case T::Fly: return "EActionFlyTo";
    case T::EnterHouse: return "EActionEnterHouse";
    case T::LeaveHouse: return "EActionLeaveHouse";
    case T::PutInVehicle: return "EActionPutInCar";
    case T::ReturnToBase: return "EActionReturnToBase";
    case T::DeleteOwner: return action.mode == 1 ? "EActionDisappear" : "EActionDeleteOwner";
    case T::SwitchAnim: return action.mode != 0 ? "EActionInterruptAnim" : "EActionSwitchAnim";
    case T::GetEquipment: return "EActionGetEquipment";
    case T::RemoveEquipment: return "EActionRemoveEquipment";
    case T::UseEquipment: return "EActionUseEquipment";
    case T::CheckFreeConnector: return "EActionCheckFreeConnector";
    case T::MoveWithHose: return "EActionMoveWithHose";
    case T::Cool:
        return !action.plain_order && static_cast<ExtinguishMode>(action.mode) == ExtinguishMode::Cannon
                   ? "EActionCannonExtinguish" : "EActionCool";
    case T::TurnBase: return "EActionTurnBase";
    case T::Heal: return "EActionTreatPerson"; // as BFERF and KH test it
    case T::Lift: return "EActionLiftPerson";
    case T::UnloadPerson: return "EActionUnloadPerson";
    case T::ExecuteCommand: return "EActionExecuteCommand";
    case T::Arrest: return action.mode == 1 ? "EActionLinkPerson" : "EActionArrestPerson";
    case T::Release: return action.mode == 1 ? "EActionUnfastenPerson" : "EActionUnlinkPerson";
    case T::CallDog: return "EActionCallDog";
    case T::DogSearch: return "EActionDogSearch";
    case T::EquipWeapon: return "EActionEquipWeapon";
    case T::Shoot: return "EActionShoot";             // as Aim.script tests it
    case T::FistFight: return "EActionFistFight";
    case T::Throw:
        switch (static_cast<ThrowKind>(action.mode)) {
        case ThrowKind::Grenade: return "EActionThrow";
        case ThrowKind::Stone: return "EActionThrowStone";
        case ThrowKind::Molotov: return "EActionThrowMolotov";
        }
        return "";
    case T::PrepareAim: return "EActionPrepareAim";
    case T::AimEnd: return "EActionAimEnd";
    case T::LightOn: return "EActionLightOn";
    case T::ShowHide: return "EActionShowHide";
    case T::WaterAir: {
        static constexpr const char* kWater[kWaterAirKindCount] = {
            "EActionDive", "EActionEmptyBoat", "EActionLiftWithRope", "EActionLetDownEngineer",
            "EActionHeliFollow", "EActionCrossBridge"};
        return action.mode < kWaterAirKindCount ? kWater[action.mode] : "";
    }
    }
    return "";
}

void Simulation::show_reply(const PersonState& person, ObjectId asker) {
    const auto& group = person.message_group ? *person.message_group : default_message_group_;
    const auto it = reply_groups_.find(fold(group));
    if (group.empty() || it == reply_groups_.end()) return;
    const auto pick = static_cast<std::size_t>(random01() * static_cast<float>(it->second.size()));
    const auto& line = it->second[std::min(pick, it->second.size() - 1)];
    if (line.empty()) return;
    apply(CommandMessage{kSystemPlayer,
                         cmd::ShowMessage{MessageKind::Ticker, asker, line, -1.0f, {1, 1, 1}}});
}

// --- Commands --------------------------------------------------------------------

void Simulation::refresh_witness(PersonState& person) const {
    const auto& group = person.message_group ? *person.message_group : default_message_group_;
    person.can_be_asked = !group.empty() && reply_groups_.contains(fold(group));
}

void Simulation::continue_mission_from(Simulation& previous) {
    // Named timers sample the simulation tick. Objects, queued actions, selections, triggers
    // and pending callbacks belong to the old map and must stay there.
    tick_ = previous.tick_;
    time_of_day_ = previous.time_of_day_;
    game_speed_ = previous.game_speed_;
    money_ = previous.money_;
    camera_min_z_ = previous.camera_min_z_;
    camera_max_z_ = previous.camera_max_z_;
    mission_ = std::move(previous.mission_);
    mission_.burning.clear();
    mission_.pickable_animals = 0;
    script_presentation_ = std::move(previous.script_presentation_);
    world_.script_ui() = std::move(previous.world_.script_ui());
    // What scripts keep between games, and the units they took out of service (economy.cpp).
    continue_economy_from(previous);
}

bool Simulation::has_liquid(std::string_view name) const {
    return std::any_of(liquid_names_.begin(), liquid_names_.end(),
                       [&](const auto& liquid) { return same_ci(liquid.second, name); });
}

bool Simulation::apply_mission(const CommandMessage& msg) {
    using MissionCommands = CommandSet<
        cmd::AddMissionObjective, cmd::RemoveMissionObjective, cmd::RemoveAllMissionObjectives,
        cmd::SetMissionObjectiveState, cmd::StartMissionTimer, cmd::StopMissionTimer,
        cmd::SetMissionTimerPaused, cmd::StartMissionCountdown, cmd::StopMissionCountdown,
        cmd::SetMissionCountdownColor, cmd::IncMissionCounter, cmd::SetMissionCounter, cmd::SetWaitingPointActive,
        cmd::SetLiquidActive, cmd::SetTriggerActive,
        cmd::SetMissionCommentPlaying, cmd::SetMissionActive, cmd::ResetMissionCounters,
        cmd::PauseMissionCountdown, cmd::ModifyMissionTimer, cmd::SetMissionCutscene,
        cmd::SetMissionBlackBars, cmd::EndMission, cmd::SetMissionUpdateOnPause, cmd::AnnounceSquadArrival,
        cmd::MissionInput, cmd::SetHighlight, cmd::SetMessageGroup>;
    const bool ours = MissionCommands::holds(msg.command);
    if (!ours) {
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

    if (const auto* c = msg.command.get_if<cmd::AddMissionObjective>()) {
        // Register once. Only removal allows a new objective to take over the same key.
        if (c->key.empty() || has_mission_objective(c->key)) return true;
        mission_.objectives.push_back({c->key, c->comment, c->hint, false, false});
        mission_.had_objective = true;
        if (c->play_comment && !c->comment.empty()) {
            apply(CommandMessage{kSystemPlayer,
                                 cmd::ShowMessage{MessageKind::Ticker, kNoObject, c->comment, -1.0f, {1, 1, 1}}});
        }
    } else if (const auto* r = msg.command.get_if<cmd::RemoveMissionObjective>()) {
        std::erase_if(mission_.objectives, [&](const MissionObjective& o) {
            return same_command_name(o.key, r->key);
        });
    } else if (msg.command.holds<cmd::RemoveAllMissionObjectives>()) {
        mission_.objectives.clear();
    } else if (const auto* s = msg.command.get_if<cmd::SetMissionObjectiveState>()) {
        for (MissionObjective& o : mission_.objectives) {
            if (same_command_name(o.key, s->key)) {
                o.accomplished = s->accomplished;
                o.failed = s->failed;
            }
        }
    } else if (const auto* t = msg.command.get_if<cmd::StartMissionTimer>()) {
        if (t->name.empty() || !std::isfinite(t->seconds) || t->seconds < 0.0f || t->seconds > 1.0e7f) {
            reject("bad mission timer");
            return true;
        }
        std::erase_if(mission_.timers, [&](const MissionTimer& x) { return x.name == t->name; });
        MissionTimer timer;
        timer.name = t->name;
        timer.player = script_player_;
        timer.duration_seconds = t->seconds;
        timer.repeat = t->repeat;
        timer.physics_clock = t->physics_clock;
        timer.sampled_tick = tick_;
        timer.physics_start_ms = physics_sample_ms(tick_, setup_.tick_rate);
        const auto at = std::lower_bound(mission_.timers.begin(), mission_.timers.end(), timer.name,
                                         [](const MissionTimer& x, const auto& name) { return x.name < name; });
        mission_.timers.insert(at, std::move(timer));
    } else if (const auto* st = msg.command.get_if<cmd::StopMissionTimer>()) {
        std::erase_if(mission_.timers, [&](const MissionTimer& x) { return x.name == st->name; });
    } else if (const auto* p = msg.command.get_if<cmd::SetMissionTimerPaused>()) {
        for (MissionTimer& x : mission_.timers) {
            if (x.name != p->name) {
                continue;
            }
            x.paused = p->paused;
        }
    } else if (const auto* m = msg.command.get_if<cmd::ModifyMissionTimer>()) {
        if (!std::isfinite(m->seconds)) {
            reject("bad mission timer");
            return true;
        }
        for (MissionTimer& x : mission_.timers) {
            if (x.name == m->name) {
                x.duration_seconds = std::clamp(x.duration_seconds + m->seconds, 0.0f, 1.0e7f);
            }
        }
    } else if (const auto* cd = msg.command.get_if<cmd::StartMissionCountdown>()) {
        mission_.countdown.active = cd->seconds > 0;
        mission_.countdown.paused = false;
        mission_.countdown.remaining_seconds = std::max<std::int32_t>(0, cd->seconds);
        mission_.countdown.tick_accum = 0;
    } else if (msg.command.holds<cmd::StopMissionCountdown>()) {
        mission_.countdown.active = false;
        mission_.countdown.paused = false;
        mission_.countdown.tick_accum = 0;
    } else if (const auto* pc = msg.command.get_if<cmd::PauseMissionCountdown>()) {
        mission_.countdown.paused = pc->paused;
    } else if (const auto* color = msg.command.get_if<cmd::SetMissionCountdownColor>()) {
        mission_.countdown.color = color->color;
    } else if (const auto* inc = msg.command.get_if<cmd::IncMissionCounter>()) {
        if (!inc->name.empty()) {
            auto& offset = mission_.counter_offsets[fold(inc->name)];
            offset = counter_sum(offset, inc->delta);
        }
    } else if (const auto* set = msg.command.get_if<cmd::SetMissionCounter>()) {
        if (!set->name.empty()) { // the live count goes on from the value set
            std::int32_t& offset = mission_.counter_offsets[fold(set->name)];
            offset = 0;
            const auto base = mission_counter(set->name);
            offset = static_cast<std::int32_t>(static_cast<std::uint32_t>(set->value) -
                                               static_cast<std::uint32_t>(base));
        }
    } else if (msg.command.holds<cmd::ResetMissionCounters>()) {
        mission_.counter_offsets.clear();
        mission_.injuries = {};
        mission_.deaths = {};
    } else if (const auto* liquid = msg.command.get_if<cmd::SetLiquidActive>()) {
        bool changed = false;
        for (const auto& [index, name] : liquid_names_) {
            if (!same_ci(name, liquid->name)) continue;
            if (liquid->active) changed |= inactive_liquids_.erase(index) != 0;
            else changed |= inactive_liquids_.insert(index).second;
        }
        if (changed) {
            wait_for_routes();
            refresh_water_clearance();
        }
    } else if (const auto* point = msg.command.get_if<cmd::SetWaitingPointActive>()) {
        for (auto& stage : landing_stages_) {
            if (same_ci(stage.name, point->name)) stage.active = point->active;
        }
    } else if (const auto* trigger = msg.command.get_if<cmd::SetTriggerActive>()) {
        for (MapTrigger& x : triggers_) {
            if (same_ci(x.name, trigger->name)) {
                x.active = trigger->active;
            }
        }
    } else if (const auto* comment = msg.command.get_if<cmd::SetMissionCommentPlaying>()) {
        mission_.comment_ticks = comment->ticks;
    } else if (const auto* active = msg.command.get_if<cmd::SetMissionActive>()) {
        if (mission_.status.cutscene) {
            mission_.status.cutscene = false;
            end_cutscene_cameras();
        }
        if (active->active) {
            mission_ = {};
            mission_.status.active = true;
            for (const auto& condition : conditions_) {
                if (condition.objective) {
                    const auto& key = condition.text.empty() ? condition.counter : condition.text;
                    apply(CommandMessage{kSystemPlayer, cmd::AddMissionObjective{key, {}, {}, false}});
                }
            }
            mission_.started_tick = tick_;
            mission_calls_.clear();
        } else {
            mission_.status.active = false;
            mission_.timers.clear();
            mission_.countdown = {};
            mission_calls_.clear();
        }
        fire_.defer_explosions(mission_handler_ && (is_freeplay() || mission_running()));
    } else if (const auto* scene = msg.command.get_if<cmd::SetMissionCutscene>()) {
        if (mission_.status.cutscene != scene->running) {
            for (auto& timer : mission_.timers) {
                timer.held_by_scene = scene->running;
            }
            if (scene->running) {
                mission_.saved_speed = game_speed_;
                game_speed_ = 1;
                if (!scene->keep_height_limits) {
                    mission_.restore_height_limits = true;
                    mission_.saved_min_z = camera_min_z_;
                    mission_.saved_max_z = camera_max_z_;
                    camera_min_z_ = 100.0f;
                    camera_max_z_ = 100000.0f;
                }
            }
            mission_.status.cutscene = scene->running;
            mission_.opening_cutscene = scene->running && mission_running() && tick_ == mission_.started_tick;
        }
        if (scene->running) {
            const PlayerId target = scene->player != kNoPlayer ? scene->player : camera_player();
            if (target.value <= kMaxPlayerId) {
                edit_view(target).camera.cutscene = true;
            }
        } else {
            end_cutscene_cameras();
        }
    } else if (const auto* bars = msg.command.get_if<cmd::SetMissionBlackBars>()) {
        mission_.status.black_bars = bars->shown;
    } else if (const auto* end = msg.command.get_if<cmd::EndMission>()) {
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
        // The original only writes a line into the ticker and plays a sound (play observation, 2026-12-17);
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
    } else if (const auto* pause = msg.command.get_if<cmd::SetMissionUpdateOnPause>()) {
        mission_.update_on_pause = pause->enabled;
    } else if (const auto* input = msg.command.get_if<cmd::MissionInput>()) {
        const auto notify = [&](MissionCall::Kind kind, int value) {
            MissionCall call;
            call.kind = kind;
            call.params[0] = value;
            if (input->player.value <= kMaxPlayerId) call.player = input->player;
            queue_mission_call(std::move(call));
        };
        if (input->service >= 0 && input->service < 4) notify(MissionCall::Kind::BrowserOpened, input->service);
        if (input->vehicle_type >= 0) notify(MissionCall::Kind::BrowserClicked, input->vehicle_type);
        if (input->jump) notify(MissionCall::Kind::JumpToEntry, 0);
    } else if (const auto* group = msg.command.get_if<cmd::SetMessageGroup>()) {
        if (!group->person) {
            default_message_group_ = group->group;
        } else if (auto* person = persons_.find(group->person)) {
            if (group->use_default) person->message_group.reset();
            else person->message_group = group->group;
            refresh_witness(*person);
        }
    } else if (const auto* highlight = msg.command.get_if<cmd::SetHighlight>()) {
        const auto slot = world_.slot(highlight->object);
        if (slot != World::kNoSlot) {
            const auto flags = world_.flags(slot);
            world_.set_flags(slot, highlight->enabled ? flags | kHighlighted : flags & ~kHighlighted);
        }
    } else if (const auto* arrived = msg.command.get_if<cmd::AnnounceSquadArrival>()) {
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
                       [&](const MissionObjective& o) { return same_command_name(o.key, key); });
}

bool Simulation::is_mission_objective_accomplished(std::string_view key) const {
    return std::any_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [&](const MissionObjective& o) {
                           return same_command_name(o.key, key) && o.accomplished;
                       });
}

bool Simulation::all_mission_objectives_accomplished() const {
    return std::all_of(mission_.objectives.begin(), mission_.objectives.end(),
                       [](const MissionObjective& o) { return o.accomplished; });
}

bool Simulation::is_mission_timer_started(std::string_view name) const {
    return std::any_of(mission_.timers.begin(), mission_.timers.end(),
                       [&](const MissionTimer& t) { return t.name == name; });
}

float Simulation::mission_timer_duration(std::string_view name) const {
    for (const auto& timer : mission_.timers) {
        if (timer.name == name) return timer.duration_seconds;
    }
    return -1;
}

float Simulation::mission_timer_left(std::string_view name) const {
    for (const auto& timer : mission_.timers) {
        if (timer.name == name) {
            const auto duration = timer.duration_ms();
            return duration > timer.elapsed_ms ? static_cast<float>(duration - timer.elapsed_ms) / 1000.f : 0;
        }
    }
    return 0;
}

double Simulation::mission_time() const {
    return mission_.status.active ? static_cast<double>(tick_ - mission_.started_tick) * dt_ : 0.0;
}

void Simulation::refresh_mission_catalog() const {
    auto& catalog = mission_catalog_;
    if (catalog.revision == world_.catalog_revision() && catalog.prototypes == setup_.units.size()) return;
    const bool new_units = catalog.prototypes != setup_.units.size();
    catalog.revision = world_.catalog_revision();
    catalog.prototypes = setup_.units.size();
    catalog.vehicles.clear();
    catalog.houses.clear();
    catalog.open_houses.clear();
    catalog.objects.clear();
    catalog.hydrants.clear();
    catalog.defaults.resize(world_.size());
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        switch (world_.kind(slot)) {
        case ObjectKind::Vehicle: catalog.vehicles.push_back(slot); break;
        case ObjectKind::OpenHouse:
            catalog.open_houses.push_back(slot);
            [[fallthrough]];
        case ObjectKind::House: catalog.houses.push_back(slot); break;
        case ObjectKind::Object: catalog.objects.push_back(slot); break;
        case ObjectKind::Person: break;
        }
        auto& defaults = catalog.defaults[slot];
        const auto stamp = world_.prototype_stamp(slot);
        if (new_units || defaults.stamp != stamp) {
            const auto* prototype = unit(world_.id(slot));
            defaults = {stamp, prototype ? prototype->object_flags : 0u, prototype && prototype->hydrant};
        }
        if (defaults.hydrant) catalog.hydrants.push_back(slot);
    }
}

std::int32_t Simulation::mission_counter(std::string_view name) const {
    return count_mission(name, false);
}

bool Simulation::mission_counter_positive(std::string_view name) const {
    return count_mission(name, true) > 0;
}

std::int32_t Simulation::count_mission(std::string_view name, bool positive_only) const {
    // All built-in counter names fit on the stack. Preserve arbitrary script keys.
    std::array<char, 64> buffer;
    std::string long_key;
    std::string_view key;
    if (name.size() <= buffer.size()) {
        std::transform(name.begin(), name.end(), buffer.begin(), [](char ch) {
            return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
        });
        key = {buffer.data(), name.size()};
    } else {
        long_key = fold(name);
        key = long_key;
    }
    const auto offset = mission_.counter_offsets.find(key);
    // Offsets can be negative or wrap. In that case compute the complete count.
    const bool stop_on_hit = positive_only && offset == mission_.counter_offsets.end();
    const auto [kind, group, flag] = counter_for(key);
    std::int32_t count = 0;
    const auto& catalog = mission_catalog_;
    const auto flags_at = [&](std::uint32_t slot) {
        const auto it = object_flags_.find(world_.id(slot));
        return it == object_flags_.end() ? catalog.defaults[slot].flags : it->second;
    };
    const auto visible = [&](std::uint32_t slot) {
        constexpr std::uint32_t kHiddenObject = 1u << 13;
        return !(world_.flags(slot) & (kHidden | kUnplaced)) && !(flags_at(slot) & kHiddenObject);
    };
    const auto matches_person = [&](const PersonState& p, std::uint32_t slot) {
        if (kind == Count::Population) {
            // Drowning is a role in the population, but a civilian in the casualty totals.
            return !group || (p.role != PersonRole::Drowning && p.role != PersonRole::Unknown &&
                              group_of(p.role) == *group);
        }
        if (kind == Count::Drowning) return p.role == PersonRole::Drowning;
        if (kind == Count::Askable) return p.can_be_asked && visible(slot);
        if (kind == Count::Wounded)
            return p.role == PersonRole::Squad && !p.rescue_dog && p.health < p.max_health && visible(slot);
        if (kind == Count::Dogs)
            return p.rescue_dog && visible(slot) && dog_is_free(p.id) &&
                   (script_player_ == kNoPlayer || may_call_dog(script_player_, p.id));

        const auto category = casualty_group(p);
        if (group ? *group != category : category == CasualtyGroup::Animals) return false;
        if (kind == Count::Dead) return p.dead;
        if (kind == Count::Contaminated) return p.contamination != 0;
        // The injury count includes bodies until removal. Staged casualties hidden
        // for later are excluded, but a patient being carried or transported counts.
        if (!p.injured) return false;
        if (!(world_.flags(slot) & kHidden) || p.carried_by) return true;
        const auto* mover = world_.mover(p.id);
        if (!mover) return false;
        const auto car = world_.slot(mover->vehicle);
        return in_visible_house(world_, *mover) || (car != World::kNoSlot && !(world_.flags(car) & kHidden));
    };
    const auto matches_object = [&](std::uint32_t slot) {
        const ObjectKind type = world_.kind(slot);
        const auto id = world_.id(slot);
        const bool house = type == ObjectKind::House || type == ObjectKind::OpenHouse;
        switch (kind) {
        case Count::Flag:
        case Count::NormalFlag:
            return (flags_at(slot) & flag) &&
                   (kind == Count::Flag || (visible(slot) && !fire_.destroyed(id)));
        case Count::AccessibleHouses:
            return type == ObjectKind::OpenHouse && visible(slot) && !(world_.flags(slot) & kRoofOff) &&
                   (flags_at(slot) & (1u << 6));
        case Count::LockedHouses: {
            if (type != ObjectKind::OpenHouse || !visible(slot)) return false;
            const auto* u = unit(id);
            const auto* entrance = u ? u->entrance_door() : nullptr;
            if (!entrance) return false;
            const auto& doors = world_.house_state(id).doors;
            const auto it = doors.find(entrance->id);
            return it != doors.end() && it->second.second;
        }
        case Count::Cutable:
            return (flags_at(slot) & (1u << 9)) && visible(slot) && !fire_.is_burning(id);
        case Count::Coolable:
        case Count::Extinguishable:
            if (kind == Count::Coolable && !(flags_at(slot) & (1u << 7))) return false;
            if (fire_.is_burning(id) != (kind == Count::Extinguishable) || !visible(slot)) return false;
            return !fire_.destroyed(id) &&
                   (type == ObjectKind::Vehicle || fire_.num_active_fire_children(id) > 0);
        case Count::FreeHose:
            return !catalog.defaults[slot].hydrant && vehicle_type(id) == model::vehicle_type::kFireSquad &&
                   visible(slot) && !fire_.destroyed(id) && used_connectors(id) < connector_count(id);
        case Count::Enclosed:
        case Count::FreeLadders:
        case Count::FreeBoats:
        case Count::FreeTrailers:
        case Count::EmptyLoaders:
        case Count::EmptyTrailers: {
            if (type != ObjectKind::Vehicle || !visible(slot) || fire_.destroyed(id)) return false;
            if (kind == Count::Enclosed) return (flags_at(slot) & 1u) != 0;
            const auto role = vehicle_type(id);
            if (kind == Count::FreeLadders) {
                if (role != model::vehicle_type::kTurntableLadder) return false;
                const auto& ladder = world_.ladder(id);
                return !ladder.installed || !ladder.basket_moving;
            }
            const auto* m = world_.mover(id);
            if (!m) return false;
            if (kind == Count::FreeBoats)
                return role == model::vehicle_type::kRescueBoat && !m->loaded_on &&
                       m->passengers.empty() && m->transports.empty() && !m->stretcher_patient;
            if (kind == Count::EmptyLoaders) return role == model::vehicle_type::kBulldozer && !m->loaded_on;
            const auto trailer = kind == Count::FreeTrailers ? model::vehicle_type::kBoatTrailer
                                                             : model::vehicle_type::kThwTrailer;
            return role == trailer && m->carried_objects.empty();
        }
        case Count::JumpSites:
            return type == ObjectKind::OpenHouse && visible(slot) && jumppad_target(id).has_value();
        case Count::BurningObjects: return type == ObjectKind::Object && fire_.is_burning(id);
        case Count::BurningHouses: return house && fire_.is_burning(id);
        case Count::BurntObjects: return type == ObjectKind::Object && fire_.destroyed(id) && !fire_.is_burning(id);
        case Count::BurntHouses: return house && fire_.destroyed(id) && !fire_.is_burning(id);
        case Count::BurntVehicles: return type == ObjectKind::Vehicle && fire_.destroyed(id);
        case Count::Exploded: return type == ObjectKind::Vehicle && fire_.exploded(id);
        case Count::Smoking: return type == ObjectKind::Vehicle && !fire_.destroyed(id) && fire_.is_smoking(id);
        case Count::SquadVehicles:
        case Count::Repairable: {
            if (type != ObjectKind::Vehicle || fire_.destroyed(id)) return false;
            const auto role = vehicle_type(id);
            if (role == model::vehicle_type::kNone ||
                (role >= model::vehicle_type::kTaxi && role <= model::vehicle_type::kTvHeli)) return false;
            if (kind == Count::SquadVehicles) return true;
            if (!visible(slot) || fire_.exploded(id)) return false;
            const float energy = fire_.energy(id), maximum = fire_.max_energy(id);
            return energy > 0.1f * maximum && energy < maximum;
        }
        default: return false;
        }
    };

    switch (kind) {
    case Count::Custom: break;
    case Count::Population:
    case Count::Drowning:
    case Count::Injured:
    case Count::Dead:
    case Count::Contaminated:
    case Count::Askable:
    case Count::Wounded:
    case Count::Dogs:
        if (kind == Count::Askable || kind == Count::Wounded || kind == Count::Dogs) refresh_mission_catalog();
        for (const PersonState& p : persons_.all()) {
            const auto slot = world_.slot(p.id);
            if (slot == World::kNoSlot || !matches_person(p, slot)) continue;
            ++count;
            if (stop_on_hit) return 1;
        }
        break;
    case Count::Pickable: count = mission_.pickable_animals; break;
    case Count::Roadblocks:
        refresh_mission_catalog();
        for (const auto id : roadblocks_) {
            const auto slot = world_.slot(id);
            if (slot != World::kNoSlot && visible(slot)) ++count;
        }
        break;
    case Count::JumpPads:
        refresh_mission_catalog();
        for (const auto& pad : jumppads_) {
            const auto slot = world_.slot(pad.object);
            if (slot != World::kNoSlot && visible(slot)) ++count;
        }
        break;
    case Count::Injuries:
    case Count::Deaths: {
        const auto& totals = kind == Count::Injuries ? mission_.injuries : mission_.deaths;
        for (std::size_t i = 0; i < totals.size(); ++i) {
            if (group ? static_cast<std::size_t>(*group) == i
                      : i != static_cast<std::size_t>(CasualtyGroup::Animals)) {
                count = counter_sum(count, totals[i]);
            }
        }
        break;
    }
    case Count::Flag:
    case Count::NormalFlag:
        // Both general cooling counters are fixed at one. Coolable_Objects
        // is the separate, live target count used by the cooling command.
        if (flag == (1u << 7)) {
            count = 1;
            break;
        }
        [[fallthrough]];
    default: {
        refresh_mission_catalog();
        const auto scan = [&](const auto& slots) {
            for (const auto slot : slots) {
                if (!matches_object(slot)) continue;
                ++count;
                if (stop_on_hit) break;
            }
        };
        switch (kind) {
        case Count::Objects: count = static_cast<std::int32_t>(catalog.objects.size()); break;
        case Count::Houses: count = static_cast<std::int32_t>(catalog.houses.size()); break;
        case Count::Vehicles: count = static_cast<std::int32_t>(catalog.vehicles.size()); break;
        case Count::AccessibleHouses:
        case Count::LockedHouses:
        case Count::JumpSites: scan(catalog.open_houses); break;
        case Count::BurningHouses:
        case Count::BurntHouses: scan(catalog.houses); break;
        case Count::BurningObjects:
        case Count::BurntObjects: scan(catalog.objects); break;
        case Count::FreeHose:
            for (const auto slot : catalog.hydrants) {
                if (!visible(slot) || hose_at(world_.id(slot))) continue;
                ++count;
                if (stop_on_hit) return 1;
            }
            [[fallthrough]];
        case Count::Enclosed:
        case Count::FreeLadders:
        case Count::FreeBoats:
        case Count::FreeTrailers:
        case Count::EmptyLoaders:
        case Count::EmptyTrailers:
        case Count::BurntVehicles:
        case Count::Exploded:
        case Count::Smoking:
        case Count::SquadVehicles:
        case Count::Repairable: scan(catalog.vehicles); break;
        default:
            for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
                if (!matches_object(slot)) continue;
                ++count;
                if (stop_on_hit) break;
            }
        }
        break;
    }
    }
    if (offset != mission_.counter_offsets.end()) count = counter_sum(count, offset->second);
    return count;
}

MissionScoring Simulation::compute_mission_scoring(float rating_multiplier) const {
    MissionScoring out;
    if (!legacy_scoring_.valid) {
        out.efficiency = rating_multiplier;
        return out;
    }
    const model::LegacyMapScoring& table = legacy_scoring_;
    const auto rate = [](const model::LegacyScoreRow& row, double value) -> float {
        if (value <= static_cast<double>(row.min)) return 1.0f;
        if (value >= static_cast<double>(row.max) || row.max <= row.min) return 0.0f;
        return static_cast<float>((static_cast<double>(row.max) - value) /
                                  static_cast<double>(row.max - row.min));
    };

    const float r_injuries = rate(table.injuries, mission_counter("Person injuries"));
    const float r_deaths = rate(table.deaths, mission_counter("Person deaths"));
    const float r_houses = rate(table.burnt_houses, mission_counter("Burnt Houses"));
    const float r_vehicles = rate(table.burnt_vehicles, mission_counter("Burnt Vehicles"));
    const float r_objects = rate(table.burnt_objects, mission_counter("Burnt Objects"));
    const float r_minutes = rate(table.minutes, mission_time() / 60.0);
    const auto spent = static_cast<std::int32_t>(std::clamp<std::int64_t>(
        std::int64_t{setup_.money} - money_, 0, std::numeric_limits<std::int32_t>::max()));
    const float r_budget = rate(table.budget, spent);

    out.person_result = (r_injuries + r_deaths) * 0.5f;
    out.things_result = (r_houses + r_vehicles + r_objects) / 3.0f;
    out.time_result = r_minutes;
    out.budget_result = r_budget;

    double weighted = 0.0;
    double total_factor = 0.0;
    const std::pair<const model::LegacyScoreRow&, float> rows[] = {
        {table.injuries, r_injuries},   {table.deaths, r_deaths},   {table.burnt_houses, r_houses},
        {table.burnt_vehicles, r_vehicles}, {table.burnt_objects, r_objects}, {table.minutes, r_minutes},
        {table.budget, r_budget},
    };
    for (const auto& [row, r] : rows) {
        if (row.factor > 0) {
            weighted += static_cast<double>(r) * static_cast<double>(row.factor);
            total_factor += static_cast<double>(row.factor);
        }
    }
    const float base_efficiency =
        total_factor > 0.0 ? static_cast<float>(weighted / total_factor) : 1.0f;
    out.efficiency = base_efficiency * rating_multiplier;
    return out;
}

// --- Triggers --------------------------------------------------------------------

std::string_view Simulation::trigger_name(std::size_t index) const {
    return index < triggers_.size() ? std::string_view(triggers_[index].name) : std::string_view{};
}

Vec3 Simulation::trigger_position(std::size_t index) const {
    if (index >= triggers_.size()) return {};
    const auto& trigger = triggers_[index];
    if (trigger.polygon.empty()) return {};
    Vec3 centre{};
    for (const auto point : trigger.polygon) centre = centre + point;
    return centre * (1.0f / static_cast<float>(trigger.polygon.size()));
}

std::span<const Vec3> Simulation::trigger_polygon(std::string_view name) const {
    for (const auto& trigger : triggers_) {
        if (same_ci(name, trigger.name)) return trigger.polygon;
    }
    return {};
}

bool Simulation::is_in_trigger(std::string_view name, Vec3 pos) const {
    return std::any_of(triggers_.begin(), triggers_.end(), [&](const MapTrigger& t) {
        return same_ci(t.name, name) && point_in_area(t.polygon, pos);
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
               return t.active && same_ci(t.name, name) && overlaps_trigger(s, t);
           });
}

std::vector<ObjectId> Simulation::trigger_objects(std::string_view name, std::uint32_t kind_mask) const {
    std::vector<ObjectId> out;
    // Mission 19 polls its tunnel after disabling enter/leave events.
    for (const MapTrigger& t : triggers_) {
        if (!same_ci(t.name, name)) {
            continue;
        }
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const std::uint32_t bit = 1u << static_cast<std::uint32_t>(world_.kind(s));
            if ((kind_mask & bit) != 0 && (world_.flags(s) & kHidden) == 0 && overlaps_trigger(s, t)) {
                out.push_back(world_.id(s));
            }
        }
        break; // Occupant queries resolve the first matching name.
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool Simulation::trigger_matches(std::uint32_t slot, const MapTrigger& t, std::uint32_t filter) const {
    constexpr std::uint32_t kObject = 1, kVehicle = 2, kPerson = 4, kName = 8;
    constexpr std::uint32_t kSquadVehicle = 16, kSquadPerson = 32;
    if (world_.flags(slot) & (kHidden | kUnplaced)) return false;
    const ObjectId id = world_.id(slot);
    if (filter != kName) {
        switch (world_.kind(slot)) {
        case ObjectKind::Object:
            if (!(filter & kObject)) return false;
            break;
        case ObjectKind::Vehicle:
            if (!(filter & kVehicle)) {
                if (!(filter & kSquadVehicle)) return false;
                const auto type = vehicle_type(id);
                // NPC traffic, getaway cars and the TV helicopter are not squad vehicles.
                namespace vt = model::vehicle_type;
                if (type == vt::kNone || (type >= vt::kTaxi && type <= vt::kTvHeli)) return false;
            }
            break;
        case ObjectKind::Person:
            if (!(filter & kPerson)) {
                if (!(filter & kSquadPerson)) return false;
                const auto* person = persons_.find(id);
                if (!person || person->role != PersonRole::Squad) return false;
            }
            break;
        default: return false;
        }
    }
    if ((filter & kName) && !same_ci(world_.name(slot), filter == kName ? t.name : t.target)) return false;
    return overlaps_trigger(slot, t);
}

bool Simulation::trigger_occupied(const MapTrigger& t) const {
    constexpr std::uint32_t kObject = 1, kVehicle = 2, kPerson = 4, kName = 8;
    constexpr std::uint32_t kSquadVehicle = 16, kSquadPerson = 32;
    constexpr auto kKnown = kObject | kVehicle | kPerson | kName | kSquadVehicle | kSquadPerson;
    const auto filter = t.filter & kKnown;
    if (!t.active || !filter || t.polygon.empty()) return false;
    Vec3 low = t.polygon.front(), high = low;
    for (const Vec3& p : t.polygon) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), 0};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), 0};
    }
    bool found = false;
    const auto scan = [&](SpatialGroup group, bool wanted) {
        if (found || (!wanted && filter != kName)) return;
        const float reach = std::max(1600.0f, world_.spatial().max_reach(group));
        world_.spatial().for_box(group, low.x - reach, low.y - reach, high.x + reach, high.y + reach,
                                 [&](const SpatialIndex::Entry& e) {
                                     if (!found && trigger_matches(e.slot, t, filter)) found = true;
                                 });
    };
    scan(SpatialGroup::Object, (filter & kObject) != 0);
    scan(SpatialGroup::Vehicle, (filter & (kVehicle | kSquadVehicle)) != 0);
    scan(SpatialGroup::Person, (filter & (kPerson | kSquadPerson)) != 0);
    scan(SpatialGroup::House, false);
    return found;
}

void Simulation::bind_auto_gates() {
    auto_gates_.clear();
    std::map<std::string, std::vector<std::size_t>> by_name;
    for (std::size_t i = 0; i < triggers_.size(); ++i) {
        const std::string key = fold(triggers_[i].name);
        if (key.size() > 5 && key.starts_with("gate_")) {
            by_name[key].push_back(i);
        }
    }
    if (by_name.empty()) return;
    std::map<std::string, std::vector<ObjectId>> objects;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        if (world_.kind(slot) != ObjectKind::Object) continue;
        const std::string key = fold(world_.name(slot));
        if (!by_name.contains(key)) continue;
        if (const auto unit = setup_.units.find(fold(world_.prototype(slot))); unit != setup_.units.end()) {
            const auto& clips = unit->second.animations;
            if (std::ranges::find(clips, "open") == clips.end() ||
                std::ranges::find(clips, "close") == clips.end()) {
                continue;
            }
        }
        objects[key].push_back(world_.id(slot));
    }
    for (auto& [key, trigger_indices] : by_name) {
        const auto it = objects.find(key);
        if (it == objects.end() || it->second.empty()) continue;
        auto_gates_.push_back({std::move(trigger_indices), std::move(it->second), false});
    }
}

void Simulation::update_auto_gates() {
    for (AutoGate& gate : auto_gates_) {
        bool want_open = false;
        for (const std::size_t idx : gate.triggers) {
            if (idx < triggers_.size() && trigger_occupied(triggers_[idx])) {
                want_open = true;
                break;
            }
        }
        if (want_open == gate.open) continue;
        gate.open = want_open;
        for (const ObjectId obj : gate.objects) {
            const std::uint32_t slot = world_.slot(obj);
            if (slot == World::kNoSlot || (world_.flags(slot) & (kHidden | kUnplaced)) || fire_.destroyed(obj)) {
                continue;
            }
            apply(CommandMessage{kSystemPlayer,
                                 cmd::SetObjectAnimation{obj, cmd::AnimOp::Play, want_open ? "open" : "close"}});
            if (setup_.gate_seconds > 0) {
                apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.gate_motor, world_.position(slot), true,
                                                                   false, setup_.gate_seconds, obj}});
            }
        }
    }
}

void Simulation::update_trigger_events() {
    constexpr std::uint32_t kObject = 1, kVehicle = 2, kPerson = 4, kName = 8;
    constexpr std::uint32_t kSquadVehicle = 16, kSquadPerson = 32;
    constexpr auto kKnown = kObject | kVehicle | kPerson | kName | kSquadVehicle | kSquadPerson;
    // Snapshot matches before dispatch. Occupants can receive damage on every mission tick.
    std::vector<ObjectId> matches;
    for (const MapTrigger& t : triggers_) {
        const auto filter = t.filter & kKnown;
        if (!t.active || !filter) continue;
        matches.clear();
        // Only what stands near the polygon: this runs for every trigger on every tick.
        if (t.polygon.empty()) continue;
        Vec3 low = t.polygon.front(), high = low;
        for (const Vec3& p : t.polygon) {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), 0};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), 0};
        }
        const auto scan = [&](SpatialGroup group, bool wanted) {
            if (!wanted && filter != kName) return;
            // Half the longest vehicle (vehicle_params clamps at 3000), or what the index knows.
            const float reach = std::max(1600.0f, world_.spatial().max_reach(group));
            world_.spatial().for_box(group, low.x - reach, low.y - reach, high.x + reach, high.y + reach,
                                     [&](const SpatialIndex::Entry& e) {
                                         if (trigger_matches(e.slot, t, filter)) matches.push_back(world_.id(e.slot));
                                     });
        };
        scan(SpatialGroup::Object, (filter & kObject) != 0);
        scan(SpatialGroup::Vehicle, (filter & (kVehicle | kSquadVehicle)) != 0);
        scan(SpatialGroup::Person, (filter & (kPerson | kSquadPerson)) != 0);
        scan(SpatialGroup::House, false);
        std::sort(matches.begin(), matches.end());
        for (const ObjectId id : matches) {
            MissionCall call;
            call.kind = MissionCall::Kind::Trigger;
            call.name = t.name;
            call.object = id;
            queue_mission_call(std::move(call));
        }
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

MissionCall Simulation::action_call(MissionCall::Kind kind, const Mover& m, const Action& a) const {
    MissionCall call;
    call.kind = kind;
    call.name = std::string(action_class_name(a));
    call.object = m.id;
    fill_params(call, a, m);
    if (a.type == Action::Type::MoveToPoint) call.value = a.value;
    if (a.type == Action::Type::WaterAir && static_cast<WaterAirKind>(a.mode) == WaterAirKind::Dive) {
        // The script compares slot 2 with the dive area's actor ID. A smaller
        // Diver polygon can overlap a much larger body of Deep Water.
        call.params[0] = a.other ? static_cast<std::int32_t>(a.other.value) : -1;
        call.params[1] = a.subject ? static_cast<std::int32_t>(a.subject.value) : -1;
        const auto site = dive_site(world_.position(m.slot));
        call.params[2] = site ? static_cast<std::int32_t>(*site + 1) : -1;
    }
    return call;
}

void Simulation::queue_action_call(MissionCall::Kind kind, const Mover& m, const Action& a) {
    if (mission_running()) mission_calls_.push_back(action_call(kind, m, a));
}

int Simulation::call_mission(const MissionCall& call) {
    ++mission_calls_made_[static_cast<std::size_t>(call.kind)];
    const PlayerId previous = script_player_;
    if (call.player != kNoPlayer) script_player_ = call.player;
    const int result = mission_handler_(call);
    script_player_ = previous;
    return result;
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
            const int result = call_mission(call);
            if (call.kind == MissionCall::Kind::Halt || call.kind == MissionCall::Kind::RedirectVehicle) {
                const auto it = mission_.police_signals.find({call.object, call.other});
                if (it != mission_.police_signals.end()) it->second.accepted = result != 1;
            }
            if (call.kind == MissionCall::Kind::CheckMoveCollision && result == 1) {
                // Script commands may have removed the vehicle or reallocated movers.
                if (auto* m = world_.mover(call.object); m && m->waiting_area == static_cast<std::uint32_t>(call.params[0])) {
                    m->ignore_area = true;
                }
            }
        }
    }
}

void Simulation::resolve_explosions() {
    fire_.resolve_explosions(world_, fire_events_, [this](ObjectId id) {
        // Freeplay loads MissionScript objects without activating a campaign mission.
        if (!mission_handler_ || (!is_freeplay() && !mission_running())) return true;
        MissionCall call;
        call.kind = MissionCall::Kind::Explode;
        call.object = id;
        return call_mission(call) != 1;
    });
}

// One decision per turn at the front. Reacquire the mover after script execution and
// apply the answer only to the same entry, even when the script pushed another identical wait.
void Simulation::mission_pre_actions() {
    if (!mission_running()) return;
    std::erase_if(mission_.police_signals, [&](const auto& entry) { return entry.second.seen + 1 < tick_; });
    const auto needs_pre = [](const Mover& m) {
        return !m.actions.empty() && !m.actions.front().started && !m.actions.front().pre_checked;
    };
    std::vector<ObjectId> starting;
    for (const Mover& m : world_.movers()) {
        if (needs_pre(m)) starting.push_back(m.id);
    }
    for (const ObjectId id : starting) {
        Mover* m = world_.mover(id);
        if (!m || !needs_pre(*m) || !mission_running()) continue;
        const auto serial = m->actions.front().serial;
        const auto call = action_call(MissionCall::Kind::PreAction, *m, m->actions.front());
        const int result = call_mission(call);
        m = world_.mover(id);
        if (!m || m->actions.empty() || m->actions.front().serial != serial) continue;
        if (result == 2) {
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{id}});
        } else if (result == 1) {
            m->actions.erase(m->actions.begin());
            m->route.clear();
            m->next = 0;
            m->speed = 0;
        } else {
            Action& action = m->actions.front();
            action.pre_checked = true;
            if (action.type == Action::Type::WaterAir &&
                static_cast<WaterAirKind>(action.mode) == WaterAirKind::LiftWithRope) {
                action.agent = call.value != 0 ? 1 : 0;
            }
            if (action.type == Action::Type::Order && action.mode == static_cast<unsigned>(OrderKind::Use) &&
                std::isfinite(call.value) && call.value > 0 && call.value <= 86400) {
                action.timer = call.value;
            }
        }
    }
}

// The tick's events the mission script hears of, and the casualty totals.
void Simulation::mission_events() {
    // Free play can load MissionScript handlers without starting a campaign.
    // Collect their casualty notifications before entering scripts that may issue commands.
    const bool freeplay = !mission_.status.active && is_freeplay();
    if (!mission_.status.active && !freeplay) return;
    std::vector<MissionCall> freeplay_calls;
    const auto call = [&](MissionCall::Kind kind, ObjectId object, ObjectId other = {}, Vec3 position = {}) {
        MissionCall c;
        c.kind = kind;
        c.object = object;
        c.other = other;
        c.position = position;
        if (freeplay) {
            if (mission_handler_) freeplay_calls.push_back(std::move(c));
        } else {
            queue_mission_call(std::move(c));
        }
    };
    for (const Event& e : events_) {
        if (freeplay && !std::holds_alternative<event::PersonInjured>(e) &&
            !std::holds_alternative<event::PersonDied>(e)) continue;
        std::visit(
            [&](const auto& ev) {
                using T = std::decay_t<decltype(ev)>;
                if constexpr (std::is_same_v<T, event::PersonInjured> || std::is_same_v<T, event::PersonDied>) {
                    const PersonState* p = persons_.find(ev.object);
                    const auto category = p ? casualty_group(*p) : CasualtyGroup::Civilians;
                    const auto group = static_cast<std::size_t>(category);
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
                        if (fire_.destroyed(ev.object)) {
                            call(MissionCall::Kind::FullBurned, ev.object);
                        }
                    }
                } else if constexpr (std::is_same_v<T, event::ActionTag>) {
                    MissionCall c;
                    c.kind = MissionCall::Kind::ActionTag;
                    c.name = ev.tag;
                    c.object = ev.object;
                    queue_mission_call(std::move(c));
                } else if constexpr (std::is_same_v<T, event::ShotFired>) {
                    if (ev.pierced && ev.pierced != ev.hit) {
                        call(MissionCall::Kind::Hit, ev.pierced, ev.shooter, ev.pierce_point);
                    }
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
    for (const auto& c : freeplay_calls) (void)call_mission(c);
}

bool Simulation::condition_met(const model::MapCondition& c) const {
    std::string key = c.counter;
    if (key == "houses_burning") key = "burning houses";
    else if (key == "houses_burnt") key = "burnt houses";
    else if (key == "objects_burning") key = "burning objects";
    else if (key == "objects_burnt") key = "burnt objects";
    else if (key.starts_with("total_injuries_")) key = key.substr(15) + " injuries";
    else if (key.starts_with("total_deaths_")) key = key.substr(13) + " deaths";
    const double n = mission_counter(key);
    const auto& op = c.comparison;
    return (op == "==" && n == c.value) || (op == "!=" && n != c.value) ||
           (op == "<" && n < c.value) || (op == "<=" && n <= c.value) ||
           (op == ">" && n > c.value) || (op == ">=" && n >= c.value);
}

bool Simulation::mission_default_logic(bool positive) const {
    // All positives must hold. One matching negative is sufficient.
    for (const auto& condition : conditions_) {
        if (condition.positive == positive && condition_met(condition) != positive) return !positive;
    }
    return positive;
}

// Map conditions, checked after movement.
// Native map rules. A defeat takes priority over a simultaneous win. Scripted campaigns
// with no map conditions continue to decide the result exclusively in GetMissionState.
void Simulation::check_conditions() {
    bool positive = false, all = true;
    std::string failure;
    for (const auto& c : conditions_) {
        const bool met = condition_met(c);
        const auto& label = c.text.empty() ? c.counter : c.text;
        if (c.objective) {
            const bool achieved = c.positive && met, failed = !c.positive && met;
            for (const auto& o : mission_.objectives) {
                if (same_command_name(o.key, label) &&
                    (o.accomplished != achieved || o.failed != failed)) {
                    apply(CommandMessage{kSystemPlayer, cmd::SetMissionObjectiveState{label, achieved, failed}});
                    break;
                }
            }
        }
        if (c.positive) {
            positive = true;
            all = all && met;
        } else if (met && failure.empty()) {
            failure = label;
        }
    }
    if (!failure.empty() || (positive && all)) {
        const auto result = failure.empty() ? MissionResult::Succeeded : MissionResult::Failed;
        apply(CommandMessage{kSystemPlayer, cmd::EndMission{static_cast<std::uint8_t>(result), failure, {}, 0}});
    }
}

void Simulation::begin_mission_tick() {
    // A census replaces overrides of live counters. Script counters and
    // cumulative totals survive, even when their names share a prefix.
    std::erase_if(mission_.counter_offsets, [](const auto& entry) {
        const auto kind = counter_for(entry.first).kind;
        return kind != Count::Custom && kind != Count::Injuries && kind != Count::Deaths;
    });
    if (mission_running()) update_trigger_events();
}

void Simulation::update_mission() {
    if (mission_.comment_ticks > 0) --mission_.comment_ticks;
    // The global pickup check counts dead, pullable animals even if hidden or being carried.
    constexpr std::uint32_t kPullable = 1u << 5;
    mission_.pickable_animals = 0;
    for (const auto& p : persons_.all()) {
        if (p.role == PersonRole::Animal && p.dead && world_.exists(p.id) && (object_flags(p.id) & kPullable))
            ++mission_.pickable_animals;
    }
    if (!mission_.status.active && !is_freeplay()) return;
    if (mission_.status.result != MissionResult::Running) return;
    mission_events();
    if (!mission_.status.active) return;
    if (!conditions_.empty() && (tick_ == 1 || tick_ % 5 == 0)) check_conditions();
    if (!mission_running()) return;
    dispatch_mission_calls();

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
    // A paused physics timer keeps its absolute baseline. Game timers instead
    // skip the paused deltas. Only clocks already present advance this tick.
    const auto physics_ms = physics_sample_ms(tick_, setup_.tick_rate);
    const auto delta_ms = static_cast<std::uint64_t>(dt_ * 1000.f);
    for (auto& timer : mission_.timers) {
        if (timer.suspended() || timer.sampled_tick >= tick_) continue;
        timer.elapsed_ms = timer.physics_clock ? physics_ms - timer.physics_start_ms : timer.elapsed_ms + delta_ms;
    }
    // Bound catch-up even for malicious short intervals.
    for (unsigned budget = 4096; budget && mission_running(); --budget) {
        auto& timers = mission_.timers;
        const auto it = std::find_if(timers.begin(), timers.end(), [&](const MissionTimer& t) {
            return !t.suspended() && t.sampled_tick < tick_ && t.elapsed_ms >= t.duration_ms();
        });
        if (it == timers.end()) break;
        MissionCall call;
        call.kind = MissionCall::Kind::Timer;
        call.player = it->player;
        call.name = it->name;
        call.value = it->duration_seconds;
        it->firing = true;
        (void)call_mission(call);
        // Scripts can erase, replace or reallocate the entire collection.
        const auto fired = std::find_if(timers.begin(), timers.end(),
                                        [](const MissionTimer& timer) { return timer.firing; });
        if (fired == timers.end()) continue;
        if (!fired->repeat) {
            timers.erase(fired);
        } else {
            fired->firing = false;
            const auto period = fired->duration_ms();
            fired->elapsed_ms = period && fired->elapsed_ms > period ? fired->elapsed_ms - period : 0;
            if (!period || fired->elapsed_ms < period) {
                fired->sampled_tick = tick_;
                fired->physics_start_ms = physics_ms;
            }
        }
    }
    if (mission_running()) {
        MissionCall call;
        call.kind = MissionCall::Kind::Update;
        (void)call_mission(call);
    }
    if (mission_running()) {
        MissionCall call;
        call.kind = MissionCall::Kind::State;
        (void)call_mission(call);
    }
    dispatch_mission_calls();
}

} // namespace oe::sim

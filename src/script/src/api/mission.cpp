// Campaign mission API (Mission:: timers, objectives, counters, money, countdown) and
// map triggers (Game::IsInTrigger, ActivateTrigger, DeactivateTrigger,
// CollectObstaclesOnTrigger, IsSquadInTrigger; docs/sim.md "Missions").
#include "api/bridge.hpp"
#include "host_hooks.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cstdint>
#include <string>

namespace oe::legacy_api {
namespace {

std::uint32_t trigger_kind_mask(unsigned int type_filter) {
    std::uint32_t mask = 0;
    if ((type_filter & ACTOR_OBJECT) != 0) mask |= 1u << 0;
    if ((type_filter & (ACTOR_HOUSE | ACTOR_OPEN_HOUSE)) != 0) mask |= 1u << 1;
    if ((type_filter & ACTOR_VEHICLE) != 0) mask |= 1u << 2;
    if ((type_filter & ACTOR_PERSON) != 0) mask |= 1u << 3;
    return mask == 0 ? 0x0Fu : mask;
}

} // namespace

namespace Mission {

void AddObjective(const char* key, const char* comment, const char* hint) {
    if (!bridge::simulation() || !key || !*key) return;
    bridge::execute(sim::cmd::AddMissionObjective{key, comment ? comment : "", hint ? hint : "", false});
}

void AddObjectivePlayComment(const char* key, const char* comment, const char* hint) {
    if (!bridge::simulation() || !key || !*key) return;
    bridge::execute(sim::cmd::AddMissionObjective{key, comment ? comment : "", hint ? hint : "", true});
}

void RemoveObjective(const char* key) {
    if (!bridge::simulation() || !key || !*key) return;
    bridge::execute(sim::cmd::RemoveMissionObjective{key});
}

void RemoveAllObjectives() {
    if (!bridge::simulation()) return;
    bridge::execute(sim::cmd::RemoveAllMissionObjectives{});
}

bool HasObjective(const char* key) {
    const sim::Simulation* s = bridge::simulation();
    return s && key && *key ? s->has_mission_objective(key) : false;
}

void SetObjectiveAccomplished(const char* key, bool accomplished) {
    if (!bridge::simulation() || !key || !*key) return;
    bridge::execute(sim::cmd::SetMissionObjectiveState{key, accomplished, false});
}

bool IsObjectiveAccomplished(const char* key) {
    const sim::Simulation* s = bridge::simulation();
    return s && key && *key ? s->is_mission_objective_accomplished(key) : false;
}

bool AllObjectivesAccomplished() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->all_mission_objectives_accomplished() : true;
}

bool StartSingleTimer(const char* name, float seconds, bool startPaused) {
    if (!bridge::simulation() || !name || !*name || seconds < 0.0f) return false;
    bridge::execute(sim::cmd::StartMissionTimer{name, seconds, false, startPaused});
    return true;
}

bool StartIntervalTimer(const char* name, float seconds, bool startPaused) {
    if (!bridge::simulation() || !name || !*name || seconds <= 0.0f) return false;
    bridge::execute(sim::cmd::StartMissionTimer{name, seconds, true, startPaused});
    return true;
}

bool StopTimer(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name || !s->is_mission_timer_started(name)) return false;
    bridge::execute(sim::cmd::StopMissionTimer{name});
    return true;
}

bool PauseTimer(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name || !s->is_mission_timer_started(name)) return false;
    bridge::execute(sim::cmd::SetMissionTimerPaused{name, true});
    return true;
}

bool ResumeTimer(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name || !s->is_mission_timer_started(name)) return false;
    bridge::execute(sim::cmd::SetMissionTimerPaused{name, false});
    return true;
}

bool TimerIsStarted(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    return s && name && *name ? s->is_mission_timer_started(name) : false;
}

int GetCounter(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    return s && name && *name ? static_cast<int>(s->mission_counter(name)) : 0;
}

int IncCounter(const char* name, int delta) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name) return 0;
    bridge::execute(sim::cmd::IncMissionCounter{name, static_cast<std::int32_t>(delta)});
    return static_cast<int>(s->mission_counter(name));
}

int SetCounter(const char* name, int value) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name) return 0;
    bridge::execute(sim::cmd::SetMissionCounter{name, static_cast<std::int32_t>(value)});
    return static_cast<int>(s->mission_counter(name));
}

bool IsCommentPlaying() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->is_comment_playing() : false;
}

int GetMoneyLeft() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->money()) : 0;
}

void SetMoney(int amount) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::SetMoney{static_cast<std::int32_t>(amount)});
    }
}

void StartCountDown(int seconds) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::StartMissionCountdown{static_cast<std::int32_t>(seconds)});
    }
}

void StopCountDown() {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::StopMissionCountdown{});
    }
}

void SetCountDownColor(float r, float g, float b) {
    if (bridge::simulation()) {
        bridge::execute(sim::cmd::SetMissionCountdownColor{{r, g, b}});
    }
}

} // namespace Mission

namespace Game {

bool IsInTrigger(const char* name, const Vector& pos) {
    const sim::Simulation* s = bridge::simulation();
    return s && name && *name ? s->is_in_trigger(name, bridge::vec_from_legacy(pos)) : false;
}

bool ActivateTrigger(const char* name) {
    if (!bridge::simulation() || !name || !*name) return false;
    bridge::execute(sim::cmd::SetTriggerActive{name, true});
    return true;
}

bool DeactivateTrigger(const char* name) {
    if (!bridge::simulation() || !name || !*name) return false;
    bridge::execute(sim::cmd::SetTriggerActive{name, false});
    return true;
}

bool CollectObstaclesOnTrigger(const char* name, GameObjectList& list, unsigned int typeMask) {
    list.Clear();
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name) return false;
    const auto ids = s->trigger_objects(name, trigger_kind_mask(typeMask));
    for (sim::ObjectId id : ids) {
        list.AddObject(bridge::make_game_object(id));
    }
    return !ids.empty();
}

bool IsSquadInTrigger(const char* name, unsigned int typeMask) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !name || !*name) return false;
    const auto ids = s->trigger_objects(name, trigger_kind_mask(typeMask));
    for (sim::ObjectId id : ids) {
        const std::uint32_t slot = s->world().slot(id);
        if (slot != sim::World::kNoSlot && s->world().owner(slot) != sim::kNoPlayer) {
            return true;
        }
    }
    return false;
}

} // namespace Game

bool GameObject::ActivateTrigger() {
    return Game::ActivateTrigger(GetName());
}

bool GameObject::DeactivateTrigger() {
    return Game::DeactivateTrigger(GetName());
}

} // namespace oe::legacy_api

namespace oe::script::detail {

void run_mission_callback(const sim::Simulation::MissionCallback& call) {
    const auto missions = mission_objects();
    if (missions.empty()) return;

    for (const auto& [sid, obj_name] : missions) {
        switch (call.kind) {
        case sim::Simulation::MissionCallback::Kind::Timer:
            if (has_method(sid, obj_name, "OnTimer")) {
                const Value args[] = {call.name, static_cast<double>(call.value)};
                (void)call_method(sid, obj_name, "OnTimer", args);
            }
            break;
        case sim::Simulation::MissionCallback::Kind::Trigger:
            if (has_method(sid, obj_name, "OnTrigger")) {
                Actor* actor = legacy_api::bridge::borrow_actor(legacy_api::bridge::kObject, call.object.value);
                const Value args[] = {call.name, ObjectRef{"Actor", actor}};
                (void)call_method(sid, obj_name, "OnTrigger", args);
            }
            break;
        case sim::Simulation::MissionCallback::Kind::CountDownEnded:
            if (has_method(sid, obj_name, "OnCountDownEnded")) {
                (void)call_method(sid, obj_name, "OnCountDownEnded", {});
            }
            break;
        }
    }
}

} // namespace oe::script::detail

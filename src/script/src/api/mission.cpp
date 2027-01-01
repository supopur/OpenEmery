// Campaign mission API (Mission:: timers, objectives, counters, money, countdown,
// cut-scene flags), map triggers and virtual objects (Game::..Trigger, ..VirtualObject),
// and the calls of the MissionScript the simulation asks for (docs/sim.md "Missions").
#include "api/bridge.hpp"
#include "api/texts.hpp"
#include "host_hooks.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/script/legacy_command_dispatch.hpp"
#include "oe/script/script_report.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {
thread_local const sim::MissionCall* current_call = nullptr;

struct MissionScope {
    explicit MissionScope(const sim::MissionCall& call) : previous(std::exchange(current_call, &call)) {}
    ~MissionScope() { current_call = previous; }
    const sim::MissionCall* previous;
};
} // namespace

int bridge::leaving_house(sim::ObjectId person) {
    if (person && current_call && current_call->kind == sim::MissionCall::Kind::PostAction &&
        current_call->object == person && current_call->name == "EActionLeaveHouse" &&
        current_call->params[0] > 0) {
        return current_call->params[0];
    }
    return -1;
}

namespace {

std::uint32_t trigger_kind_mask(unsigned int type_filter) {
    std::uint32_t mask = 0;
    if ((type_filter & ACTOR_OBJECT) != 0) mask |= 1u << static_cast<unsigned>(sim::ObjectKind::Object);
    if ((type_filter & ACTOR_HOUSE) != 0) mask |= 1u << static_cast<unsigned>(sim::ObjectKind::House);
    if ((type_filter & (ACTOR_HOUSE | ACTOR_OPEN_HOUSE)) != 0) {
        mask |= 1u << static_cast<unsigned>(sim::ObjectKind::OpenHouse);
    }
    if ((type_filter & ACTOR_VEHICLE) != 0) mask |= 1u << static_cast<unsigned>(sim::ObjectKind::Vehicle);
    if ((type_filter & ACTOR_PERSON) != 0) mask |= 1u << static_cast<unsigned>(sim::ObjectKind::Person);
    return mask == 0 ? 0xFFu : mask;
}

bool named(const char* s) { return s && *s; }

// The text of a game string key, else the key itself (scripts also pass plain text); api/texts.hpp.
std::string localized(const char* key) { return texts::resolve(key); }

template <class C> void command(C c) {
    if (bridge::simulation()) {
        bridge::execute(std::move(c));
    }
}

bool start_timer(const char* name, float seconds, bool repeat, bool physics_clock) {
    if (!bridge::simulation() || !named(name) || !std::isfinite(seconds) || seconds < 0.0f) return false;
    bridge::execute(sim::cmd::StartMissionTimer{name, seconds, repeat, physics_clock});
    return true;
}

bool has_timer(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    return s && named(name) && s->is_mission_timer_started(name);
}

bool squad_in(const sim::Simulation& s, const std::vector<sim::ObjectId>& ids) {
    return std::any_of(ids.begin(), ids.end(), [&](sim::ObjectId id) {
        const std::uint32_t slot = s.world().slot(id);
        if (slot == sim::World::kNoSlot) return false;
        if (const sim::PersonState* p = s.persons().find(id)) return p->role == sim::PersonRole::Squad;
        return s.world().owner(slot) != sim::kNoPlayer;
    });
}

// Objects touching a virtual object, of the kinds given.
std::vector<sim::ObjectId> in_virtual_object(const sim::Simulation& s, const char* name) {
    std::vector<sim::ObjectId> out;
    if (!named(name)) return out;
    const auto area = bridge::area_query_name(s, name);
    if (!s.has_virtual_object(area)) return out;
    for (std::uint32_t slot = 0; slot < s.world().size(); ++slot) {
        const sim::ObjectId id = s.world().id(slot);
        if (s.colliding_with_virtual_object(id, area)) out.push_back(id);
    }
    return out;
}

} // namespace

namespace Mission {

void AddObjective(const char* key, const char* pending, const char* completed) {
    if (!named(key)) return;
    // Keep both clip keys. The pending key doubles as the hint while the task is open.
    command(sim::cmd::AddMissionObjective{key, completed ? completed : "", pending ? pending : "", false});
}

void AddObjectivePlayComment(const char* key, const char* pending, const char* completed) {
    AddObjective(key, pending, completed);
}

void RemoveObjective(const char* key) {
    if (named(key)) command(sim::cmd::RemoveMissionObjective{key});
}

void RemoveAllObjectives() { command(sim::cmd::RemoveAllMissionObjectives{}); }

bool HasObjective(const char* key) {
    const sim::Simulation* s = bridge::simulation();
    return s && named(key) && s->has_mission_objective(key);
}

void SetObjectiveAccomplished(const char* key, bool accomplished) {
    const auto* s = bridge::simulation();
    if (!s || !named(key)) return;
    command(sim::cmd::SetMissionObjectiveState{key, accomplished, false});
    for (const auto& objective : s->mission_objectives()) {
        if (!sim::same_command_name(objective.key, key)) continue;
        PlayComment((accomplished ? objective.comment : objective.hint).c_str());
        break;
    }
}

bool IsObjectiveAccomplished(const char* key) {
    const sim::Simulation* s = bridge::simulation();
    // Optional tasks impose no outstanding work until the script adds them.
    // A base mission checks its retreat task even if police never entered the square.
    return s && named(key) && (s->is_mission_objective_accomplished(key) || !s->has_mission_objective(key));
}

bool AllObjectivesAccomplished() {
    const sim::Simulation* s = bridge::simulation();
    return !s || s->all_mission_objectives_accomplished();
}

int GetNumObjectivesAccomplished() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) return 0;
    return static_cast<int>(std::count_if(s->mission_objectives().begin(), s->mission_objectives().end(),
                                          [](const sim::MissionObjective& o) { return o.accomplished; }));
}

int GetNumObjectivesNotAccomplished() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->mission_objectives().size()) - GetNumObjectivesAccomplished() : 0;
}

bool IsDefaultLogicPositive() {
    const auto* s = bridge::simulation();
    return s && s->mission_default_logic(true);
}

bool IsDefaultLogicNegative() {
    const auto* s = bridge::simulation();
    return s && s->mission_default_logic(false);
}

bool StartSingleTimer(const char* name, float seconds, bool physics_clock) {
    return start_timer(name, seconds, false, physics_clock);
}

bool StartIntervalTimer(const char* name, float seconds, bool physics_clock) {
    return seconds > 0.0f && start_timer(name, seconds, true, physics_clock);
}

bool StopTimer(const char* name) {
    if (!bridge::simulation() || !named(name)) return false;
    bridge::execute(sim::cmd::StopMissionTimer{name});
    return true;
}

bool PauseTimer(const char* name) {
    if (!has_timer(name)) return false;
    bridge::execute(sim::cmd::SetMissionTimerPaused{name, true});
    return true;
}

bool ResumeTimer(const char* name) {
    if (!has_timer(name)) return false;
    bridge::execute(sim::cmd::SetMissionTimerPaused{name, false});
    return true;
}

float ModifyTimeOut(const char* name, float seconds) {
    if (!has_timer(name) || !std::isfinite(seconds)) return -1;
    bridge::execute(sim::cmd::ModifyMissionTimer{name, seconds});
    return bridge::simulation()->mission_timer_duration(name);
}

bool TimerIsStarted(const char* name) { return has_timer(name); }

int GetCounter(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    return s && named(name) ? static_cast<int>(s->mission_counter(name)) : 0;
}

int IncCounter(const char* name, int delta) {
    if (!bridge::simulation() || !named(name)) return 0;
    bridge::execute(sim::cmd::IncMissionCounter{name, static_cast<std::int32_t>(delta)});
    return GetCounter(name);
}

int DecCounter(const char* name, int delta) {
    return IncCounter(name, static_cast<std::int32_t>(0u - static_cast<std::uint32_t>(delta)));
}

int SetCounter(const char* name, int value) {
    if (!bridge::simulation() || !named(name)) return 0;
    bridge::execute(sim::cmd::SetMissionCounter{name, static_cast<std::int32_t>(value)});
    return GetCounter(name);
}

void ResetCounters() { command(sim::cmd::ResetMissionCounters{}); }

// The player the script named for camera calls (OECamera::SetTargetPlayer), else none.
sim::PlayerId camera_target() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->camera_target() : sim::kNoPlayer;
}

void StartCutScene(bool keep_height_limits) {
    command(sim::cmd::SetMissionCutscene{true, camera_target(), keep_height_limits});
}

// EndCutScene(true, 4.0f): **likely** the camera goes back to where the player had it, in
// that many seconds.
void EndCutScene(bool restore, float seconds) {
    command(sim::cmd::SetMissionCutscene{false});
    if (restore) {
        command(sim::cmd::CameraMove{{}, {}, seconds, true, false, camera_target()});
    }
}

bool IsCutSceneRunning() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->mission_status().cutscene;
}

// The seconds are the fade, which is not shown.
void ShowBlackBars(float) { command(sim::cmd::SetMissionBlackBars{true}); }
void HideBlackBars(float) { command(sim::cmd::SetMissionBlackBars{false}); }
void CloseBlackBars(float, float) { HideBlackBars(0.0f); }

void ShowMessageTickerText(const char* key, float r, float g, float b) {
    if (const std::string text = localized(key); !text.empty()) {
        command(sim::cmd::ShowMessage{sim::MessageKind::Ticker, sim::kNoObject, text, -1, {r, g, b}});
    }
}

bool IsCommentPlaying() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->is_comment_playing();
}

// Whole seconds since the mission started.
int GetMissionTime() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->mission_time()) : 0;
}

int GetMoneyLeft() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->money()) : 0;
}

void SetMoney(int amount) { command(sim::cmd::SetMoney{static_cast<std::int32_t>(amount)}); }

void StartCountDown(int seconds) {
    command(sim::cmd::StartMissionCountdown{static_cast<std::int32_t>(seconds)});
}

void StopCountDown() { command(sim::cmd::StopMissionCountdown{}); }
void PauseCountDown() { command(sim::cmd::PauseMissionCountdown{true}); }
void ResumeCountDown() { command(sim::cmd::PauseMissionCountdown{false}); }

int GetCountDownSeconds() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->mission_countdown().remaining_seconds) : 0;
}

void SetCountDownColor(float r, float g, float b) {
    command(sim::cmd::SetMissionCountdownColor{{r, g, b}});
}

} // namespace Mission

void GameObject::SetHighlighted(bool enabled) {
    if (const auto id = bridge::as_object(*this)) command(sim::cmd::SetHighlight{id, enabled});
}

void Person::SetMessageGroup(const char* group) {
    if (const auto id = bridge::as_object(*this)) command(sim::cmd::SetMessageGroup{group ? group : "", id});
}

void Person::SetDefaultMessageGroup() {
    if (const auto id = bridge::as_object(*this)) command(sim::cmd::SetMessageGroup{"", id, true});
}

const char* Person::GetMessageGroup() const {
    const auto* s = bridge::simulation();
    const auto* p = s ? s->persons().find(bridge::as_object(*this)) : nullptr;
    return p && p->message_group ? bridge::intern_name(*p->message_group) : "";
}

bool Person::HasMsgGroup() const {
    const auto* s = bridge::simulation();
    const auto* p = s ? s->persons().find(bridge::as_object(*this)) : nullptr;
    return p && (!p->message_group || !p->message_group->empty());
}

namespace Game {

int GetTick() {
    const auto* s = bridge::simulation();
    return s ? static_cast<int>(s->tick_count()) : 0;
}

// OpenEmery currently completes one physics step per simulation tick.
int GetPhysicsStep() { return GetTick(); }

void SetDefaultMessageGroup(const char* group) {
    command(sim::cmd::SetMessageGroup{group ? group : ""});
}

void CreateAreaLightsAroundTrigger(const char* trigger, const char* name, float spacing) {
    auto* s = bridge::simulation();
    if (!s || !named(trigger) || !named(name) || !std::isfinite(spacing) || spacing <= 0) return;
    const auto polygon = s->trigger_polygon(trigger);
    // Named marker objects let a script switch the whole boundary with Show / Hide.
    int remaining = 128;
    for (std::size_t i = 0; i < polygon.size() && remaining > 0; ++i) {
        const auto a = polygon[i], b = polygon[(i + 1) % polygon.size()];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float length = std::hypot(dx, dy);
        if (!std::isfinite(length) || length <= 0) continue;
        const int steps = static_cast<int>(std::min(128.f, std::ceil(length / spacing)));
        for (int j = 0; j < steps && remaining > 0; ++j, --remaining) {
            const float t = static_cast<float>(j) / static_cast<float>(steps);
            const float x = a.x + dx * t, y = a.y + dy * t;
            const auto id = s->world().next_id();
            command(sim::cmd::Spawn{sim::ObjectKind::Object, {}, name,
                                    {x, y, s->ground_height(x, y)}, 0, sim::kNoPlayer});
            if (s->world().exists(id)) command(sim::cmd::SetHighlight{id, true});
        }
    }
}

bool IsMission() {
    const auto* s = bridge::simulation();
    return s && s->mission_status().active;
}

int GetNumActors(ActorType type) { return GetActors(type).GetNumActors(); }

void SetGameSpeed(float speed) {
    if (bridge::simulation() && std::isfinite(speed)) bridge::execute(sim::cmd::SetGameSpeed{speed});
}

bool IsInTrigger(const char* name, const Vector& pos) {
    const sim::Simulation* s = bridge::simulation();
    return s && named(name) && s->is_in_trigger(name, bridge::vec_from_legacy(pos));
}

static bool set_liquid(const char* name, bool active) {
    const auto* s = bridge::simulation();
    if (!s || !named(name) || !s->has_liquid(name)) return false;
    bridge::execute(sim::cmd::SetLiquidActive{name, active});
    return true;
}

bool ActivateLiquid(const char* name) { return set_liquid(name, true); }
bool DeactivateLiquid(const char* name) { return set_liquid(name, false); }

static bool set_waiting_point(const char* name, bool active) {
    const auto* s = bridge::simulation();
    if (!s || !named(name)) return false;
    for (const auto& stage : s->landing_stages()) {
        if (sim::same_command_name(stage.name, name)) {
            bridge::execute(sim::cmd::SetWaitingPointActive{name, active});
            return true;
        }
    }
    return false;
}

bool ActivateWaitingPoint(const char* name) { return set_waiting_point(name, true); }
bool DeactivateWaitingPoint(const char* name) { return set_waiting_point(name, false); }

bool ActivateTrigger(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !named(name) || !s->has_trigger(name)) return false;
    bridge::execute(sim::cmd::SetTriggerActive{name, true});
    return true;
}

bool DeactivateTrigger(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !named(name) || !s->has_trigger(name)) return false;
    bridge::execute(sim::cmd::SetTriggerActive{name, false});
    return true;
}

bool CollectObstaclesOnTrigger(const char* name, GameObjectList& list, unsigned int typeMask) {
    const sim::Simulation* s = bridge::simulation();
    std::vector<bridge::HandleItem> items;
    if (s && named(name)) {
        for (const sim::ObjectId id : s->trigger_objects(name, trigger_kind_mask(typeMask))) {
            items.push_back({bridge::kObject, id.value});
        }
    }
    const bool any = !items.empty();
    std::tie(list.oe_list_id_, list.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return any;
}

static bool squad_vehicle(const sim::Simulation& s, sim::ObjectId id) {
    const auto type = s.vehicle_type(id);
    // Civilian traffic and the TV helicopter are numbered between the squad types.
    return type != model::vehicle_type::kNone &&
           (type < model::vehicle_type::kTaxi || type > model::vehicle_type::kTvHeli);
}

bool IsSquadInTrigger(const char* name, unsigned int typeMask) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !named(name)) return false;
    for (const auto id : s->trigger_objects(name, trigger_kind_mask(typeMask))) {
        if (const auto* person = s->persons().find(id)) {
            if (person->role == sim::PersonRole::Squad) return true;
        } else if (s->world().kind(s->world().slot(id)) == sim::ObjectKind::Vehicle && squad_vehicle(*s, id)) {
            return true;
        }
    }
    return false;
}

bool IsCivilianInTrigger(const char* name, unsigned int typeMask, bool injured_only) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !named(name)) return false;
    for (const auto id : s->trigger_objects(name, trigger_kind_mask(typeMask))) {
        if (const auto* person = s->persons().find(id)) {
            if (person->role == sim::PersonRole::Civilian && (!injured_only || person->injured)) return true;
        } else if (s->world().kind(s->world().slot(id)) == sim::ObjectKind::Vehicle) {
            const auto* mover = s->world().mover(id);
            if (!squad_vehicle(*s, id) || (mover && (mover->stretcher_patient || !mover->transports.empty()))) return true;
        }
    }
    return false;
}

bool IsSquadInVirtualObject(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    return s && squad_in(*s, in_virtual_object(*s, name));
}

bool IsCivilianInVirtualObject(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s) return false;
    const auto ids = in_virtual_object(*s, name);
    return std::any_of(ids.begin(), ids.end(), [&](sim::ObjectId id) {
        const sim::PersonState* p = s->persons().find(id);
        return p && p->role == sim::PersonRole::Civilian;
    });
}

bool IsBurningObjectInVirtualObject(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !named(name)) return false;
    const auto area = bridge::area_query_name(*s, name);
    if (!s->has_virtual_object(area)) return false;
    // Alarms poll many areas even when nothing burns. Check the owner's footprint,
    // not the individual fire point: a building can straddle the area's boundary.
    bool found = false;
    s->fire().for_each_burning([&](sim::FireId, sim::ObjectId owner, auto) {
        if (!found && owner != sim::kNoObject && s->colliding_with_virtual_object(owner, area)) {
            found = true;
        }
    });
    return found;
}

void EnableUpdateMissionOnPause(bool enabled) { command(sim::cmd::SetMissionUpdateOnPause{enabled}); }

} // namespace Game

bool GameObject::ActivateTrigger() { return Game::ActivateTrigger(GetName()); }

bool GameObject::DeactivateTrigger() { return Game::DeactivateTrigger(GetName()); }

bool GameObject::IsCollidingWithTrigger(const char* name) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    return s && id && named(name) && s->is_triggering(id, name);
}

bool GameObject::IsCollidingWithTrigger(GameObject* trigger) {
    return bridge::valid_ptr(trigger) && IsCollidingWithTrigger(trigger->GetName());
}

bool GameObject::IsTriggering(const char* name) { return IsCollidingWithTrigger(name); }

// The actor is a virtual object of the map (Game::GetActors); the point is inside its area.
bool Actor::IsInsideVirtualObject(Vector& point) {
    const sim::Simulation* s = bridge::simulation();
    const auto area = bridge::as_area(*this);
    return s && area && s->is_in_virtual_object(*area, bridge::vec_from_legacy(point));
}

} // namespace oe::legacy_api

namespace oe::script::detail {
namespace {

namespace api = oe::legacy_api;

api::GameObject* game_object(sim::ObjectId id) {
    return id ? api::bridge::borrow_game_object(id) : nullptr;
}

std::string returned_string(const Result<Value>& r) {
    if (!r) return {};
    const std::string* s = std::get_if<std::string>(&*r);
    return s ? *s : std::string();
}

double returned_number(const Result<Value>& r) {
    if (!r) return 0;
    if (const auto* i = std::get_if<std::int64_t>(&*r)) return static_cast<double>(*i);
    if (const auto* d = std::get_if<double>(&*r)) return *d;
    if (const auto* b = std::get_if<bool>(&*r)) return *b ? 1 : 0;
    return 0;
}

// One mission object's callback; nullopt (an error) if it has none.
struct Target {
    ScriptId id;
    const std::string& object;

    bool has(std::string_view method) const { return has_method(id, object, method); }
    Result<Value> call(std::string_view method, std::span<const Value> args = {}) const {
        return call_method(id, object, method, args);
    }
    double number(std::string_view method, std::span<const Value> args = {}) const {
        return has(method) ? returned_number(call(method, args)) : 0;
    }
    std::string string(std::string_view method) const {
        return has(method) ? returned_string(call(method)) : std::string();
    }
};

// GetMissionState() said the mission is over: the reason, the comment and the rating go
// into the command that ends it.
void end_mission(const Target& t, int state) {
    sim::cmd::EndMission end;
    end.result = static_cast<std::uint8_t>(state);
    const float rating_multiplier = t.has("GetRating") ? static_cast<float>(t.number("GetRating")) : 1.0f;
    if (state == api::MISSION_FAILED) {
        end.fail_reason = t.string("GetFailReason");
        end.comment = t.string("GetFailComment");
    } else {
        sim::Simulation* s = api::bridge::simulation();
        const sim::MissionScoring computed =
            s ? s->compute_mission_scoring(rating_multiplier) : sim::MissionScoring{};
        // Replicate the same final efficiency the script sees, even without a comment.
        end.rating = computed.efficiency;
        if (t.has("GetSuccessComment")) {
            api::Mission::MissionScoring scoring;
            scoring.PersonResult = computed.person_result;
            scoring.ThingsResult = computed.things_result;
            scoring.BudgetResult = computed.budget_result;
            scoring.TimeResult = computed.time_result;
            scoring.Efficiency = computed.efficiency;
            const Value args[] = {ObjectRef{"MissionScoring", &scoring}};
            end.comment = returned_string(t.call("GetSuccessComment", args));
        }
    }
    if (!end.comment.empty()) {
        end.comment = api::texts::resolve(end.comment);
    }
    api::bridge::execute(std::move(end));
}

// OnPreAction / OnPostAction / OnAbortAction; returns the ActionCallbackResult.
int action_call(const Target& t, const char* method, const sim::MissionCall& call) {
    if (!t.has(method)) return api::ACTION_CONTINUE;
    int result = api::ACTION_CONTINUE;
    const auto run = [&](const std::string& name) {
        api::ActionCallback data;
        data.Owner = game_object(call.object);
        for (std::size_t i = 0; i < call.params.size(); ++i) {
            data.Parameters[i].iValue = call.params[i];
        }
        // Scripts write through these pointers, and some do so in OnPostAction or
        // OnAbortAction too, so every phase hands out real storage instead of the raw
        // parameter. Only OnPreAction can update the Use duration or the rope's
        // house check. Keep these values local since nested commands can replace
        // the mover or the current action.
        const bool pre = call.kind == sim::MissionCall::Kind::PreAction;
        float unused_seconds = call.value;
        float self_damage = 0;  // a fist fight never hurts the one who starts it
        int ignore_house = call.value != 0 ? 1 : 0;
        char activate = 1;      // a thrown stone always flies
        if (name == "EActionUse") data.Parameters[2].pValue = pre ? &call.value : &unused_seconds;
        if (name == "EActionFistFight") data.Parameters[1].pValue = &self_damage;
        if (name == "EActionLiftWithRope") data.Parameters[1].pValue = &ignore_house;
        if (name == "EActionThrowStone") data.Parameters[4].pValue = &activate;
        if (name == "EActionArrestPerson" || name == "EActionArrest") {
            data.Parameters[1].bValue = call.params[1] != 0;
        }
        if (name == "EActionShowHide") data.Parameters[0].bValue = call.params[0] != 0;
        if (name == "EActionMoveToPoint") {
            data.Parameters[0].fValue = call.value / api::bridge::kUnitsPerScriptSpeed;
        }
        if (name == "EActionEvacuate" && !call.params[0]) data.Parameters[0].iValue = -1;
        if (name == "EActionDive") {
            data.Parameters[2].iValue = call.params[2] > 0
                ? static_cast<int>(api::bridge::kAreaIdBase) + call.params[2]
                : -1;
        }
        const Value args[] = {name, ObjectRef{"ActionCallback", &data}};
        const int answer = static_cast<int>(returned_number(t.call(method, args)));
        if (self_damage != 0) report_partial("EActionFistFight: the self damage factor is ignored");
        if (pre && name == "EActionLiftWithRope") call.value = ignore_house != 0 ? 1.f : 0.f;
        if (activate != 1) report_partial("EActionThrowStone: cancelling the throw is ignored");
        if (answer == api::ACTION_CLEAR && call.kind == sim::MissionCall::Kind::PreAction) {
            result = api::ACTION_CLEAR;
        } else if (answer == api::ACTION_SKIP && result == api::ACTION_CONTINUE) {
            result = api::ACTION_SKIP;
        }
    };
    run(call.name);
    // Walking and driving to a point also goes by EActionFindPath (mission 1 tests it).
    if (call.name == "EActionMove") run("EActionFindPath");
    // A regular arrest includes taking hold of the person. The missions check
    // either spelling before an arrest and react to the link on completion.
    if (call.name == "EActionArrestPerson") {
        if (call.kind == sim::MissionCall::Kind::PreAction && result == api::ACTION_CONTINUE)
            run("EActionArrest");
        if (call.kind == sim::MissionCall::Kind::PostAction) run("EActionLinkPerson");
    }
    if (call.name == "EActionFistFight" && result == api::ACTION_CONTINUE) run("EActionFightPerson");
    return result;
}

// Missing, void and failed calls leave the engine default in place.
bool refused(const Result<Value>& answer) {
    if (!answer) return false;
    if (const auto* b = std::get_if<bool>(&*answer)) return !*b;
    if (const auto* i = std::get_if<std::int64_t>(&*answer)) return *i == 0;
    return false;
}

int run_on(const Target& t, const sim::MissionCall& call) {
    using Kind = sim::MissionCall::Kind;
    const auto object_call = [&](const char* method) {
        if (t.has(method)) {
            const Value args[] = {ObjectRef{"GameObject", game_object(call.object)}};
            (void)t.call(method, args);
        }
    };
    const auto plain = [&](const char* method) {
        if (t.has(method)) (void)t.call(method);
    };
    switch (call.kind) {
    case Kind::Update:
        plain("Update");
        if (api::Mission::IsCutSceneRunning()) plain("UpdateCutScene");
        break;
    case Kind::State:
        if (const int state = static_cast<int>(t.number("GetMissionState"));
            state == api::MISSION_SUCCEEDED || state == api::MISSION_FAILED) {
            end_mission(t, state);
        }
        break;
    case Kind::Timer:
        if (t.has("OnTimer")) {
            const Value args[] = {call.name, static_cast<double>(call.value)};
            (void)t.call("OnTimer", args);
        }
        break;
    case Kind::CountDownEnded: plain("OnCountDownEnded"); break;
    case Kind::CheckMoveCollision:
        if (t.has("OnCheckMoveCollision")) {
            const auto area = static_cast<std::uint32_t>(call.params[0]);
            const Value args[] = {ObjectRef{"GameObject", game_object(call.object)},
                                  ObjectRef{"Actor", api::bridge::borrow_actor(api::bridge::kArea, area)}};
            const auto answer = static_cast<int>(returned_number(t.call("OnCheckMoveCollision", args)));
            return answer == api::MCC_IGNORE_CONTINUE ? 1 : 0;
        }
        break;
    case Kind::Trigger:
        if (t.has("OnTrigger")) {
            const Value args[] = {call.name,
                                  ObjectRef{"Actor", api::bridge::borrow_actor(api::bridge::kObject,
                                                                               call.object.value)}};
            (void)t.call("OnTrigger", args);
        }
        break;
    case Kind::StartBurning: object_call("OnStartBurning"); break;
    case Kind::StopBurning: object_call("OnStopBurning"); break;
    case Kind::FullBurned: object_call("OnObjectFullburned"); break;
    case Kind::Explode:
        if (t.has("OnExplode")) {
            const Value args[] = {ObjectRef{"GameObject", game_object(call.object)}};
            return refused(t.call("OnExplode", args)) ? 1 : 0;
        }
        break;
    case Kind::PhysicsEvent: object_call("OnPhysicsEvent"); break;
    case Kind::MissionLeft: object_call("OnMissionLeft"); break;
    case Kind::PersonInjured:
    case Kind::PersonKilled:
    case Kind::SquadArrived: {
        const char* method = call.kind == Kind::PersonInjured  ? "OnPersonInjured"
                             : call.kind == Kind::PersonKilled ? "OnPersonKilled"
                                                               : "OnSquadArrived";
        if (t.has(method)) {
            const Value args[] = {ObjectRef{"Person", api::bridge::borrow_person(call.object)}};
            (void)t.call(method, args);
        }
        break;
    }
    case Kind::BrowserOpened:
    case Kind::BrowserClicked: {
        const char* method = call.kind == Kind::BrowserOpened ? "OnVehicleBrowserOpened" : "OnVehicleBrowserClicked";
        if (t.has(method)) {
            const Value args[] = {static_cast<std::int64_t>(call.params[0])};
            (void)t.call(method, args);
        }
        break;
    }
    case Kind::JumpToEntry: plain("OnJumpToEntryPoint"); break;
    case Kind::UnitSelected:
        if (t.has("OnUnitSelected")) {
            const Value args[] = {ObjectRef{"GameObject", game_object(call.object)}};
            return refused(t.call("OnUnitSelected", args)) ? 1 : 0;
        }
        break;
    case Kind::SquadVehicleArrived:
        if (t.has("OnSquadVehicleArrived")) {
            const Value args[] = {ObjectRef{"Vehicle", api::bridge::borrow_vehicle(call.object)}};
            (void)t.call("OnSquadVehicleArrived", args);
        }
        break;
    case Kind::ActionTag:
        if (t.has("OnActionTag")) {
            const Value args[] = {call.name};
            (void)t.call("OnActionTag", args);
        }
        break;
    case Kind::Hit:
        if (t.has("OnHit")) {
            api::Vector point = api::bridge::vec_to_legacy(call.position);
            const Value args[] = {ObjectRef{"GameObject", game_object(call.other)},
                                  ObjectRef{"GameObject", game_object(call.object)},
                                  ObjectRef{"Vector", &point}};
            (void)t.call("OnHit", args);
        }
        break;
    case Kind::Halt:
        if (t.has("OnHalt")) {
            const Value args[] = {ObjectRef{"Person", api::bridge::borrow_person(call.object)},
                                  ObjectRef{"GameObject", game_object(call.other)}};
            return refused(t.call("OnHalt", args)) ? 1 : 0;
        }
        break;
    case Kind::RedirectVehicle:
        if (t.has("OnRedirectVehicle")) {
            const Value args[] = {ObjectRef{"Person", api::bridge::borrow_person(call.object)},
                                  ObjectRef{"Vehicle", api::bridge::borrow_vehicle(call.other)}};
            return refused(t.call("OnRedirectVehicle", args)) ? 1 : 0;
        }
        break;
    case Kind::HeliReachedFollowTarget:
        if (t.has("OnHeliHasReachedFollowTarget")) {
            const Value args[] = {ObjectRef{"GameObject", game_object(call.object)},
                                  ObjectRef{"GameObject", game_object(call.other)}};
            (void)t.call("OnHeliHasReachedFollowTarget", args);
        }
        break;
    case Kind::Collision:
        if (t.has("OnCollision")) {
            const Value args[] = {ObjectRef{"GameObject", game_object(call.object)},
                                  ObjectRef{"GameObject", game_object(call.other)}};
            (void)t.call("OnCollision", args);
        }
        break;
    case Kind::PreAction: return action_call(t, "OnPreAction", call);
    case Kind::PostAction: return action_call(t, "OnPostAction", call);
    case Kind::AbortAction: (void)action_call(t, "OnAbortAction", call); break;
    case Kind::PathFinished:
        if (t.has("OnPathFinished")) {
            const Value args[] = {call.name, ObjectRef{"GameObject", game_object(call.object)}};
            if (static_cast<int>(returned_number(t.call("OnPathFinished", args))) == api::PATH_DELETE) {
                api::bridge::execute(sim::cmd::Remove{call.object});
            }
        }
        break;
    case Kind::CameraTransitionFinished: plain("OnCameraTransitionFinished"); break;
    }
    return 0;
}

} // namespace

bool run_mission_command_hook(const char* method, std::string_view command, sim::ObjectId caller,
                              sim::ObjectId target) {
    bool allowed = true;
    for (const auto& [sid, object] : mission_objects()) {
        if (!has_method(sid, object, method)) continue;
        const Value args[] = {std::string(command), ObjectRef{"GameObject", game_object(caller)},
                              ObjectRef{"Actor", api::bridge::borrow_actor(api::bridge::kObject,
                                                                           target.value)}};
        const Result<Value> answer = call_method(sid, object, method, args);
        if (refused(answer)) allowed = false;
    }
    return allowed;
}

int run_mission_call(const sim::MissionCall& call) {
    const api::MissionScope scope(call);
    int result = 0;
    for (const auto& [sid, object] : mission_objects()) {
        result = std::max(result, run_on(Target{sid, object}, call));
    }
    return result;
}

} // namespace oe::script::detail

namespace oe::script {

bool check_send_to_target(Vec3 destination) {
    constexpr auto method = "OnCheckSendToTarget";
    for (const auto& [sid, object] : detail::mission_objects()) {
        if (!detail::has_method(sid, object, method)) continue;
        auto point = legacy_api::bridge::vec_to_legacy(destination);
        const Value args[] = {ObjectRef{"Vector", &point}};
        if (detail::refused(detail::call_method(sid, object, method, args))) return false;
    }
    return true;
}

} // namespace oe::script

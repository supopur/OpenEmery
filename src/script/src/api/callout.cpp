// OpenEmery OECallout namespace (api/openemery/callout.json): freeplay callouts
// (docs/modding/openemery-api.md, docs/sim.md "Callouts").
//
// The simulation keeps the callout types and the running calls (sim/callouts.hpp) and runs
// them inside the tick; run_callout_method calls the method of the script object that made
// the type, int call first.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

constexpr std::size_t kMaxReported = 256;

// Writes to the running script's messages, once for each text.
void report_once(std::string_view what, std::string_view detail = {}) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OECallout: ";
    if (!detail.empty()) {
        text += "'";
        text += detail.substr(0, 128);
        text += "': ";
    }
    text += what;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(Severity::Warning, std::move(text));
    }
}

std::string str(const char* s) {
    return s ? std::string(s) : std::string();
}

const sim::Callout* call_of(int call) {
    sim::Simulation* s = bridge::simulation();
    return s && call > 0 ? s->callouts().find(static_cast<std::uint32_t>(call)) : nullptr;
}

const sim::CalloutObjective* objective_of(int objective) {
    sim::Simulation* s = bridge::simulation();
    return s && objective > 0 ? s->callouts().objective(static_cast<std::uint32_t>(objective)) : nullptr;
}

void rule(sim::CalloutRule which, const char* name, int count, float a = 0, float b = 0) {
    bridge::execute(sim::cmd::SetCalloutRule{which, str(name), count, a, b, 0});
}

void set(int call, sim::CalloutValue value, sim::cmd::SetCallout c = {}) {
    if (!call_of(call)) {
        report_once("there is no call of that number");
        return;
    }
    c.call = static_cast<std::uint32_t>(call);
    c.value = value;
    bridge::execute(std::move(c));
}

// The object of a script's pointer, or nothing.
sim::ObjectId object_of(const GameObject* object) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id =
        s && object && bridge::valid_ptr(object) ? bridge::as_object(*object) : sim::ObjectId{};
    return id && s->world().exists(id) ? id : sim::ObjectId{};
}

int add_objective(int call, sim::ObjectiveKind kind, sim::ObjectId object, float radius = 0,
                  const char* text = nullptr) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !call_of(call)) {
        report_once("there is no call of that number");
        return 0;
    }
    const std::uint32_t id = s->callouts().next_objective_id();
    bridge::execute(sim::cmd::AddObjective{static_cast<std::uint32_t>(call), kind, object, radius, str(text)});
    if (!s->callouts().objective(id)) {
        report_once("the call takes no such objective (the object does not fit it)");
        return 0;
    }
    return static_cast<int>(id);
}

} // namespace

namespace OECallout {

bool Register(const char* name, float weight, const char* category, int maxActive) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name) {
        return false;
    }
    const oe::script::ScriptId script = oe::script::detail::current_script();
    if (const char* problem = oe::script::detail::callout_problem(script, name)) {
        report_once(problem, name);
        return false;
    }
    bridge::execute(sim::cmd::RegisterCallout{script, name, str(category), weight, maxActive});
    const sim::CalloutType* type = s->callouts().type(name);
    if (!type || type->script != script) {
        report_once("too many callout types, or the name or category is too long", name);
        return false;
    }
    return true;
}

void SetEnabled(bool on) {
    rule(sim::CalloutRule::Enabled, "", on ? 1 : 0);
}

void SetInterval(float minSeconds, float maxSeconds) {
    rule(sim::CalloutRule::Interval, "", 0, minSeconds, maxSeconds);
}

void SetMaxActive(int count) {
    rule(sim::CalloutRule::MaxActive, "", count);
}

void SetCategoryEnabled(const char* category, bool on) {
    rule(sim::CalloutRule::CategoryEnabled, category, on ? 1 : 0);
}

void SetCategoryLimit(const char* category, int count) {
    rule(sim::CalloutRule::CategoryLimit, category, count);
}

void SetWeight(const char* name, float weight) {
    rule(sim::CalloutRule::Weight, name, 0, weight);
}

int Start(const char* name) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !name) {
        return 0;
    }
    if (!s->callouts().type(name)) {
        report_once("no callout type of that name is registered", name);
        return 0;
    }
    const std::uint32_t id = s->callouts().next_id();
    bridge::execute(sim::cmd::StartCallout{name});
    return s->callouts().find(id) ? static_cast<int>(id) : 0;
}

int GetActiveCount() {
    sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->callouts().active_count()) : 0;
}

void SetPlace(int call, const Vector& place) {
    sim::cmd::SetCallout c;
    c.position = bridge::vec_from_legacy(place);
    set(call, sim::CalloutValue::Place, std::move(c));
}

void SetTarget(int call, GameObject* target) {
    sim::cmd::SetCallout c;
    c.object = object_of(target);
    if (!c.object) {
        report_once("there is no such object");
        return;
    }
    set(call, sim::CalloutValue::Target, std::move(c));
}

void SetTitle(int call, const char* title) {
    sim::cmd::SetCallout c;
    c.text = title ? oe::script::detail::game_string(title).value_or(title) : std::string();
    set(call, sim::CalloutValue::Title, std::move(c));
}

void SetWorth(int call, int worth) {
    sim::cmd::SetCallout c;
    c.integer = worth;
    set(call, sim::CalloutValue::Worth, std::move(c));
}

void Hide(int call, float delaySeconds, float radius) {
    sim::cmd::SetCallout c;
    c.a = delaySeconds;
    c.b = radius;
    set(call, sim::CalloutValue::Hide, std::move(c));
}

void SetArrivalRadius(int call, float radius) {
    sim::cmd::SetCallout c;
    c.a = radius;
    set(call, sim::CalloutValue::ArrivalRadius, std::move(c));
}

void SetEscalation(int call, bool on, float speed) {
    sim::cmd::SetCallout c;
    c.integer = on ? 1 : 0;
    c.a = speed;
    set(call, sim::CalloutValue::Escalation, std::move(c));
}

void SetUrgency(int call, int urgency) {
    sim::cmd::SetCallout c;
    c.integer = urgency;
    set(call, sim::CalloutValue::Urgency, std::move(c));
}

void RemoveSpawned(int call, float delaySeconds) {
    sim::cmd::SetCallout c;
    c.a = delaySeconds;
    set(call, sim::CalloutValue::RemoveSpawned, std::move(c));
}

void RemoveSpawnedOutOfView(int call) {
    sim::cmd::SetCallout c;
    c.integer = 1;
    set(call, sim::CalloutValue::RemoveSpawned, std::move(c));
}

void Reveal(int call) {
    set(call, sim::CalloutValue::Reveal);
}

void End(int call, bool success) {
    sim::cmd::SetCallout c;
    c.integer = success ? 1 : 0;
    set(call, sim::CalloutValue::End, std::move(c));
}

void AddObject(int call, GameObject* object) {
    sim::cmd::SetCallout c;
    c.object = object_of(object);
    set(call, sim::CalloutValue::AddObject, std::move(c));
}

void KeepObject(int call, GameObject* object) {
    sim::cmd::SetCallout c;
    c.object = object_of(object);
    set(call, sim::CalloutValue::KeepObject, std::move(c));
}

int AddFire(int call, GameObject* object, float radius) {
    return add_objective(call, sim::ObjectiveKind::Fire, object_of(object), radius);
}

int AddCasualty(int call, GameObject* person) {
    return add_objective(call, sim::ObjectiveKind::Casualty, object_of(person));
}

int AddRescue(int call, GameObject* person) {
    return add_objective(call, sim::ObjectiveKind::Rescue, object_of(person));
}

int AddArrest(int call, GameObject* person) {
    return add_objective(call, sim::ObjectiveKind::Arrest, object_of(person));
}

int AddTask(int call, const char* text) {
    return add_objective(call, sim::ObjectiveKind::Task, {}, 0, text);
}

void Complete(int objective, bool success) {
    if (!objective_of(objective)) {
        report_once("there is no objective of that number");
        return;
    }
    bridge::execute(sim::cmd::CompleteObjective{static_cast<std::uint32_t>(objective), success});
}

bool IsDone(int objective) {
    const sim::CalloutObjective* o = objective_of(objective);
    return o && o->done;
}

int GetOpenObjectives(int call) {
    int open = 0;
    if (const sim::Callout* c = call_of(call)) {
        for (const sim::CalloutObjective& o : c->objectives) {
            open += o.done ? 0 : 1;
        }
    }
    return open;
}

bool IsActive(int call) {
    const sim::Callout* c = call_of(call);
    return c && c->active();
}

bool IsRevealed(int call) {
    const sim::Callout* c = call_of(call);
    return c && c->revealed_at >= 0;
}

Vector GetPlace(int call) {
    const sim::Callout* c = call_of(call);
    return bridge::vec_to_legacy(c ? c->place : oe::Vec3{});
}

const char* GetType(int call) {
    const sim::Callout* c = call_of(call);
    return bridge::intern_name(c ? std::string_view(c->type) : std::string_view());
}

// The number of the index-th running call, oldest first; 0 past the last.
int GetActive(int index) {
    sim::Simulation* s = bridge::simulation();
    if (s && index >= 0) {
        for (const auto& [id, call] : s->callouts().calls()) {
            if (call.active() && index-- == 0) {
                return static_cast<int>(id);
            }
        }
    }
    return 0;
}

const char* GetTitle(int call) {
    const sim::Callout* c = call_of(call);
    return bridge::intern_name(c ? std::string_view(c->title) : std::string_view());
}

int GetWorth(int call) {
    const sim::Callout* c = call_of(call);
    return c ? c->worth : 0;
}

GameObject* GetTarget(int call) {
    const sim::Callout* c = call_of(call);
    return bridge::borrow_game_object(c ? c->target : sim::kNoObject);
}

// What the players' list shows, or what SetUrgency holds; -1: no such call, or not listed.
int GetUrgency(int call) {
    const sim::Callout* c = call_of(call);
    if (!c) {
        return -1;
    }
    if (c->urgency_override >= 0) {
        return c->urgency_override;
    }
    for (const sim::CalloutInfo& info : *bridge::simulation()->callouts().view()) {
        if (info.id == c->id) {
            return static_cast<int>(info.urgency);
        }
    }
    return -1;
}

bool IsCategoryEnabled(const char* category) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !category) {
        return false;
    }
    const auto& off = s->callouts().rules().off_categories;
    return std::find(off.begin(), off.end(), category) == off.end();
}

bool IsRegistered(const char* name) {
    sim::Simulation* s = bridge::simulation();
    return s && name && s->callouts().type(name);
}

} // namespace OECallout
} // namespace oe::legacy_api

namespace oe::script::detail {

bool run_callout_method(const sim::Simulation::CalloutCall& call) {
    sim::Simulation* s = bridge_simulation();
    if (!s) {
        return true;
    }
    if (!script_loaded(call.script)) {
        s->execute(sim::cmd::SetCalloutRule{sim::CalloutRule::DropScript, {}, 0, 0, 0, call.script});
        return true;
    }
    const char* method = sim::callout_method_name(call.method);
    if (!script_has_method(call.script, call.type, method)) {
        return true;
    }
    std::vector<Value> args{std::int64_t{call.call}};
    if (call.method == sim::CalloutMethod::OnArrived) {
        args.emplace_back(game_object_ref(call.unit));
    } else if (call.method == sim::CalloutMethod::OnEnd) {
        args.emplace_back(call.success);
    }
    const Result<Value> result = call_method(call.script, call.type, method, args);
    if (call.method != sim::CalloutMethod::OnSetup) {
        return true;
    }
    if (!result) {
        return false;
    }
    if (const bool* b = std::get_if<bool>(&*result)) {
        return *b;
    }
    if (const std::int64_t* i = std::get_if<std::int64_t>(&*result)) {
        return *i != 0;
    }
    return true;
}

} // namespace oe::script::detail

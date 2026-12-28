// OpenEmery OEHook namespace (api/openemery/hook.json): a mod's script is asked before the
// engine decides something and may refuse or change it (docs/modding/openemery-api.md
// "Hooks", docs/sim.md "Hooks", D-184).
//
// The simulation keeps the registrations and says when to ask (sim::Simulation::HookHandler);
// run_hook_callback makes the call. A callback is "Function" or "Object::Method" of the
// script that set it: void F(GameObject* subject, GameObject* other). While it runs, the
// bridge refuses commands (api/command_box.cpp) and the writes that are no commands
// (bridge::refused_in_hook, and the scratch copy in detail::presentation).
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/script/script_report.hpp"

#include <cmath>
#include <string>
#include <string_view>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

// The decision being asked about; null outside a hook.
struct Asked {
    const sim::HookCall* call = nullptr;
    sim::HookAnswer answer;
};

Asked*& asked_slot() {
    static Asked* asked = nullptr;
    return asked;
}

std::string_view text_of(const char* s) {
    return s ? std::string_view(s) : std::string_view();
}

void warn(const std::string& what) {
    oe::script::detail::script_output(Severity::Warning, "OEHook: " + what);
}

} // namespace

namespace bridge {

bool refused_in_hook(const char* what) {
    const sim::Simulation* s = simulation();
    if (!s || !s->in_hook()) {
        return false;
    }
    if (script::reporting()) {
        script::report_rejected(std::string("OEHook: ") + what + " is refused inside a hook");
    }
    return true;
}

} // namespace bridge

namespace OEHook {

bool Set(const char* hook, const char* callback) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    const std::size_t kind = sim::hook_kind(text_of(hook));
    if (kind >= sim::kHookKinds) {
        warn("'" + std::string(text_of(hook).substr(0, sim::kMaxHookCallbackLength)) + "' is no hook");
        return false;
    }
    const std::string_view name = text_of(callback);
    const std::uint32_t script = oe::script::detail::current_script();
    if (name.size() > sim::kMaxHookCallbackLength) {
        warn("the callback name is too long");
        return false;
    }
    if (const char* problem = oe::script::detail::hook_callback_problem(script, name)) {
        warn("'" + std::string(name) + "': " + problem);
        return false;
    }
    return bridge::try_execute(
        sim::cmd::SetHook{script, static_cast<sim::HookKind>(kind), std::string(name)});
}

bool Clear(const char* hook, const char* callback) {
    sim::Simulation* s = bridge::simulation();
    const std::size_t kind = sim::hook_kind(text_of(hook));
    if (!s || kind >= sim::kHookKinds) {
        return false;
    }
    const std::uint32_t script = oe::script::detail::current_script();
    const std::string_view name = text_of(callback);
    bool mine = false;
    for (const sim::HookRegistration& r : s->hooks().list[kind]) {
        mine = mine || (r.script == script && r.callback == name);
    }
    return mine && bridge::try_execute(
                       sim::cmd::ClearHook{script, static_cast<sim::HookKind>(kind), std::string(name)});
}

bool Has(const char* hook) {
    const sim::Simulation* s = bridge::simulation();
    const std::size_t kind = sim::hook_kind(text_of(hook));
    return s && kind < sim::kHookKinds && s->hooks().has(static_cast<sim::HookKind>(kind));
}

float Amount() {
    const Asked* a = asked_slot();
    if (!a) return 0;
    return a->answer.amount >= 0 ? a->answer.amount : a->call->amount;
}

int Kind() {
    const Asked* a = asked_slot();
    return a ? a->call->kind : 0;
}

const char* Text() {
    const Asked* a = asked_slot();
    return a ? bridge::intern_name(a->call->text) : "";
}

Vector Point() {
    const Asked* a = asked_slot();
    return a ? bridge::vec_to_legacy(a->call->point) : Vector{};
}

int Player() {
    const Asked* a = asked_slot();
    return a ? static_cast<int>(a->call->player.value) : 0;
}

void Deny() {
    if (Asked* a = asked_slot()) {
        a->answer.deny = true;
    }
}

void SetAmount(float amount) {
    Asked* a = asked_slot();
    if (a && std::isfinite(amount) && amount >= 0) {
        a->answer.amount = amount;
    }
}

} // namespace OEHook
} // namespace oe::legacy_api

namespace oe::script::detail {

sim::HookAnswer run_hook_callback(const sim::HookCall& call) {
    // Long enough for any sensible hook, short enough that a broken one does not stop the game.
    constexpr std::uint32_t kHookTimeLimitMs = 100;
    sim::HookAnswer answer;
    sim::Simulation* s = bridge_simulation();
    if (!s) {
        answer.status = sim::HookAnswer::Status::Skipped;
        return answer;
    }
    const std::string name = call.callback.substr(0, sim::kMaxHookCallbackLength);
    if (call.dropped) {
        script_output_for(call.script, ScriptMessage::Severity::Warning,
                          "OEHook: '" + name + "' (" + sim::hook_name(call.hook) + ") failed " +
                              std::to_string(sim::kMaxHookFailures) + " times in a row; the hook is off");
        return answer;
    }
    if (!script_loaded(call.script)) {
        answer.status = sim::HookAnswer::Status::Gone;
        return answer;
    }
    if (current_script() != 0) { // never enter the interpreter a second time
        answer.status = sim::HookAnswer::Status::Skipped;
        return answer;
    }
    using oe::legacy_api::Asked;
    using oe::legacy_api::asked_slot;
    Asked asked{&call, {}};
    const Value args[] = {game_object_ref(call.subject), game_object_ref(call.other)};
    asked_slot() = &asked;
    const std::uint32_t limit = set_call_time_limit(kHookTimeLimitMs);
    if (limit != 0 && limit < kHookTimeLimitMs) set_call_time_limit(limit); // a shorter one stays
    const std::string_view view = call.callback;
    bool ok;
    if (const std::size_t at = view.rfind("::"); at != std::string_view::npos) {
        ok = bool(call_method(call.script, view.substr(0, at), view.substr(at + 2), args));
    } else {
        ok = bool(call_function(call.script, view, args));
    }
    set_call_time_limit(limit);
    asked_slot() = nullptr;
    if (!ok) {
        answer.status = sim::HookAnswer::Status::Failed;
        return answer;
    }
    return asked.answer;
}

} // namespace oe::script::detail

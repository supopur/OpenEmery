// OpenEmery OETimer namespace (api/openemery/timers.json): timers that call a function of the
// script that started them (docs/modding/openemery-api.md, docs/sim.md "Timers").
//
// The simulation keeps the timers and says when one is due (sim::Simulation::TimerCall);
// run_timer_callback makes the call. A callback is "Function" or "Object::Method" of the
// calling script, checked when the timer is started:
// void F(GameObject* owner, int timer, int user).
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

// Bad mods make names without end; after this many messages the timers stay silent.
constexpr std::size_t kMaxReported = 1024;

// Writes to the running script's messages, once for each text.
void report_once(std::string_view callback, const char* what) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OETimer: '";
    text += callback.substr(0, sim::kMaxTimerCallbackLength);
    text += "': ";
    text += what;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(Severity::Warning, std::move(text));
    }
}

// The new timer's id, or 0.
int start(float seconds, const char* callback, const GameObject* owner, int user, float first, bool repeat) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    const std::string_view name = callback ? std::string_view(callback) : std::string_view();
    sim::ObjectId object;
    if (owner) {
        object = bridge::valid_ptr(owner) ? bridge::as_object(*owner) : sim::ObjectId{};
        if (!object || !s->world().exists(object)) {
            report_once(name, "the owner is not an object");
            return 0;
        }
    }
    const std::uint32_t script = oe::script::detail::current_script();
    if (const char* problem = oe::script::detail::callback_problem(script, name)) {
        report_once(name, problem);
        return 0;
    }
    const sim::TimerTable& timers = s->world().timers();
    if (const sim::TimerStatus status = timers.check(script, name); status != sim::TimerStatus::Ok) {
        report_once(name, sim::timer_status_text(status));
        return 0;
    }
    const std::uint32_t id = timers.next_id();
    bridge::execute(sim::cmd::StartTimer{script, std::string(name), object, user, seconds, first, repeat});
    if (!timers.find(id)) { // all else was asked above
        report_once(name, sim::timer_status_text(sim::TimerStatus::BadTime));
        return 0;
    }
    return static_cast<int>(id);
}

const sim::Timer* find(int timer) {
    sim::Simulation* s = bridge::simulation();
    return s && timer > 0 ? s->world().timers().find(static_cast<std::uint32_t>(timer)) : nullptr;
}

} // namespace

namespace OETimer {

int After(float seconds, const char* callback, GameObject* owner, int user) {
    return start(seconds, callback, owner, user, -1.0f, false);
}

int Every(float seconds, const char* callback, GameObject* owner, int user, float first) {
    return start(seconds, callback, owner, user, first, true);
}

void Cancel(int timer) {
    if (find(timer)) {
        bridge::execute(sim::cmd::CancelTimer{static_cast<std::uint32_t>(timer)});
    }
}

void CancelAll(GameObject* owner) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !bridge::valid_ptr(owner)) {
        return;
    }
    const sim::ObjectId object = bridge::as_object(*owner);
    if (object && s->world().timers().size(object) > 0) {
        bridge::execute(sim::cmd::CancelObjectTimers{object});
    }
}

bool IsActive(int timer) {
    return find(timer) != nullptr;
}

float Remaining(int timer) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !find(timer)) {
        return 0;
    }
    const auto ticks = s->world().timers().ticks_left(static_cast<std::uint32_t>(timer), s->tick_count());
    return static_cast<float>(ticks) * s->dt();
}

void SetPaused(int timer, bool paused) {
    if (const sim::Timer* t = find(timer); t && t->paused != paused) {
        bridge::execute(sim::cmd::SetTimerPaused{static_cast<std::uint32_t>(timer), paused});
    }
}

bool IsPaused(int timer) {
    const sim::Timer* t = find(timer);
    return t && t->paused;
}

} // namespace OETimer
} // namespace oe::legacy_api

namespace oe::script::detail {

void run_timer_callback(const sim::Simulation::TimerCall& call) {
    sim::Simulation* s = bridge_simulation();
    if (!s) {
        return;
    }
    if (call.deferred > 0) {
        static const sim::Simulation* said_for = nullptr;
        if (said_for != s) {
            said_for = s;
            script_output_for(call.script, ScriptMessage::Severity::Warning,
                          "OETimer: " + std::to_string(call.deferred) +
                              " timers more than one tick runs are due; they run in the next ticks");
        }
    }
    if (!script_loaded(call.script)) { // unloaded since it started the timer
        s->execute(sim::cmd::CancelTimer{call.timer});
        return;
    }
    const Value args[] = {game_object_ref(call.object), std::int64_t{call.timer}, std::int64_t{call.user}};
    // A failing call is in the script's messages already. A repeating timer whose calls fail
    // kMaxTimerFailures times in a row is cancelled, so it does not fill the messages for ever.
    constexpr int kMaxTimerFailures = 3;
    static const sim::Simulation* failures_for = nullptr;
    static std::unordered_map<std::uint32_t, int> failures;
    if (failures_for != s) {
        failures_for = s;
        failures.clear();
    }
    const sim::Timer* now = s->world().timers().find(call.timer);
    const bool repeating = now != nullptr && now->interval > 0; // advanced already
    const std::string_view name = call.callback;
    bool ok;
    if (const std::size_t at = name.rfind("::"); at != std::string_view::npos) {
        ok = bool(call_method(call.script, name.substr(0, at), name.substr(at + 2), args));
    } else {
        ok = bool(call_function(call.script, name, args));
    }
    if (ok || !repeating) {
        failures.erase(call.timer);
    } else if (++failures[call.timer] >= kMaxTimerFailures) {
        failures.erase(call.timer);
        s->execute(sim::cmd::CancelTimer{call.timer});
        script_output_for(call.script, ScriptMessage::Severity::Warning,
                      "OETimer: '" + std::string(name.substr(0, sim::kMaxTimerCallbackLength)) +
                          "' failed " + std::to_string(kMaxTimerFailures) +
                          " times in a row; the repeating timer is cancelled");
    }
}

} // namespace oe::script::detail

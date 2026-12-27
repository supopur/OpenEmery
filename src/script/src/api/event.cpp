// OpenEmery OEEvent namespace (api/openemery/event.json): an event bus for engine and
// custom script events (docs/modding/openemery-api.md, docs/sim.md "Events").
//
// The simulation keeps the subscriptions and event queue, and hands matched events out at
// the end of each tick (sim::Simulation::EventCall); run_event_callback makes the call.
// A callback is "Function" or "Object::Method" of the calling script, checked when
// subscribing: void F(GameObject* object, int subscription, int user).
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

constexpr std::size_t kMaxReported = 1024;

void report_once(std::string_view label, const char* what) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OEEvent: '";
    text += label.substr(0, sim::kMaxEventCallbackLength);
    text += "': ";
    text += what;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(Severity::Warning, std::move(text));
    }
}

const sim::ScriptEvent*& current_event_slot() {
    static const sim::ScriptEvent* current = nullptr;
    return current;
}

struct CurrentEventGuard {
    const sim::ScriptEvent* prev = nullptr;
    explicit CurrentEventGuard(const sim::ScriptEvent& ev) : prev(current_event_slot()) {
        current_event_slot() = &ev;
    }
    ~CurrentEventGuard() { current_event_slot() = prev; }
};

const sim::ScriptEvent& current_event() {
    static const sim::ScriptEvent kEmpty;
    return current_event_slot() ? *current_event_slot() : kEmpty;
}

sim::ObjectId resolve_object(const GameObject* o) {
    if (!o) {
        return {};
    }
    return bridge::valid_ptr(o) ? bridge::as_object(*o) : sim::ObjectId{};
}

} // namespace

namespace OEEvent {

int Subscribe(const char* event, const char* callback, GameObject* filter_object, const char* filter_tag) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    const std::string_view ev_name = event ? std::string_view(event) : std::string_view();
    const std::string_view cb_name = callback ? std::string_view(callback) : std::string_view();
    const std::string_view tag_name = filter_tag ? std::string_view(filter_tag) : std::string_view();
    sim::ObjectId obj;
    if (filter_object) {
        obj = resolve_object(filter_object);
        if (!obj || !s->world().exists(obj)) {
            report_once(ev_name, "the filter object is not an object");
            return 0;
        }
    }
    const std::uint32_t script = oe::script::detail::current_script();
    if (const char* problem = oe::script::detail::callback_problem(script, cb_name)) {
        report_once(cb_name, problem);
        return 0;
    }
    const sim::EventBus& bus = s->world().events();
    if (const sim::EventSubStatus status = bus.check(script, ev_name, cb_name, tag_name);
        status != sim::EventSubStatus::Ok) {
        report_once(ev_name, sim::event_sub_status_text(status));
        return 0;
    }
    const std::uint32_t id = bus.next_id();
    bridge::execute(
        sim::cmd::SubscribeEvent{script, std::string(ev_name), std::string(cb_name), obj, std::string(tag_name)});
    if (!bus.find(id)) {
        return 0;
    }
    return static_cast<int>(id);
}

void Unsubscribe(int subscription) {
    sim::Simulation* s = bridge::simulation();
    if (s && subscription > 0 && s->world().events().find(static_cast<std::uint32_t>(subscription))) {
        bridge::execute(sim::cmd::UnsubscribeEvent{static_cast<std::uint32_t>(subscription)});
    }
}

void Raise(const char* event, GameObject* object, int user, const char* text, int extra) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return;
    }
    const std::string_view ev_name = event ? std::string_view(event) : std::string_view();
    if (ev_name.empty() || ev_name.size() > sim::kMaxEventNameLength) {
        report_once(ev_name, sim::event_sub_status_text(sim::EventSubStatus::BadEvent));
        return;
    }
    const sim::ObjectId obj = resolve_object(object);
    const std::string_view msg = text ? std::string_view(text) : std::string_view();
    bridge::execute(sim::cmd::RaiseEvent{std::string(ev_name), obj, {}, user, extra, 0.0f,
                                         std::string(msg), 0.0f});
}

void RaiseLater(const char* event, float seconds, GameObject* object, int user, const char* text, int extra) {
    sim::Simulation* s = bridge::simulation();
    if (!s) {
        return;
    }
    const std::string_view ev_name = event ? std::string_view(event) : std::string_view();
    if (ev_name.empty() || ev_name.size() > sim::kMaxEventNameLength) {
        report_once(ev_name, sim::event_sub_status_text(sim::EventSubStatus::BadEvent));
        return;
    }
    if (seconds < 0.0f || seconds > sim::kMaxTimerSeconds) {
        report_once(ev_name, "bad event delay");
        return;
    }
    const sim::ObjectId obj = resolve_object(object);
    const std::string_view msg = text ? std::string_view(text) : std::string_view();
    bridge::execute(sim::cmd::RaiseEvent{std::string(ev_name), obj, {}, user, extra, 0.0f,
                                         std::string(msg), seconds > 0.0f ? seconds : s->dt()});
}

GameObject* GetObject() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = current_event().object;
    return bridge::borrow_game_object(s && id && s->world().exists(id) ? id : sim::kNoObject);
}

GameObject* GetOther() {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = current_event().other;
    return bridge::borrow_game_object(s && id && s->world().exists(id) ? id : sim::kNoObject);
}

int GetInt() {
    return current_event().user;
}

int GetInt2() {
    return current_event().extra;
}

float GetFloat() {
    return current_event().value;
}

const char* GetText() {
    return current_event().text.c_str();
}

Vector GetPoint() {
    return bridge::vec_to_legacy(current_event().point);
}

Vector GetDirection() {
    return bridge::vec_to_legacy(current_event().direction);
}

} // namespace OEEvent
} // namespace oe::legacy_api

namespace oe::script::detail {

void run_event_callback(const sim::Simulation::EventCall& call) {
    sim::Simulation* s = bridge_simulation();
    if (!s) {
        return;
    }
    if (call.deferred > 0) {
        static const sim::Simulation* overflow_for = nullptr;
        if (overflow_for != s) {
            overflow_for = s;
            script_output_for(call.script, ScriptMessage::Severity::Warning,
                              "OEEvent: " + std::to_string(call.deferred) +
                                  " events deferred to the next tick (limit " +
                                  std::to_string(sim::kMaxEventsPerTick) + " per tick)");
        }
    }
    if (call.depth_limit_hit) {
        static const sim::Simulation* depth_for = nullptr;
        if (depth_for != s) {
            depth_for = s;
            script_output_for(call.script, ScriptMessage::Severity::Warning,
                              "OEEvent: handler event depth limit (" +
                                  std::to_string(sim::kMaxEventDepth) + ") reached; event dropped");
        }
    }
    if (call.subscription == 0) {
        return;
    }
    if (!script_loaded(call.script)) {
        s->execute(sim::cmd::UnsubscribeEvent{call.subscription});
        return;
    }

    constexpr int kMaxEventFailures = 3;
    static const sim::Simulation* failures_for = nullptr;
    static std::unordered_map<std::uint32_t, int> failures;
    if (failures_for != s) {
        failures_for = s;
        failures.clear();
    }

    const Value args[] = {game_object_ref(call.event.object), std::int64_t{call.subscription},
                          std::int64_t{call.event.user}};
    const std::string_view name = call.callback;
    bool ok = false;
    {
        const oe::legacy_api::CurrentEventGuard guard(call.event);
        // A click's handlers run as the player who clicked.
        const sim::PlayerId before = s->script_player();
        if (call.event.player != sim::kNoPlayer) {
            s->set_script_player(call.event.player);
        }
        if (const std::size_t at = name.rfind("::"); at != std::string_view::npos) {
            ok = bool(call_method(call.script, name.substr(0, at), name.substr(at + 2), args));
        } else {
            ok = bool(call_function(call.script, name, args));
        }
        s->set_script_player(before);
    }
    if (ok) {
        failures.erase(call.subscription);
    } else if (++failures[call.subscription] >= kMaxEventFailures) {
        failures.erase(call.subscription);
        s->execute(sim::cmd::UnsubscribeEvent{call.subscription});
        script_output_for(call.script, ScriptMessage::Severity::Warning,
                          "OEEvent: '" + std::string(name.substr(0, sim::kMaxEventCallbackLength)) +
                              "' failed " + std::to_string(kMaxEventFailures) +
                              " times in a row; subscription removed");
    }
}

} // namespace oe::script::detail

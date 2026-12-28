// OpenEmery OEAction namespace (api/openemery/action.json): a mod's own actions and the names of
// a unit's queue (docs/modding/openemery-api.md, docs/sim.md "Actions of mods").
//
// The simulation runs the action and says at the end of a tick that it started, finished or was
// cancelled (sim::Simulation::CustomActionCall); run_custom_action_callback makes the call. A
// callback is "Function" or "Object::Method" of the calling script:
// void F(GameObject* unit, int state, int user).
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

constexpr std::size_t kKeptStrings = 64;
constexpr std::size_t kMaxReported = 1024;

const char* keep(std::string_view text) {
    static std::array<std::string, kKeptStrings> kept;
    static std::size_t next = 0;
    std::string& slot = kept[next++ % kKeptStrings];
    slot.assign(text);
    return slot.c_str();
}

void report_once(std::string_view what, const char* why) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OEAction: '";
    text += what.substr(0, sim::kMaxCustomActionCallback);
    text += "': ";
    text += why;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(Severity::Warning, std::move(text));
    }
}

sim::ObjectId object_of(const Actor* actor) {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = s && actor && bridge::valid_ptr(actor) ? bridge::as_object(*actor) : sim::ObjectId{};
    return id && s->world().exists(id) ? id : sim::ObjectId{};
}

const sim::Action* current_of(const GameObject* unit) {
    const sim::ObjectId id = object_of(unit);
    return id ? bridge::simulation()->current_custom_action(id) : nullptr;
}

} // namespace

namespace OEAction {

bool Push(GameObject* unit, const char* name, Actor* target, float seconds, const char* animation, float reach,
          const char* callback, int user, ActionInsertMode insert) {
    const sim::ObjectId id = object_of(unit);
    if (!id || !name) {
        return false;
    }
    sim::ObjectId aim;
    if (target) {
        aim = object_of(target);
        if (!aim) {
            return false; // a target that is no object, or gone: not the same as none
        }
    }
    const std::string_view function = callback ? std::string_view(callback) : std::string_view();
    std::uint32_t script = 0;
    if (!function.empty()) {
        script = oe::script::detail::current_script();
        if (function.size() > sim::kMaxCustomActionCallback) {
            report_once(function, "the callback's name is too long");
            return false;
        }
        if (const char* problem = oe::script::detail::callback_problem(script, function)) {
            report_once(function, problem);
            return false;
        }
    }
    sim::cmd::PushCustomAction c;
    c.object = id;
    c.script = script;
    c.name = name;
    c.target = aim;
    c.seconds = seconds;
    c.animation = animation ? animation : "";
    c.reach = reach;
    c.callback = std::string(function);
    c.user = user;
    c.insert = bridge::insert_mode(insert);
    return bridge::try_execute(std::move(c));
}

bool Finish(GameObject* unit) {
    const sim::ObjectId id = object_of(unit);
    return current_of(unit) && bridge::try_execute(sim::cmd::FinishCustomAction{id});
}

const char* Current(GameObject* unit) {
    const sim::Action* a = current_of(unit);
    return a ? keep(a->custom->name) : "";
}

float GetProgress(GameObject* unit) {
    const sim::Action* a = current_of(unit);
    if (!a) {
        return -1.0f;
    }
    const float seconds = a->custom->seconds;
    return seconds > 0 ? std::clamp(1.0f - a->value / seconds, 0.0f, 1.0f) : 0.0f;
}

GameObject* GetTarget(GameObject* unit) {
    const sim::Action* a = current_of(unit);
    const sim::ObjectId target = a ? a->other : sim::ObjectId{};
    return target && bridge::simulation()->world().exists(target) ? bridge::borrow_game_object(target) : nullptr;
}

int Count(GameObject* unit) {
    return object_of(unit) ? unit->GetNumActions() : 0;
}

const char* NameAt(GameObject* unit, int index) {
    const sim::ObjectId id = object_of(unit);
    if (!id || index < 0) {
        return "";
    }
    const int count = unit->GetNumActions();
    const sim::Mover* m = bridge::simulation()->world().mover(id);
    const int queued = m ? static_cast<int>(m->actions.size()) : 0;
    if (index >= count) {
        return "";
    }
    // GetNumActions counts a jump pad being inflated, which stands before the queue.
    if (index < count - queued) {
        return "EActionJumppadBlowup";
    }
    const sim::Action& a = m->actions[static_cast<std::size_t>(index - (count - queued))];
    return keep(a.custom ? std::string_view(a.custom->name) : sim::action_class_name(a));
}

} // namespace OEAction
} // namespace oe::legacy_api

namespace oe::script::detail {

void run_custom_action_callback(const sim::Simulation::CustomActionCall& call) {
    const sim::CustomAction& c = *call.action;
    if (c.callback.empty() || !script_loaded(c.script)) {
        return;
    }
    const Value args[] = {game_object_ref(call.unit), std::int64_t{static_cast<int>(call.event)},
                          std::int64_t{c.user}};
    const std::string_view name = c.callback;
    // A failing call is in the script's messages already.
    if (const std::size_t at = name.rfind("::"); at != std::string_view::npos) {
        (void)call_method(c.script, name.substr(0, at), name.substr(at + 2), args);
    } else {
        (void)call_function(c.script, name, args);
    }
}

} // namespace oe::script::detail

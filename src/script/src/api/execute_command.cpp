// Running command scripts from scripts: Game::ExecuteCommand (at once, with an optional child id) and
// GameObject::PushActionExecuteCommand (queued as an action on the unit).
// docs/legacy/scripts.md, "Commands that run other commands".
#include "api/bridge.hpp"
#include "host_hooks.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <cstdint>
#include <utility>

namespace oe::legacy_api {

namespace {
thread_local sim::ObjectId queued_caller;
struct CallerScope {
    explicit CallerScope(sim::ObjectId id) : previous(std::exchange(queued_caller, id)) {}
    ~CallerScope() { queued_caller = previous; }
    sim::ObjectId previous;
};
} // namespace

sim::ObjectId bridge::action_caller() {
    return queued_caller;
}

namespace {

bool truthy(const Result<script::Value>& v) {
    if (!v) {
        return false;
    }
    if (const bool* b = std::get_if<bool>(&*v)) {
        return *b;
    }
    if (const std::int64_t* i = std::get_if<std::int64_t>(&*v)) {
        return *i != 0;
    }
    return true;
}

sim::cmd::MapTarget map_target(const Actor& actor) {
    if (const auto area = bridge::as_area(actor)) {
        return {sim::cmd::MapTarget::Kind::Area, static_cast<std::uint32_t>(*area)};
    }
    if (const auto spawn = bridge::as_spawn(actor)) {
        return {sim::cmd::MapTarget::Kind::Spawn, static_cast<std::uint32_t>(*spawn)};
    }
    return {};
}

script::ObjectRef target_ref(sim::ObjectId target, sim::FireId fire, sim::cmd::MapTarget map) {
    if (target) {
        return script::game_object_ref(target);
    }
    if (fire) {
        return script::ObjectRef{"FireObject", bridge::borrow_fire_object(fire)};
    }
    if (map.kind != sim::cmd::MapTarget::Kind::None) {
        const auto kind = map.kind == sim::cmd::MapTarget::Kind::Area ? bridge::kArea : bridge::kSpawn;
        return script::ObjectRef{"Actor", bridge::borrow_actor(kind, map.index + 1)};
    }
    return script::game_object_ref(sim::kNoObject);
}

} // namespace

namespace Game {

bool ExecuteCommand(const char* command, GameObject* caller) {
    return ExecuteCommand(command, caller, nullptr);
}

bool ExecuteCommand(const char* command, GameObject* caller, Actor* target) {
    return ExecuteCommand(command, caller, target, 0);
}

bool ExecuteCommand(const char* command, GameObject* caller, Actor* target, int child_id) {
    if (!bridge::simulation() || !command || *command == '\0' || !bridge::valid_ptr(caller)) {
        return false;
    }
    const sim::ObjectId caller_id = bridge::as_object(*caller);
    if (!caller_id) {
        return false;
    }
    const script::CommandInfo* c = script::detail::find_command(command);
    if (!c) {
        return false; // unknown command names are silent no-ops
    }
    sim::ObjectId tid;
    sim::FireId fid;
    sim::cmd::MapTarget map;
    if (bridge::valid_ptr(target)) {
        tid = bridge::as_object(*target);
        if (!tid) {
            fid = bridge::as_fire(*target);
            map = map_target(*target);
        }
    }
    // **likely**: Game::ExecuteCommand skips CheckPossible and CheckTarget and runs PushActions.
    if ((c->fast.present_mask & script::CommandFastMethods::kPushActions) != 0) {
        if (c->fast.push_actions == script::TrivialMethodResult::ReturnVoid) {
            return true;
        }
        const script::Value args[] = {script::game_object_ref(caller_id), target_ref(tid, fid, map),
                                      std::int64_t{child_id}};
        const auto res = script::detail::call_method(c->script, c->name, "PushActions", args);
        return static_cast<bool>(res);
    }
    return true;
}

} // namespace Game

void GameObject::PushActionExecuteCommand(ActionInsertMode mode, const char* command, Actor* target, int child_id,
                                          bool check_target) {
    if (!bridge::simulation() || !command || *command == '\0') {
        return;
    }
    const sim::ObjectId caller_id = bridge::as_object(*this);
    if (!caller_id) {
        return;
    }
    sim::cmd::ExecuteCommand cmd;
    cmd.object = caller_id;
    cmd.command = command;
    if (bridge::valid_ptr(target)) {
        cmd.target = bridge::as_object(*target);
        if (!cmd.target) {
            cmd.fire = bridge::as_fire(*target);
            cmd.map_target = map_target(*target);
        }
    }
    cmd.child_id = child_id;
    cmd.check_target = check_target;
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

void GameObject::PushActionExecuteCommand(ActionInsertMode mode, const char* command, Vector& target_pos) {
    if (!bridge::simulation() || !command || *command == '\0') {
        return;
    }
    const sim::ObjectId caller_id = bridge::as_object(*this);
    if (!caller_id) {
        return;
    }
    sim::cmd::ExecuteCommand cmd;
    cmd.object = caller_id;
    cmd.command = command;
    cmd.target_pos = bridge::vec_from_legacy(target_pos);
    cmd.has_pos = true;
    cmd.child_id = 0;
    cmd.check_target = true;
    cmd.insert = bridge::insert_mode(mode);
    bridge::execute(std::move(cmd));
}

} // namespace oe::legacy_api

namespace oe::script::detail {

void execute_queued_command(const sim::Simulation::ScriptCommandCall& call) {
    const CommandInfo* c = find_command(call.command);
    if (!c) {
        return; // unknown command names are silent no-ops
    }
    const oe::legacy_api::CallerScope scope(call.caller);
    if (call.has_pos) {
        set_command_position(call.target_pos);
        // **likely**: a command queued at a position calls PushActionsWithPosition. It has no
        // target actor, so CheckTarget is not asked. Montana's station start depends on it: its
        // vehicles queue VcmdPoliceStart at their own position, and running PushActions instead
        // spawned the whole station again each time.
        if ((c->fast.present_mask & CommandFastMethods::kPushActionsWithPosition) != 0) {
            if (c->fast.push_actions_with_position == TrivialMethodResult::ReturnVoid) {
                return;
            }
            const Value pos_args[] = {game_object_ref(call.caller), double{call.target_pos.x},
                                      double{call.target_pos.y}, double{call.target_pos.z}};
            (void)call_method(c->script, c->name, "PushActionsWithPosition", pos_args);
            return;
        }
    }
    const bool need_check = call.check_target && (c->fast.present_mask & CommandFastMethods::kCheckTarget) != 0;
    const bool need_push = (c->fast.present_mask & CommandFastMethods::kPushActions) != 0 &&
                           c->fast.push_actions != TrivialMethodResult::ReturnVoid;
    if (need_check && c->fast.check_target == TrivialMethodResult::ReturnFalse) {
        return;
    }
    const bool invoke_check = need_check && c->fast.check_target != TrivialMethodResult::ReturnTrue;
    if (!invoke_check && !need_push) {
        return;
    }
    const Value args[] = {game_object_ref(call.caller),
                          oe::legacy_api::target_ref(call.target, call.fire, call.map_target),
                          std::int64_t{call.child_id}};
    if (invoke_check) {
        if (!oe::legacy_api::truthy(call_method(c->script, c->name, "CheckTarget", args))) {
            return;
        }
    }
    if (need_push) {
        (void)call_method(c->script, c->name, "PushActions", args);
    }
}

} // namespace oe::script::detail

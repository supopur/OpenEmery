#pragma once
// What the command dispatch (command bar, clicks) hands to legacy command scripts
// besides the call arguments: the clicked point and the priority key, which scripts
// read back with Game::GetCommandPos() and Input::PriorityKeyPressed(), and engine
// objects to pass as the Caller and Target of CheckTarget and PushActions.

#include "oe/core/math.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <optional>

namespace oe::script {

// The world point of the click being handled (Game::GetCommandPos).
void set_command_position(Vec3 position);
// Whether the priority key is held for the click being handled (Input::PriorityKeyPressed).
void set_priority_key(bool pressed);
// The unit whose player's order is running (none: no order). Its own moves then keep a running
// Shoot, Extinguish or Cool going (cmd::MoveTo::keep_action; docs/sim.md "Move keeps the action").
void set_order_unit(sim::ObjectId unit);
// Immediate order or hover context. Clear after answering to resume per-player held input.
void set_order_input(std::optional<std::uint8_t> bits);
// Whether the Shift/Ctrl keys are held now (Input::LShiftPressed/RShiftPressed/LCtrlPressed/RCtrlPressed).
// Any thread may set them.
void set_left_shift(bool pressed);
void set_right_shift(bool pressed);
void set_left_ctrl(bool pressed);
void set_right_ctrl(bool pressed);

// A GameObject* for a world object, to pass to call_method. It stays valid for the
// next 1024 arguments handed out this way, independently of script list lookups.
ObjectRef game_object_ref(sim::ObjectId id);
// The Target a command gets for a click on bare ground: invalid (IsValid false, GetID 0), and of
// type ACTOR_FLOOR, as scripts test it (BFERF's VCmdAlarm and station buttons:
// `Target->GetType()==ACTOR_FLOOR||Target->GetType()==ACTOR_STREET`). The point is
// Game::GetCommandPos.
ObjectRef ground_ref();

} // namespace oe::script

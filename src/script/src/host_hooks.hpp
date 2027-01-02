#pragma once
#include <vector>
#include <cstddef>
// Internal: what the hand-written legacy API implementations (src/api/) need from the
// host. Free of CINT.

#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace oe::script::detail {

// Mark list snapshots still held in loaded scripts' scalar globals.
void mark_global_lists(std::span<std::uint32_t> generations);

// script::voice_file in the host's files; empty without a host.
std::string voice_file(std::string_view rest);

// Unbound tools have their own presentation state for the lifetime of the host.
sim::ScriptPresentation* presentation();

// Called by the constructors and destructors of CommandScript, MissionScript and
// EditorScript: the base part of a script object (`object Name : Base`) comes and goes.
void script_object_constructed(void* base_object, const char* base, const char* class_name,
                               const char* object_name);
void script_object_destroyed(void* base_object);

// Settings of the command script whose CommandScript part is at `base_object`; null for
// a CommandScript that is no script's object (a neutral return value).
CommandSettings* command_settings(const void* base_object);
// The command script with this name (exact spelling first, then ignoring ASCII case).
const CommandInfo* find_command(std::string_view name);
// Calling methods on command scripts from the legacy API (Game::ExecuteCommand,
// GameObject::PushActionExecuteCommand).
bool has_method(ScriptId id, std::string_view object, std::string_view method);
Result<Value> call_method(ScriptId id, std::string_view object, std::string_view method,
                          std::span<const Value> args);
// Timers (api/timer.cpp). The script being loaded or called, 0 for none.
ScriptId current_script();
bool script_loaded(ScriptId id);
// The folder (or pack) name of the mod whose layer the script's file came from; empty if it is no
// file of the mounted folders.
std::string script_mod(ScriptId id);
// Why `callback` ("Function" or "Object::Method" of the script) cannot be a timer's callback,
// null if it can: it must be there and take (GameObject*, int, int).
const char* callback_problem(ScriptId id, std::string_view callback);
// The same for a hook, which takes (GameObject*, GameObject*).
const char* hook_callback_problem(ScriptId id, std::string_view callback);
// The time limit of one call (0: none) from now on; returns the old one.
std::uint32_t set_call_time_limit(std::uint32_t ms);
Result<Value> call_function(ScriptId id, std::string_view name, std::span<const Value> args);
// Calls the callback of a timer that is due.
void run_timer_callback(const sim::Simulation::TimerCall& call);
// Tells a mod's own action's callback that it started, finished or was cancelled.
void run_custom_action_callback(const sim::Simulation::CustomActionCall& call);
// Asks one hook (api/oe_hook.cpp).
sim::HookAnswer run_hook_callback(const sim::HookCall& call);
// Calls the callback of a matched event subscription.
void run_event_callback(const sim::Simulation::EventCall& call);
// Calls the callback of the MissionScript objects a mission call asks for (OnTimer,
// OnTrigger, OnPreAction...). 1: skip the action (PreAction) or veto the blast (Explode).
int run_mission_call(const sim::MissionCall& call);
// The mission callback running directly in the current script call, not its caller's.
const sim::MissionCall* current_mission_call();
// The mission script's OnCheckCommand / OnPreCommand / OnPostCommand. False if one
// answered false (only OnCheckCommand is asked to decide anything).
bool run_mission_command_hook(const char* method, std::string_view command, sim::ObjectId caller,
                              sim::ObjectId target);
// Active (script id, object name) pairs for loaded MissionScript objects.
std::vector<std::pair<ScriptId, std::string>> mission_objects();
// A file of the game or a mod.
std::optional<oe::Bytes> read_game_file(std::string_view path);
// A click in a mod's own dialog: calls the mission's OnClickedElement (api/game_dialog.cpp).
// False if the widget is no such dialog.
bool run_dialog_click(const sim::WidgetInput& input);
// Forgets the loaded dialogs (a new simulation).
void reset_dialogs();
// Calls the callback of a clicked interface element (api/ui.cpp).
void run_ui_callback(const sim::WidgetInput& input);
// A method of a callout type (api/callout.cpp). False only if OnSetup refused.
bool run_callout_method(const sim::Simulation::CalloutCall& call);
// Why the script cannot register a callout of that object, or null.
const char* callout_problem(ScriptId id, std::string_view object);
bool script_has_method(ScriptId id, std::string_view object, std::string_view method);
// Runs a queued sim::cmd::ExecuteCommand action when reached (api/execute_command.cpp).
void execute_queued_command(const sim::Simulation::ScriptCommandCall& call);
// Game::SetCurrentCommand / IsCurrentCommand.
const std::string& current_command();
void set_current_command(std::string_view name);

// Output of System::Print/Log/Error/LogFile, attributed to the running script.
void script_output(ScriptMessage::Severity severity, std::string text);
// The same, attributed to the script `id` (no script is running at a tick's start).
void script_output_for(ScriptId id, ScriptMessage::Severity severity, std::string text);

// Whether OEData notes the first read of a key that is not there (Options::log_missing_data_keys).
bool log_missing_data_keys();

// Game::GetGameString lookup through the host's owner (nullopt if unset or missing).
std::optional<std::string> game_string(std::string_view key);
// Total writable bytes including the terminator for a legacy string output.
std::size_t output_buffer_size(const char* buffer, std::size_t count);

// Seconds of one pass through a sound file, from its header (Audio::IsPlaying); 0 if there is
// no such file or it is no sound. Cached.
float sound_length(std::string_view path);
// Both queries use the same prototype tree. Preserve the authored spelling of the model path.
struct PrototypeNames {
    std::string name;
    std::string model;
};
const PrototypeNames& prototype_names(std::string_view path);

bool request_map(std::string_view path);
// Active simulation bound to the host (nullable). Implemented in api/bridge.cpp.
void set_bridge_simulation(sim::Simulation* sim, bool keep_dialogs = false);
sim::Simulation* bridge_simulation();

} // namespace oe::script::detail

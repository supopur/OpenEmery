#pragma once
// How the engine uses command scripts for the player's units: which buttons the
// command bar shows, which command a right click runs, and running a command on a
// target (docs/legacy/scripts.md, "Command scripts"). Every function calls into the
// scripts, so it runs where the scripts run: on the simulation thread, with the host
// attached to `sim` (LegacyScriptHost::set_simulation).

#include "oe/core/math.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/interface_state.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace oe::sim {
class Simulation;
}

namespace oe::script {

// Legacy API values (api/legacy/em4-enum-values.json) the dispatch reads.
inline constexpr std::uint32_t kActorFloor = 1;                // ACTOR_FLOOR
inline constexpr std::uint32_t kActorObject = 2;               // ACTOR_OBJECT
inline constexpr std::uint32_t kActorHouse = 4;                // ACTOR_HOUSE
inline constexpr std::uint32_t kActorVehicle = 8;              // ACTOR_VEHICLE
inline constexpr std::uint32_t kActorOpenHouse = 8192;         // ACTOR_OPEN_HOUSE
inline constexpr std::uint32_t kActorPerson = 16;              // ACTOR_PERSON
inline constexpr std::uint32_t kRestrictSelfExecute = 1u << 31; // RESTRICT_SELFEXECUTE
inline constexpr std::int32_t kGroupEquipment = 100;            // CGROUP_GETEQUIPMENT

using sim::CommandButton; // one button of the command bar

// A mission can restrict the destination chosen in the vehicle browser.
bool check_send_to_target(Vec3 destination);

// Show commands shared by all selected units, in the first unit's order. Sort by
// signed group number, preserving assignment order within a group. Groups 0 and
// 100 show individual commands. Other groups show the first enabled member passing
// CheckGroupVisibility, falling back to the leader. CheckPossible can grey the
// chosen button. Commands without a script (flags) never show.
std::vector<CommandButton> command_bar(LegacyScriptHost& host, sim::Simulation& sim,
                                       std::span<const sim::ObjectId> units);

// The command bar as a player should see it, where `shown` is the bar this player was sent
// last: when the new bar differs from it, the bar is evaluated once more and that one is
// returned. The original evaluates the bar every frame, so a state that lasts for one
// evaluation is never seen there; here a bar stays until the next request (0.3 s). KH's
// equipment tabs (FOXEG1..3, FOXEquip.script) hide their own button for exactly one
// evaluation after they are pressed: shown, that moved every later button one cell to the
// left and back (docs/legacy/scripts.md "As OpenEmery runs them").
std::vector<CommandButton> settled_command_bar(LegacyScriptHost& host, sim::Simulation& sim,
                                               std::span<const sim::ObjectId> units,
                                               std::span<const CommandButton> shown);

// What a command says about a target under the cursor.
struct TargetCheck {
    bool valid = false;
    std::string cursor;     // SetCursor, else the name in lower case (UI/Game/Icons/Cursor/<cursor>.dds)
    std::string label;      // the status line's text key: SetCommandName, else the name (Lang/*/command.xml)
    std::int32_t priority = 0;
    bool highlight = true;  // SetHighlightingEnabled
};

// CheckTarget alone (hover). `target` kNoObject: the ground at `position` (scripts get
// a non-null but invalid Target and read the point with Game::GetCommandPos). The target
// types (SetValidTargets) filter first, the unit itself included: it passes a self-executing
// command (RESTRICT_SELFEXECUTE), and any other only when the command declares no target
// types or the unit's own type among them (docs/legacy/scripts.md "Pressing a button").
TargetCheck check_target(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                         sim::ObjectId unit, sim::ObjectId target, Vec3 position, int child = 0);

// The target highlight (D-131): the objects `command` could be used on by any of `units`, among
// the `max_candidates` objects nearest `centre` within `radius` (on the ground; hidden objects and
// the units themselves left out), nearest first. A candidate is valid when check_target() accepts
// it for some unit and the command keeps highlighting on (SetHighlightingEnabled). Costs one
// CheckTarget call per candidate and unit at most; candidates of a type the command does not
// take (SetValidTargets) and units without the command cost no script call.
std::vector<sim::ObjectId> valid_targets(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                                         std::span<const sim::ObjectId> units, Vec3 centre, float radius,
                                         std::size_t max_candidates);

// What happened when a command ran for one unit.
struct CommandRun {
    bool ran = false;          // CheckTarget accepted and PushActions was called
    bool keep_current = false; // SetKeepAsCurrentCommand(true)
    bool deselect = true;      // the unit is deselected afterwards (SetDeselectCaller(false) keeps it)
    // Why it did not run (for messages): "no such command", "disabled", "not a valid
    // target type", "CheckTarget said no"; empty when it ran.
    std::string_view refused;
    // press_command only: it did not take the unit itself, and it is no self-executing command,
    // so it is picked and waits for the player's target click (not an error).
    bool waits = false;
    bool denied = false; // an "Order" hook dropped it
};

// CheckTarget, then at once PushActions with the same arguments (scripts keep results
// of CheckTarget in members for PushActions: nothing may call the command in between).
// The unit must have the command, enabled. This is a player's order (the server's only path):
// while PushActions runs, the unit's own moves keep a running Shoot, Extinguish or Cool going
// (set_order_unit; docs/sim.md "Move keeps the action").
CommandRun run_command(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                       sim::ObjectId unit, sim::ObjectId target, Vec3 position, int child = 0);

// The player pressed the command's button, for one selected unit: the original first offers the
// unit itself as the target (likely, from what the scripts declare: docs/legacy/scripts.md
// "Pressing a button"). run_command(unit, unit) at the unit's position: when the target types
// and CheckTarget take the unit, the command runs at once (BFERF's VCmdAlarm and VCmdStartInit,
// KH's GetFirehose, the base game's BasketUp, UnloadPerson, RemoveFirehose). Otherwise a
// self-executing command (RESTRICT_SELFEXECUTE) does nothing, and any other `waits`: it stays
// picked for a click on a target (MoveTo, Heal, Extinguish refuse their own unit).
CommandRun press_command(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                         sim::ObjectId unit);

// One choice for the whole selection. Self-click activation picks a command
// for a later target. A double-click uses the first double-clickable command.
struct CommandChoice {
    sim::ObjectId target{};
    std::string command;
    TargetCheck check;
    bool activate = false;
    bool left_click = false;
};
CommandChoice choose_command(LegacyScriptHost& host, sim::Simulation& sim,
                             std::span<const sim::ObjectId> units, sim::ObjectId target, Vec3 position,
                             bool double_click = false, std::string_view picked = {});

// The default right-click command for one unit.
std::string default_command(LegacyScriptHost& host, sim::Simulation& sim, sim::ObjectId unit,
                            sim::ObjectId target, Vec3 position);

// Where a click on map objects goes (scenery: houses, bushes, hydrants, which count as the
// ground where no command takes them). `candidates` are the map objects the pointer's ray
// meets, nearest first: a bush whose leaves hang over a hydrant comes before the hydrant. The
// click goes to the first candidate that `command` (empty: the unit's default action on that
// object) takes, where the unit's own way of moving (usually MoveTo or FlyTo) does not
// count, since moving to a map object is moving to the ground there. A missing or hidden object
// takes nothing. `target` kNoObject (and no command): none takes it, the click is the ground.
using SceneryClick = CommandChoice;
CommandChoice scenery_click(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                            std::span<const sim::ObjectId> units, std::span<const sim::ObjectId> candidates,
                            Vec3 position, int door = 0);
inline CommandChoice scenery_click(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                                   sim::ObjectId unit, std::span<const sim::ObjectId> candidates, Vec3 position) {
    return scenery_click(host, sim, command, std::span{&unit, 1}, candidates, position);
}

} // namespace oe::script

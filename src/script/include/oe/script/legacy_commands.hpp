#pragma once
// Command scripts as the engine sees them: every `object Name : CommandScript` that a
// loaded script declares, found by name without ASCII case (the original's rule, see
// docs/legacy/scripts.md), with the settings its CommandScript::Set… calls gave it.
// The command bar, targeting and default actions read these (scripts.md, "Command
// scripts"). Free of CINT.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace oe::script {

using ScriptId = std::uint32_t;

// What a command says about itself. Values are the legacy API's, as Em4.exe defines
// them (api/legacy/em4-enum-values.json): masks of ACTOR_*, RESTRICT_*, RESTRICT2_*,
// CPE_*, EQUIP_* and OF_* bits; CGROUP_* and CFN_* numbers. A setting that no call set
// is empty: the original's defaults are mostly unknown. Scripts also change settings
// inside CheckPossible, CheckTarget and PushActions (priority, icon, cursor), so read
// them right after each call into the command.
struct CommandSettings {
    std::optional<std::string> icon;          // SetIcon
    std::optional<std::string> cursor;        // SetCursor
    std::optional<std::string> bitmap_name;   // SetBitmapName
    std::optional<std::string> action_cursor; // SetActionCursor
    std::optional<std::string> command_name;  // SetCommandName
    std::optional<bool> infotext_visible;     // SetInfotextVisible
    std::optional<std::uint32_t> valid_targets;      // SetValidTargets: ACTOR_* the target may be
    std::optional<std::uint32_t> restrictions;       // SetRestrictions, Add/RemoveRestriction: RESTRICT_*
    std::optional<std::uint32_t> restrictions2;      // SetRestrictions2, Add/RemoveRestriction2: RESTRICT2_*
    std::optional<std::uint32_t> possible_callers;   // SetPossibleCallers: ACTOR_* the caller may be
    std::optional<std::uint32_t> possible_equipment; // SetPossibleEquipment: EQUIP_*
    std::optional<std::uint32_t> possible_exists;    // SetPossibleExists: CPE_*
    std::optional<std::uint32_t> needs_car_with_flag_set; // SetNeedsCarWithFlagSet: OF_HAS_*
    std::optional<std::int32_t> needs_connected_hose;     // SetNeedsConnectedHose: CFN_*
    std::optional<std::int32_t> group_id;                 // SetGroupID: CGROUP_* or a mod's number
    std::optional<bool> group_leader;                     // SetGroupLeader
    std::optional<std::int32_t> priority;                 // SetPriority
    std::optional<bool> double_clickable;                 // SetDoubleClickable
    std::optional<bool> self_click_activation;            // SetSelfClickActivation
    std::optional<bool> activation_by_left_click;         // SetActivationByLeftClick
    std::optional<bool> keep_as_current_command;          // SetKeepAsCurrentCommand
    std::optional<bool> deselect_caller;                  // SetDeselectCaller
    std::optional<bool> highlighting_enabled;             // SetHighlightingEnabled

    bool operator==(const CommandSettings&) const = default;
};

struct CommandInfo {
    std::string name;   // as the script declares the object ("VcmdAlarm")
    ScriptId script = 0;
    CommandSettings settings;
};

// ASCII case-insensitive equality, the rule for command names.
bool same_command_name(std::string_view a, std::string_view b);

} // namespace oe::script

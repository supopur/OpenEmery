// Commands: the settings a command script gives itself (CommandScript::Set…), the
// commands an object has (GameObject::AssignCommand and friends) and the player's
// current command. Command names ignore ASCII case everywhere, and a name that no
// script declares is harmless: objects may carry it as a flag, everything else
// ignores it (docs/legacy/scripts.md, "Commands that run other commands").
#include "api/bridge.hpp"
#include "host_hooks.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace oe::legacy_api {

namespace {

script::CommandSettings* settings_of(const CommandScript* c) { return script::detail::command_settings(c); }

template <class T, class V>
void set(CommandScript* c, std::optional<T> script::CommandSettings::*field, V value)
{
    if (script::CommandSettings* s = settings_of(c)) s->*field = static_cast<T>(value);
}

// Sets or clears bits of a mask setting (Add/RemoveRestriction).
void change_bits(CommandScript* c, std::optional<std::uint32_t> script::CommandSettings::*field, std::uint32_t bits,
                 bool on)
{
    script::CommandSettings* s = settings_of(c);
    if (s == nullptr) return;
    const std::uint32_t old = (s->*field).value_or(0);
    s->*field = on ? old | bits : old & ~bits;
}

int mask_of(const CommandScript* c, std::optional<std::uint32_t> script::CommandSettings::*field)
{
    const script::CommandSettings* s = settings_of(c);
    return s != nullptr ? static_cast<int>((s->*field).value_or(0)) : 0;
}

std::string text(const char* s) { return s != nullptr ? std::string(s) : std::string(); }

// The name to give an object: the spelling of the script that declares the command,
// otherwise the name as written (a flag).
std::string stored_name(const char* name)
{
    if (name == nullptr || *name == 0) return {};
    if (const script::CommandInfo* c = script::detail::find_command(name)) return c->name;
    return name;
}

const sim::ObjectCommand* object_command(const GameObject& o, const char* name)
{
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(o);
    if (s == nullptr || !id || name == nullptr) return nullptr;
    return s->world().find_command(s->world().slot(id), name);
}

} // namespace

// ------------------------------------------------------------------ CommandScript settings

void CommandScript::SetIcon(const char* name) { set(this, &script::CommandSettings::icon, text(name)); }
void CommandScript::SetCursor(const char* name) { set(this, &script::CommandSettings::cursor, text(name)); }
void CommandScript::SetBitmapName(const char* name)
{
    set(this, &script::CommandSettings::bitmap_name, text(name));
}
void CommandScript::SetActionCursor(const char* name)
{
    set(this, &script::CommandSettings::action_cursor, text(name));
}
void CommandScript::SetCommandName(const char* name)
{
    set(this, &script::CommandSettings::command_name, text(name));
}
void CommandScript::SetInfotextVisible(bool v) { set(this, &script::CommandSettings::infotext_visible, v); }
void CommandScript::SetValidTargets(int mask) { set(this, &script::CommandSettings::valid_targets, mask); }
void CommandScript::SetDoubleClickable(bool v) { set(this, &script::CommandSettings::double_clickable, v); }
void CommandScript::SetActivationByLeftClick(bool v)
{
    set(this, &script::CommandSettings::activation_by_left_click, v);
}
void CommandScript::SetGroupID(int id) { set(this, &script::CommandSettings::group_id, id); }
void CommandScript::SetGroupLeader(bool v) { set(this, &script::CommandSettings::group_leader, v); }

void CommandScript::SetRestrictions(int mask) { set(this, &script::CommandSettings::restrictions, mask); }
void CommandScript::AddRestriction(CommandRestriction r)
{
    change_bits(this, &script::CommandSettings::restrictions, static_cast<std::uint32_t>(r), true);
}
void CommandScript::RemoveRestriction(CommandRestriction r)
{
    change_bits(this, &script::CommandSettings::restrictions, static_cast<std::uint32_t>(r), false);
}
int CommandScript::GetRestrictions() const { return mask_of(this, &script::CommandSettings::restrictions); }

void CommandScript::SetRestrictions2(int mask) { set(this, &script::CommandSettings::restrictions2, mask); }
void CommandScript::AddRestriction2(CommandRestriction2 r)
{
    change_bits(this, &script::CommandSettings::restrictions2, static_cast<std::uint32_t>(r), true);
}
void CommandScript::RemoveRestriction2(CommandRestriction2 r)
{
    change_bits(this, &script::CommandSettings::restrictions2, static_cast<std::uint32_t>(r), false);
}
int CommandScript::GetRestrictions2() const { return mask_of(this, &script::CommandSettings::restrictions2); }

void CommandScript::SetHighlightingEnabled(bool v)
{
    set(this, &script::CommandSettings::highlighting_enabled, v);
}
void CommandScript::SetKeepAsCurrentCommand(bool v)
{
    set(this, &script::CommandSettings::keep_as_current_command, v);
}
void CommandScript::SetDeselectCaller(bool v) { set(this, &script::CommandSettings::deselect_caller, v); }
void CommandScript::SetPossibleExists(int mask) { set(this, &script::CommandSettings::possible_exists, mask); }
void CommandScript::SetPossibleEquipment(int mask)
{
    set(this, &script::CommandSettings::possible_equipment, mask);
}
void CommandScript::SetPossibleCallers(int mask)
{
    set(this, &script::CommandSettings::possible_callers, mask);
}
void CommandScript::SetNeedsConnectedHose(CommandFirehoseNeed need)
{
    set(this, &script::CommandSettings::needs_connected_hose, need);
}
void CommandScript::SetNeedsCarWithFlagSet(int flags)
{
    set(this, &script::CommandSettings::needs_car_with_flag_set, flags);
}
void CommandScript::SetPriority(int priority) { set(this, &script::CommandSettings::priority, priority); }
void CommandScript::SetSelfClickActivation(bool v)
{
    set(this, &script::CommandSettings::self_click_activation, v);
}

// ------------------------------------------------------------------ commands of an object

bool GameObject::AssignCommand(const char* name)
{
    const sim::ObjectId id = bridge::as_object(*this);
    std::string n = stored_name(name);
    if (!id || n.empty()) return false;
    bridge::execute(sim::cmd::AssignCommand{id, std::move(n)});
    return true;
}

void GameObject::RemoveCommand(const char* name)
{
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && name != nullptr && *name != 0) bridge::execute(sim::cmd::RemoveCommand{id, name});
}

void GameObject::EnableCommand(const char* name, bool enable)
{
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && object_command(*this, name) != nullptr) {
        bridge::execute(sim::cmd::EnableCommand{id, name, enable});
    }
}

void GameObject::DisableAllCommands()
{
    if (const sim::ObjectId id = bridge::as_object(*this)) bridge::execute(sim::cmd::DisableAllCommands{id});
}

bool GameObject::IsCommandEnabled(const char* name)
{
    const sim::ObjectCommand* c = object_command(*this, name);
    return c != nullptr && c->enabled;
}

bool GameObject::HasCommand(const char* name) { return object_command(*this, name) != nullptr; }

// ------------------------------------------------------------------ the player's current command

namespace ScriptInterface {

bool IsCurrentCommand(const char* name)
{
    const std::string& current = script::detail::current_command();
    return name != nullptr && !current.empty() && script::same_command_name(current, name);
}

void SetCurrentCommand(const char* name) { script::detail::set_current_command(name != nullptr ? name : ""); }

} // namespace ScriptInterface

} // namespace oe::legacy_api

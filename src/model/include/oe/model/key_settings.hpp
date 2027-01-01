#pragma once
// The player's own keys (Settings > Controls): up to two per action, laid over the key map of the
// game or mod. Only what differs from that map is kept, so a mod's other keys still apply.

#include "oe/model/controls.hpp"

#include <array>
#include <map>
#include <span>
#include <string_view>

namespace oe::model {

inline constexpr InputKey kNoKey = InputKey::Count;
using KeySlots = std::array<InputKey, 2>; // primary, secondary; kNoKey: empty
using KeyChoices = std::map<Control, KeySlots>;

// An action the player can give keys to, in the order the settings show them.
struct KeyAction {
    Control control;
    const char* id; // in the preferences file
    const char* label;
    const char* group;
};
std::span<const KeyAction> key_actions();
const KeyAction* find_key_action(Control control);
const KeyAction* find_key_action(std::string_view id);

// Names for the preferences file, "W" or "LCtrl". Unknown: empty, kNoKey.
std::string_view key_name(InputKey key);
InputKey key_by_name(std::string_view name);
// Escape is always the menu, and the system keeps Cmd. Ctrl and Shift count by their side.
bool key_can_be_chosen(InputKey key);

// The map of the game or mod with the keys of the engine's own actions.
ControlMap with_engine_keys(ControlMap map);
// That map with the player's choices, which win.
ControlMap with_key_choices(ControlMap map, const KeyChoices& choices);
// The keys an action has now.
KeySlots keys_of(const ControlMap& map, const KeyChoices& choices, Control control);
// Gives an action a key (kNoKey: clears the slot). Returns the action that lost it, or None.
Control choose_key(KeyChoices& choices, const ControlMap& map, Control control, std::size_t slot, InputKey key);

} // namespace oe::model

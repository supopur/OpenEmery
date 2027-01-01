#include "oe/model/key_settings.hpp"

#include "oe/model/key_binding.hpp"

#include <algorithm>

namespace oe::model {
namespace {
using C = Control;
using K = InputKey;

constexpr const char* kCamera = "Camera";
constexpr const char* kUnits = "Units";
constexpr const char* kGroups = "Unit groups";
constexpr const char* kGame = "Game";
constexpr const char* kPictures = "Photos and films";

constexpr KeyAction kActions[] = {
    {C::Up, "move_forward", "Move forward", kCamera},
    {C::Down, "move_back", "Move back", kCamera},
    {C::Left, "move_left", "Move left", kCamera},
    {C::Right, "move_right", "Move right", kCamera},
    {C::RotateLeft, "rotate_left", "Rotate left", kCamera},
    {C::RotateRight, "rotate_right", "Rotate right", kCamera},
    {C::ToggleRotate, "rotate_hold", "Rotate (hold)", kCamera},
    {C::TiltCamUp, "tilt_up", "Tilt up", kCamera},
    {C::TiltCamDown, "tilt_down", "Tilt down", kCamera},
    {C::ZoomIn, "zoom_in", "Zoom in", kCamera},
    {C::ZoomOut, "zoom_out", "Zoom out", kCamera},
    {C::CenterCamZ, "reset_tilt", "Reset tilt", kCamera},
    {C::Entry, "map_entrance", "Map entrance", kCamera},
    {C::JumpToSquad, "next_unit", "Next unit", kUnits},
    {C::JumpToIdleSquad, "next_idle_unit", "Next idle unit", kUnits},
    {C::SendHome, "send_home", "Send home", kUnits},
    {C::GroupOne, "group_1", "Group 1", kGroups},
    {C::GroupTwo, "group_2", "Group 2", kGroups},
    {C::GroupThree, "group_3", "Group 3", kGroups},
    {C::GroupFour, "group_4", "Group 4", kGroups},
    {C::GroupFive, "group_5", "Group 5", kGroups},
    {C::GroupSix, "group_6", "Group 6", kGroups},
    {C::OnKey7, "group_7", "Group 7", kGroups},
    {C::OnKey8, "group_8", "Group 8", kGroups},
    {C::OnKey9, "group_9", "Group 9", kGroups},
    {C::SwitchPause, "pause", "Pause", kGame},
    {C::SpeedOne, "speed_1", "Normal speed", kGame},
    {C::SpeedTwo, "speed_2", "Double speed", kGame},
    {C::SpeedThree, "speed_4", "Quadruple speed", kGame},
    {C::SwitchBaseFireDept, "fire_department", "Fire department", kGame},
    {C::SwitchBasePolice, "police", "Police", kGame},
    {C::SwitchBaseAmbulance, "ambulance", "Ambulance", kGame},
    {C::SwitchBaseTHW, "technical", "Technical service", kGame},
    {C::SwitchObjectives, "objectives", "Objectives", kGame},
    {C::PhotoMode, "photo_mode", "Photo mode", kPictures},
    {C::Cinematic, "cinematic", "Cinematic (hold)", kPictures},
    {C::ToggleRecording, "start_recording", "Start / stop recording", kPictures},
    {C::SaveRecording, "save_recording", "Save last minutes", kPictures},
};

// Keys that have no name in the bindings of mods.
constexpr detail::KeyName kMoreNames[] = {
    {"LCtrl", K::LCtrl},   {"RCtrl", K::RCtrl}, {"LShift", K::LShift},       {"RShift", K::RShift},
    {"LAlt", K::LAlt},     {"RAlt", K::RAlt},   {"NPEnter", K::KeypadEnter},
};

template <class Match> const detail::KeyName* find_name(Match match) {
    for (const detail::KeyName& n : detail::kKeyNames) {
        if (match(n)) {
            return &n;
        }
    }
    for (const detail::KeyName& n : kMoreNames) {
        if (match(n)) {
            return &n;
        }
    }
    return nullptr;
}

void store(KeyChoices& choices, const ControlMap& map, C control, const KeySlots& slots) {
    if (slots == keys_of(map, {}, control)) {
        choices.erase(control);
    } else {
        choices[control] = slots;
    }
}
} // namespace

std::span<const KeyAction> key_actions() {
    return kActions;
}

const KeyAction* find_key_action(Control control) {
    const auto it = std::ranges::find(kActions, control, &KeyAction::control);
    return it != std::end(kActions) ? &*it : nullptr;
}

const KeyAction* find_key_action(std::string_view id) {
    const auto it = std::ranges::find_if(kActions, [&](const KeyAction& a) { return id == a.id; });
    return it != std::end(kActions) ? &*it : nullptr;
}

std::string_view key_name(InputKey key) {
    const auto* found = find_name([&](const detail::KeyName& n) { return n.key == key; });
    return found ? found->name : std::string_view{};
}

InputKey key_by_name(std::string_view name) {
    const auto* found = find_name([&](const detail::KeyName& n) { return detail::same_ignoring_case(n.name, name); });
    return found ? found->key : kNoKey;
}

bool key_can_be_chosen(InputKey key) {
    return key != K::Escape && !key_name(key).empty();
}

ControlMap with_engine_keys(ControlMap map) {
    const auto free = [&map](K key, C control) {
        if (control_does_nothing(map[key])) {
            map[key] = control;
        }
    };
    free(K::Q, C::RotateLeft);
    free(K::E, C::RotateRight);
    free(K::R, C::ZoomIn);
    free(K::F, C::ZoomOut);
    free(K::Z, C::Cinematic);
    free(K::F8, C::ToggleRecording);
    // Whatever the map says: saving and loading, which the original has there, are not built, and the
    // mods that put a unit group on F5 have it on 5 too.
    map[K::F5] = C::SaveRecording;
    map[K::F9] = C::PhotoMode;
    return map;
}

ControlMap with_key_choices(ControlMap map, const KeyChoices& choices) {
    for (Control& c : map.keys) {
        if (c != C::SwitchMenu && choices.contains(c)) {
            c = C::None;
        }
    }
    for (const auto& [control, slots] : choices) {
        for (const K key : slots) {
            if (key_can_be_chosen(key)) {
                map[key] = control;
            }
        }
    }
    return map;
}

KeySlots keys_of(const ControlMap& map, const KeyChoices& choices, Control control) {
    const ControlMap now = with_key_choices(map, choices);
    KeySlots out{kNoKey, kNoKey};
    if (const auto it = choices.find(control); it != choices.end()) {
        for (std::size_t i = 0; i < out.size(); ++i) {
            const K key = it->second[i];
            out[i] = key != kNoKey && now[key] == control ? key : kNoKey;
        }
        return out;
    }
    std::size_t n = 0;
    for (std::size_t i = 0; i < now.keys.size() && n < out.size(); ++i) {
        if (now.keys[i] == control) {
            out[n++] = static_cast<K>(i);
        }
    }
    return out;
}

Control choose_key(KeyChoices& choices, const ControlMap& map, Control control, std::size_t slot, InputKey key) {
    if (slot >= KeySlots{}.size() || (key != kNoKey && !key_can_be_chosen(key))) {
        return C::None;
    }
    KeySlots mine = keys_of(map, choices, control);
    C lost = C::None;
    if (key != kNoKey) {
        const C holder = with_key_choices(map, choices)[key];
        if (holder != control && find_key_action(holder)) {
            lost = holder;
            KeySlots theirs = keys_of(map, choices, holder);
            std::ranges::replace(theirs, key, kNoKey);
            store(choices, map, holder, theirs);
        }
        std::ranges::replace(mine, key, kNoKey);
    }
    mine[slot] = key;
    store(choices, map, control, mine);
    return lost;
}

} // namespace oe::model

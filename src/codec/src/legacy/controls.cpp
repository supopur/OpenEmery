#include "oe/codec/legacy/controls.hpp"
#include "oe/codec/legacy/xml.hpp"

#include <algorithm>
#include <iterator>

namespace oe::codec::legacy {
namespace {
using K = model::InputKey;
using C = model::Control;

// Indexed by the portable enums. The two Enter keys have distinct legacy names.
constexpr std::string_view kKeys[] = {
    "W", "A", "S", "D", "Q", "E", "R", "F", "Up", "Down", "Left", "Right", "PgUp", "PgDown",
    "Space", "Shift", "Escape", "N", "P", "I", "J", "K", "L", "O", "T", "V", "G", "B", "H", "X",
    "C", "M", "U", "Ctrl", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "NP0", "NP1", "NP2",
    "NP3", "F1", "F2", "F3", "F4", "F10", "F12", "Grave", "LShift", "RShift", "LCtrl", "RCtrl",
    "Tab", "Cmd", "Y", "Z", "Home", "End", "Return", "Enter", "NP+", "NP-", "NP4", "NP5", "NP6",
    "NP7", "NP8", "NP9", "F5", "F6", "F7", "F8", "F9", "F11", "Backspace", "Delete", "Insert",
    "LAlt", "RAlt", "Minus", "Equals", "Comma", "Period", "Slash"
};
constexpr std::string_view kActions[] = {
    "None", "LeftClick", "RightClick", "ScrollUp", "ScrollDown", "Left", "Right", "Up", "Down",
    "TiltCamDown", "TiltCamUp", "ZoomIn", "ZoomOut", "CenterCamZ", "ToggleRotate", "Entry",
    "JumpToSquad", "JumpToIdleSquad", "SendHome", "ToggleBL", "SwitchPause", "SpeedOne", "SpeedTwo",
    "SpeedThree", "GroupOne", "GroupTwo", "GroupThree", "GroupFour", "GroupFive", "GroupSix",
    "SwitchBaseFireDept", "SwitchBasePolice", "SwitchBaseAmbulance", "SwitchBaseTHW",
    "SwitchObjectives", "SwitchMenu", "OnKey7", "OnKey8", "OnKey9", "OnKey0", "OnVoice", "SaveGame",
    "LoadGame", "Chat", "Kill", "Burn"
};
static_assert(std::size(kKeys) == static_cast<unsigned>(K::Count));
static_assert(std::size(kActions) == static_cast<unsigned>(C::RotateLeft));

bool same(std::string_view a, std::string_view b) {
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? c + 32 : int(c); };
    return std::ranges::equal(a, b, [&](char x, char y) { return fold(x) == fold(y); });
}

model::ControlMap finish(model::ControlMap map) {
    map[K::Escape] = C::SwitchMenu;
    if (map[K::W] == C::None) map[K::W] = C::Up;
    if (map[K::A] == C::None) map[K::A] = C::Left;
    if (map[K::S] == C::None) map[K::S] = C::Down;
    if (map[K::D] == C::None) map[K::D] = C::Right;
    return map;
}
} // namespace

K keyboard_key(std::string_view name) {
    for (std::size_t i = 0; i < std::size(kKeys); ++i) {
        if (same(name, kKeys[i])) return static_cast<K>(i);
    }
    return K::Count;
}

Result<model::ControlMap> read_controls(ByteView data) {
    const auto doc = read_legacy_xml(data);
    if (!doc) return doc.error();
    const auto* keys = doc->root.child("keys");
    if (!keys) return make_error("Missing keys element");
    model::ControlMap map;
    for (const auto& binding : keys->children) {
        if (binding.name != "binding") continue;
        const auto key = binding.get_string("key");
        const auto action = binding.get_string("action");
        if (!key || !action) continue;
        const auto* it = std::ranges::find_if(kActions, [&](auto name) { return same(*action, name); });
        if (it == std::end(kActions)) continue;
        const auto c = static_cast<C>(it - kActions);
        const std::string_view device(*key);
        if (same(device.substr(0, 10), "Keyboard0.")) {
            const auto k = keyboard_key(device.substr(10));
            if (k != K::Count) map[k] = c;
        } else if (same(device, "Mouse0.Button0")) map.left = c;
        else if (same(device, "Mouse0.Button1")) map.right = c;
        else if (same(device, "Mouse0.Z0+")) map.wheel_up = c;
        else if (same(device, "Mouse0.Z0-")) map.wheel_down = c;
    }
    return finish(map);
}

model::ControlMap default_controls() {
    model::ControlMap map;
    map.left = C::LeftClick;
    map.right = C::RightClick;
    map.wheel_up = C::ScrollUp;
    map.wheel_down = C::ScrollDown;
    map[K::Left] = C::Left;
    map[K::Right] = C::Right;
    map[K::Up] = C::Up;
    map[K::Down] = C::Down;
    map[K::PageUp] = C::TiltCamDown;
    map[K::PageDown] = C::TiltCamUp;
    map[K::Home] = C::Entry;
    map[K::KeypadPlus] = C::ZoomIn;
    map[K::KeypadMinus] = C::ZoomOut;
    map[K::Enter] = map[K::KeypadEnter] = C::CenterCamZ;
    map[K::LCtrl] = map[K::RCtrl] = C::ToggleRotate;
    map[K::N] = C::JumpToSquad;
    map[K::Space] = C::JumpToIdleSquad;
    map[K::Keypad0] = C::SendHome;
    map[K::Keypad1] = C::SpeedOne;
    map[K::Keypad2] = C::SpeedTwo;
    map[K::Keypad3] = C::SpeedThree;
    map[K::Keypad4] = C::Kill;
    map[K::Keypad5] = C::Burn;
    map[K::B] = C::ToggleBL;
    map[K::P] = C::SwitchPause;
    map[K::Tab] = C::SwitchObjectives;
    map[K::F1] = C::SwitchBaseFireDept;
    map[K::F2] = C::SwitchBasePolice;
    map[K::F3] = C::SwitchBaseAmbulance;
    map[K::F4] = C::SwitchBaseTHW;
    map[K::F5] = C::SaveGame;
    map[K::F9] = C::LoadGame;
    map[K::T] = C::Chat;
    for (int i = 0; i < 6; ++i) {
        map[static_cast<K>(static_cast<int>(K::Num1) + i)] = static_cast<C>(static_cast<int>(C::GroupOne) + i);
    }
    map[K::Num7] = C::OnKey7;
    map[K::Num8] = C::OnKey8;
    map[K::Num9] = C::OnKey9;
    map[K::Num0] = C::OnKey0;
    return finish(map);
}

} // namespace oe::codec::legacy

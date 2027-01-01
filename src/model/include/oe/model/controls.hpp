#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace oe::model {

enum class InputKey : std::uint8_t {
    W,
    A,
    S,
    D,
    Q,
    E,
    R,
    F,
    Up,
    Down,
    Left,
    Right,
    PageUp,
    PageDown,
    Space,
    Shift,
    Escape,
    N,
    P,
    I,
    J,
    K,
    L,
    O,
    T,
    V,
    G,
    B,
    H,
    X,
    C,
    M,
    U,
    Ctrl, // either Ctrl key
    Num0, // the digit keys above the letters
    Num1,
    Num2,
    Num3,
    Num4,
    Num5,
    Num6,
    Num7,
    Num8,
    Num9,
    Keypad0,
    Keypad1,
    Keypad2,
    Keypad3,
    F1, // function keys
    F2,
    F3,
    F4,
    F10,
    F12,
    Grave,  // ` / ~ (debug HUD toggle)
    LShift, // the left Shift key alone (Shift is either)
    RShift, // the right Shift key alone
    LCtrl,  // the left Ctrl key alone (Ctrl is either)
    RCtrl,  // the right Ctrl key alone
    Tab,
    Cmd, // either Command key on macOS (the Windows key elsewhere): Cmd + click is Ctrl + click
    Y, Z,
    Home, End, Enter, KeypadEnter, KeypadPlus, KeypadMinus,
    Keypad4, Keypad5, Keypad6, Keypad7, Keypad8, Keypad9,
    F5, F6, F7, F8, F9, F11,
    Backspace, Delete, Insert, LAlt, RAlt, Minus, Equals, Comma, Period, Slash,
    Count
};

enum class Control : std::uint8_t {
    None, LeftClick, RightClick, ScrollUp, ScrollDown,
    Left, Right, Up, Down, TiltCamDown, TiltCamUp, ZoomIn, ZoomOut, CenterCamZ, ToggleRotate, Entry,
    JumpToSquad, JumpToIdleSquad, SendHome, ToggleBL, SwitchPause, SpeedOne, SpeedTwo, SpeedThree,
    GroupOne, GroupTwo, GroupThree, GroupFour, GroupFive, GroupSix,
    SwitchBaseFireDept, SwitchBasePolice, SwitchBaseAmbulance, SwitchBaseTHW, SwitchObjectives,
    SwitchMenu, OnKey7, OnKey8, OnKey9, OnKey0, OnVoice, SaveGame, LoadGame, Chat, Kill, Burn,
    // The engine's own, which no key map of the original names (with_engine_keys, key_settings.hpp).
    RotateLeft, RotateRight, PhotoMode, Cinematic, SaveRecording, ToggleRecording,
    Count
};

struct ControlMap {
    std::array<Control, static_cast<std::size_t>(InputKey::Count)> keys{};
    Control left{}, right{}, wheel_up{}, wheel_down{};
    Control& operator[](InputKey key) { return keys[static_cast<std::size_t>(key)]; }
    Control operator[](InputKey key) const { return keys[static_cast<std::size_t>(key)]; }
};

// Which directions of the mouse wheel a script turned round (System::Execute "invertcontrol").
inline constexpr std::uint8_t kInvertWheelUp = 1;
inline constexpr std::uint8_t kInvertWheelDown = 2;
inline constexpr std::uint8_t kInvertWheelAll = 3;

// The map with those directions doing the opposite: scrolling up becomes down and back.
inline ControlMap with_inverted_wheel(ControlMap map, std::uint8_t inverted) {
    const auto flip = [](Control& c) {
        if (c == Control::ScrollUp) c = Control::ScrollDown;
        else if (c == Control::ScrollDown) c = Control::ScrollUp;
    };
    if (inverted & kInvertWheelUp) flip(map.wheel_up);
    if (inverted & kInvertWheelDown) flip(map.wheel_down);
    return map;
}

struct ControlState {
    using Buttons = std::bitset<static_cast<std::size_t>(Control::Count)>;
    Buttons pressed, held;
    bool was_pressed(Control c) const { return pressed[static_cast<std::size_t>(c)]; }
    bool is_held(Control c) const { return held[static_cast<std::size_t>(c)]; }
    void add(Control c, bool down, bool press) {
        if (c == Control::None) return;
        const auto i = static_cast<std::size_t>(c);
        if (down) held.set(i);
        if (press) pressed.set(i);
    }
};

} // namespace oe::model

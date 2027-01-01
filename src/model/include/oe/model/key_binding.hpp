#pragma once
// Keys that mods bind actions to (`namespace OEInput`, docs/modding/openemery-api.md):
// names with optional modifiers, such as "F9" or "Ctrl+K", and the keys the engine keeps.

#include "oe/model/controls.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace oe::model {

inline constexpr std::size_t kMaxKeyBindings = 64;
inline constexpr std::size_t kMaxKeyActionLength = 64;
inline constexpr std::size_t kMaxKeyLabelLength = 32;

// What a client knows of a binding.
struct KeyBinding {
    std::string action;
    std::string key; // canonical, such as "Ctrl+K"
    std::string label;
    bool operator==(const KeyBinding&) const = default;
};

inline constexpr std::uint8_t kChordCtrl = 1; // Ctrl or Cmd
inline constexpr std::uint8_t kChordAlt = 2;
inline constexpr std::uint8_t kChordShift = 4;

struct KeyChord {
    InputKey key = InputKey::Count;
    std::uint8_t modifiers = 0;
    bool operator==(const KeyChord&) const = default;
};

namespace detail {
struct KeyName {
    std::string_view name;
    InputKey key;
};
// The first name of a key is the one GetKey answers with.
inline constexpr KeyName kKeyNames[] = {
    {"A", InputKey::A}, {"B", InputKey::B}, {"C", InputKey::C}, {"D", InputKey::D}, {"E", InputKey::E},
    {"F", InputKey::F}, {"G", InputKey::G}, {"H", InputKey::H}, {"I", InputKey::I}, {"J", InputKey::J},
    {"K", InputKey::K}, {"L", InputKey::L}, {"M", InputKey::M}, {"N", InputKey::N}, {"O", InputKey::O},
    {"P", InputKey::P}, {"Q", InputKey::Q}, {"R", InputKey::R}, {"S", InputKey::S}, {"T", InputKey::T},
    {"U", InputKey::U}, {"V", InputKey::V}, {"W", InputKey::W}, {"X", InputKey::X}, {"Y", InputKey::Y},
    {"Z", InputKey::Z},
    {"0", InputKey::Num0}, {"1", InputKey::Num1}, {"2", InputKey::Num2}, {"3", InputKey::Num3},
    {"4", InputKey::Num4}, {"5", InputKey::Num5}, {"6", InputKey::Num6}, {"7", InputKey::Num7},
    {"8", InputKey::Num8}, {"9", InputKey::Num9},
    {"F1", InputKey::F1}, {"F2", InputKey::F2}, {"F3", InputKey::F3}, {"F4", InputKey::F4},
    {"F5", InputKey::F5}, {"F6", InputKey::F6}, {"F7", InputKey::F7}, {"F8", InputKey::F8},
    {"F9", InputKey::F9}, {"F10", InputKey::F10}, {"F11", InputKey::F11}, {"F12", InputKey::F12},
    {"Insert", InputKey::Insert}, {"Delete", InputKey::Delete}, {"Backspace", InputKey::Backspace},
    {"Home", InputKey::Home}, {"End", InputKey::End}, {"PageUp", InputKey::PageUp},
    {"PageDown", InputKey::PageDown}, {"Up", InputKey::Up}, {"Down", InputKey::Down},
    {"Left", InputKey::Left}, {"Right", InputKey::Right}, {"Space", InputKey::Space},
    {"Tab", InputKey::Tab}, {"Enter", InputKey::Enter}, {"Escape", InputKey::Escape},
    {"Grave", InputKey::Grave}, {"Minus", InputKey::Minus}, {"Equals", InputKey::Equals},
    {"Comma", InputKey::Comma}, {"Period", InputKey::Period}, {"Slash", InputKey::Slash},
    {"NP0", InputKey::Keypad0}, {"NP1", InputKey::Keypad1}, {"NP2", InputKey::Keypad2},
    {"NP3", InputKey::Keypad3}, {"NP4", InputKey::Keypad4}, {"NP5", InputKey::Keypad5},
    {"NP6", InputKey::Keypad6}, {"NP7", InputKey::Keypad7}, {"NP8", InputKey::Keypad8},
    {"NP9", InputKey::Keypad9}, {"NP+", InputKey::KeypadPlus}, {"NP-", InputKey::KeypadMinus},
};

inline bool same_ignoring_case(std::string_view a, std::string_view b) {
    const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (fold(a[i]) != fold(b[i])) {
            return false;
        }
    }
    return true;
}
} // namespace detail

// "F9", "ctrl+k", "Ctrl+Shift+F9": modifiers Ctrl, Alt, Shift, each once, then one key.
inline std::optional<KeyChord> parse_key_chord(std::string_view text) {
    KeyChord chord;
    for (;;) {
        const std::size_t plus = text.find('+');
        // The last part is the key; "NP+" ends in the separator itself.
        if (plus == std::string_view::npos || plus + 1 == text.size()) {
            break;
        }
        const std::string_view part = text.substr(0, plus);
        const std::uint8_t bit = detail::same_ignoring_case(part, "Ctrl")    ? kChordCtrl
                                 : detail::same_ignoring_case(part, "Alt")   ? kChordAlt
                                 : detail::same_ignoring_case(part, "Shift") ? kChordShift
                                                                             : 0;
        if (bit == 0 || (chord.modifiers & bit) != 0) {
            return std::nullopt;
        }
        chord.modifiers |= bit;
        text.remove_prefix(plus + 1);
    }
    for (const detail::KeyName& k : detail::kKeyNames) {
        if (detail::same_ignoring_case(text, k.name)) {
            chord.key = k.key;
            return chord;
        }
    }
    return std::nullopt;
}

inline std::string key_chord_text(const KeyChord& chord) {
    std::string out;
    if (chord.modifiers & kChordCtrl) out += "Ctrl+";
    if (chord.modifiers & kChordAlt) out += "Alt+";
    if (chord.modifiers & kChordShift) out += "Shift+";
    for (const detail::KeyName& k : detail::kKeyNames) {
        if (k.key == chord.key) {
            out += k.name;
            break;
        }
    }
    return out;
}

// Keys the engine or the system uses, which cannot be bound. Without Ctrl or Alt that is
// every key the game acts on; with them only what would still clash.
inline bool key_chord_reserved(const KeyChord& chord) {
    using K = InputKey;
    const K k = chord.key;
    if (k >= K::Count || k == K::Escape || k == K::Enter) {
        return true;
    }
    const bool group_digit = k >= K::Num1 && k <= K::Num9; // the unit groups
    const bool arrow = k == K::Up || k == K::Down || k == K::Left || k == K::Right;
    if (chord.modifiers & (kChordCtrl | kChordAlt)) {
        return arrow || group_digit || ((chord.modifiers & kChordCtrl) && k == K::End) ||
               ((chord.modifiers & kChordAlt) && k == K::F4);
    }
    constexpr K kUsed[] = {K::W, K::A, K::S, K::D, K::Q, K::E, K::R, K::F, K::N, K::B, K::P, K::T,
                           K::I, K::J, K::K, K::L, K::O, K::V, K::H, K::G, K::C, K::PageUp,
                           K::PageDown, K::Home, K::Space, K::Tab, K::Grave, K::F1, K::F2, K::F3, K::F4,
                           K::F6, K::F7, K::F8, K::F10, K::F11, K::F12, K::Keypad0, K::Keypad1,
                           K::Keypad2, K::Keypad3, K::Keypad5, K::KeypadPlus, K::KeypadMinus};
    for (const K used : kUsed) {
        if (k == used) {
            return true;
        }
    }
    return arrow || group_digit;
}

// A control the engine reads from a player's key map but does nothing with (yet), or one of ours that
// steps aside: a mod's binding of that key is not in the way of anything.
inline bool control_does_nothing(Control c) {
    return c == Control::None || c == Control::OnVoice || c == Control::Chat || c == Control::SaveGame ||
           c == Control::LoadGame || c == Control::ToggleBL || c == Control::Kill || c == Control::OnKey0 || c == Control::PhotoMode ||
           c == Control::Cinematic || c == Control::SaveRecording;
}

} // namespace oe::model

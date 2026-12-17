#pragma once
// Settings that mods declare (`namespace OEConfig`, docs/modding/openemery-api.md): what one
// setting is and what it is set to. Read from a mod's `oeconfig.toml` by codec/native, kept by
// the sim, replicated to clients and shown on the options page.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

enum class ConfigType : std::uint8_t { Bool, Int, Float, Choice, String };
inline constexpr std::uint8_t kConfigTypeCount = 5;

inline constexpr std::size_t kMaxConfigSettings = 512;
inline constexpr std::size_t kMaxConfigChoices = 32;
inline constexpr std::size_t kMaxConfigKey = 64; // also labels, titles, choices and mod ids
inline constexpr std::size_t kMaxConfigTooltip = 512;
inline constexpr std::size_t kMaxConfigText = 256; // a string setting's value
inline constexpr std::int32_t kMaxConfigInt = 1000000000;

// The member that counts depends on the setting's type.
struct ConfigValue {
    std::int32_t integer = 0; // bool (0 or 1), int, choice (index)
    float number = 0.0f;      // float
    std::string text;         // string
    bool operator==(const ConfigValue&) const = default;
};

struct ConfigSetting {
    std::string key;
    std::string label;
    std::string tooltip;
    std::string mod;   // the declaring mod's id: its saved file
    std::string title; // the mod's heading on the options page
    ConfigType type = ConfigType::Bool;
    ConfigValue value;
    ConfigValue def;
    std::int32_t min_int = -kMaxConfigInt, max_int = kMaxConfigInt, step_int = 1;
    float min_float = -1.0e9f, max_float = 1.0e9f, step_float = 0.1f;
    std::vector<std::string> choices;
    bool operator==(const ConfigSetting&) const = default;
};

// Every setting, in declaration order (a mod's settings are together).
struct ConfigList {
    std::vector<ConfigSetting> settings;
    bool operator==(const ConfigList&) const = default;
};

} // namespace oe::model

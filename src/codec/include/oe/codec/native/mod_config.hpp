#pragma once
// A mod's settings file `oeconfig.toml` and the player's saved values
// (docs/modding/openemery-api.md "OEConfig"). Anything wrong inside a file is left out with a
// warning; neither reader crashes on bad input.

#include "oe/core/result.hpp"
#include "oe/model/mod_config.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::string_view kModConfigFile = "oeconfig.toml";

struct ModConfig {
    std::vector<model::ConfigSetting> settings; // value == def
    std::vector<std::string> warnings;
};

// `folder` names the mod when the file has no `id`. Fails only on bad TOML.
Result<ModConfig> read_mod_config(std::string_view text, std::string_view folder);

// Sets the values of `settings` that the saved file `text` has: a value of the wrong type is
// left at its default, a number out of range is clamped. Fails only on bad TOML.
Result<std::vector<std::string>> apply_config_values(std::string_view text,
                                                     const std::vector<model::ConfigSetting*>& settings);

// The saved file of one mod: the values of `settings` that differ from their defaults, and the
// values of `old_text` (may be empty or bad) whose keys are not among them.
std::string write_config_values(std::string_view old_text,
                                const std::vector<const model::ConfigSetting*>& settings);

} // namespace oe::codec::native

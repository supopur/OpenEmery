#pragma once
// A mod's `OpenEmery/rules.toml`: numbers of the simulation's rules (docs/modding/rules.md).
// Tables become dotted names: `[combat] return_fire = false` is "combat.return_fire". Which
// names exist and what they take is the simulation's to say; anything this reader cannot use is
// left out with a warning.

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::string_view kRulesFile = "OpenEmery/rules.toml";

// One mod's file, as vfs.read_layers gives it.
struct RulesLayer {
    std::string where;     // for warnings, such as "<folder>/OpenEmery/rules.toml"
    std::string_view text; // must outlive the call
};

struct RuleSetting {
    std::string where;    // of its layer
    std::string name;     // dotted
    double value = 0;     // true and false are 1 and 0
    bool boolean = false; // written as true or false
};

struct RulesFile {
    std::vector<RuleSetting> settings; // lowest layer first: apply in order, a later one wins
    std::vector<std::string> warnings; // each starts with its layer's `where`
};

// `layers` lowest first. A layer that is not TOML or is over 256 KB is skipped.
RulesFile read_rules(std::span<const RulesLayer> layers);

} // namespace oe::codec::native

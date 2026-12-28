#pragma once
// The rules of the simulation by name (docs/modding/rules.md): the numbers of SimSetup's rule
// structs as dotted names such as "combat.return_fire". Mods change them with OpenEmery/rules.toml
// (applied to SimSetup before the game) and at run time with cmd::SetRule. A new field of a rule
// struct gets its entry in rules.cpp and its row in docs/modding/rules.md.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::sim {

struct SimSetup;

enum class RuleType : std::uint8_t { Bool, Int, Float };

struct RuleInfo {
    std::string name;
    RuleType type = RuleType::Float;
    std::string unit;
    std::string doc;
    float min = 0, max = 0; // both allowed; Bool is 0 or 1
};

// Every rule; an index into it names a rule below.
const std::vector<RuleInfo>& rule_table();
std::optional<std::size_t> find_rule(std::string_view name);

// The value in `setup` (Bool: 0 or 1); 0 for an index outside the table.
float rule_value(const SimSetup& setup, std::size_t rule);
// Finite, within min..max, and whole for Bool and Int.
bool valid_rule_value(std::size_t rule, float value);
// Writes `value` into the field; the caller has checked it.
void write_rule(SimSetup& setup, std::size_t rule, float value);

} // namespace oe::sim

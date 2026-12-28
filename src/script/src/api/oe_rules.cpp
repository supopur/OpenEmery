// OpenEmery OERules namespace (api/openemery/rules.json): the simulation's rules by name
// (docs/modding/rules.md). Reads go to the simulation, changes are cmd::SetRule. An unknown
// name, a bad value or no simulation gives false, zero or "".
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include "oe/sim/rules.hpp"

#include <cstddef>
#include <string>

namespace oe::legacy_api::OERules {
namespace {

// Back to what the rule was before the first change.
bool reset(const std::string& name) {
    const auto value = bridge::simulation()->rule_default(name);
    return value && bridge::try_execute(sim::cmd::SetRule{name, *value});
}

} // namespace

bool Set(const char* name, float value) {
    return bridge::simulation() && name && sim::find_rule(name) &&
           bridge::try_execute(sim::cmd::SetRule{name, value});
}

float Get(const char* name) {
    sim::Simulation* s = bridge::simulation();
    return s && name ? s->rule(name).value_or(0.0f) : 0.0f;
}

bool Has(const char* name) {
    return name && sim::find_rule(name).has_value();
}

bool Reset(const char* name) {
    return bridge::simulation() && name && reset(name);
}

void ResetAll() {
    if (sim::Simulation* s = bridge::simulation()) {
        for (const std::string& name : s->changed_rules()) {
            reset(name);
        }
    }
}

int Count() {
    return static_cast<int>(sim::rule_table().size());
}

const char* Name(int index) {
    const auto& table = sim::rule_table();
    if (index < 0 || static_cast<std::size_t>(index) >= table.size()) {
        return "";
    }
    return table[static_cast<std::size_t>(index)].name.c_str();
}

} // namespace oe::legacy_api::OERules

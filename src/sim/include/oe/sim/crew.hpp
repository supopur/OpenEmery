#pragma once

#include "oe/model/compat.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>

namespace oe::sim {

// Script command assignments can change after the crew member has boarded.
inline bool has_crew_command(const World& world, std::uint32_t slot, const model::CompatRules& rules,
                             const std::string& list, std::initializer_list<std::string_view> defaults) {
    const auto assigned = [&](std::string_view name) { return world.find_command(slot, name) != nullptr; };
    const auto it = rules.lists.find(list);
    return it == rules.lists.end() ? std::ranges::any_of(defaults, assigned)
                                   : std::ranges::any_of(it->second, assigned);
}

} // namespace oe::sim

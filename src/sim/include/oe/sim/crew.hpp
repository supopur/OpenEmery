#pragma once

#include "oe/model/compat.hpp"
#include "oe/model/unit.hpp"
#include "oe/sim/world.hpp"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <string_view>

namespace oe::sim {

// A native person prototype can supply its task type even if the script
// bundle assigns no stock commands. Legacy prototypes usually omit it.
inline constexpr std::int32_t kEngineerTask = 2;
inline constexpr std::int32_t kDogHandlerTask = 14;

inline bool has_person_task(const model::UnitPrototype* unit, std::int32_t task) {
    return unit && unit->person && unit->type == task;
}

// Script command assignments can change after the crew member has boarded.
inline bool has_crew_command(const World& world, std::uint32_t slot, const model::CompatRules& rules,
                             const std::string& list, std::initializer_list<std::string_view> defaults) {
    const auto assigned = [&](std::string_view name) { return world.find_command(slot, name) != nullptr; };
    const auto it = rules.lists.find(list);
    return it == rules.lists.end() ? std::ranges::any_of(defaults, assigned)
                                   : std::ranges::any_of(it->second, assigned);
}

} // namespace oe::sim

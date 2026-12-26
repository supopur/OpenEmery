#pragma once

#include <cstdint>
#include <string_view>

namespace oe::sim {

// The two script predicates each accept one flag. The general counters cover
// every object, while the "nb" variants ignore hidden and burnt-out objects.
struct MissionFlag {
    std::uint32_t bit;
    std::string_view all;
    std::string_view normal;
};

inline constexpr MissionFlag kMissionFlags[] = {
    {1u << 2, "usable objects", "usable nb objects"},
    {1u << 3, "bulldozable objects", "bulldozable nb objects"},
    {1u << 4, "transportable objects", "transportable nb objects"},
    {1u << 5, "pullable objects", "pullable nb objects"},
    {1u << 6, "accessible objects", "accessible nb objects"},
    {1u << 7, "coolable objects", "coolable nb objects"},
    {1u << 8, "shootable objects", "shootable nb objects"},
    {1u << 9, "cutable objects", "cutable nb objects"},
    {1u << 10, "usable with megaphone objects", "usable with megaphone nb objects"},
    {1u << 11, "recoverable objects", "recoverable nb objects"},
    {1u << 12, "flotsam objects", "flotsam nb objects"},
    {1u << 13, "hidden objects", "hidden nb objects"},
    {1u << 15, "carryable by bulldozer objects", "carryable by bulldozer nb objects"},
    {1u << 16, "objects with fireextinguisher", "nb objects with fireextinguisher"},
    {1u << 17, "objects with shears", "nb objects with shears"},
    {1u << 18, "objects with chainsaw", "nb objects with chainsaw"},
    {1u << 19, "objects with hose", "nb objects with hose"},
    {1u << 20, "objects with jumppad", "nb objects with jumppad"},
    {1u << 21, "objects with roadblock", "nb objects with roadblock"},
    {1u << 22, "objects with flashgrenade", "nb objects with flashgrenade"},
    {1u << 23, "objects with fireaxe", "nb objects with fireaxe"},
};

} // namespace oe::sim

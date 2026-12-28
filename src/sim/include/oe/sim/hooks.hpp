#pragma once
// Hooks: a mod's script is asked before the engine does something and may refuse or change it
// (`namespace OEHook`, docs/modding/openemery-api.md; docs/sim.md "Hooks", D-184). The
// simulation keeps who is asked and when; the host makes the call (Simulation::HookHandler).
// Server only, never replicated.

#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::sim {

enum class HookKind : std::uint8_t { Damage, Injure, Ignite, Arrest, AutoAttack, Order };
inline constexpr std::size_t kHookKinds = 6;

inline constexpr std::size_t kMaxHooksPerKind = 32;
inline constexpr std::size_t kMaxHookCallbackLength = 128;
// Failed calls in a row after which a registration is dropped.
inline constexpr int kMaxHookFailures = 3;

// The name scripts use ("Damage", ...); hook_kind() gives kHookKinds for an unknown one.
const char* hook_name(HookKind kind);
std::size_t hook_kind(std::string_view name);

struct HookCall {
    HookKind hook{};
    std::uint32_t script = 0; // whose callback; the simulation only hands it back
    std::string callback;
    ObjectId subject, other;
    float amount = 0;
    std::int32_t kind = 0;
    std::string text;
    Vec3 point{};
    PlayerId player{};
    // The registration was just dropped after kMaxHookFailures failures: only say so.
    bool dropped = false;
};

struct HookAnswer {
    enum class Status : std::uint8_t {
        Ok,
        Failed,  // a script error or too long a run: the engine decides as usual
        Skipped, // not asked now (a script is already running)
        Gone,    // the script is not loaded any more: the registration goes
    };
    Status status = Status::Ok;
    bool deny = false;
    float amount = -1; // negative or not finite: unchanged
};

struct HookRegistration {
    std::uint32_t script = 0;
    std::string callback;
    int failures = 0;
};

// Registrations in the order they were set, and the answers that are kept for a while.
struct HookTable {
    struct Memory {
        std::uint64_t until = 0; // tick
        float factor = 1;        // continuous damage: what is taken of each step
    };
    std::array<std::vector<HookRegistration>, kHookKinds> list;
    std::uint32_t mask = 0; // bit i: list[i] is not empty
    // (object, slot): damage per cause, and a refused collapse or ignition.
    std::map<std::pair<std::uint32_t, std::uint32_t>, Memory> memory;
    // (attacker, target): until when a refused attack is not asked again.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint64_t> attacks;

    bool has(HookKind kind) const { return (mask >> static_cast<unsigned>(kind)) & 1u; }
    // Registers, or replaces the script's callback for this hook. False: too many, or a bad name.
    bool set(HookKind kind, std::uint32_t script, std::string_view callback);
    bool clear(HookKind kind, std::uint32_t script, std::string_view callback);
    void erase(HookKind kind, std::size_t index);
    void forget(ObjectId object);
    void expire(std::uint64_t tick);
};

} // namespace oe::sim

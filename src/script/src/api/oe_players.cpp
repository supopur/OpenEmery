// OpenEmery OEPlayers namespace (api/openemery/players.json): who is in the game
// (docs/modding/openemery-api.md "OEPlayers"). The server tells the simulation by command
// (cmd::JoinPlayer, cmd::LeavePlayer); these only read.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <array>
#include <cstddef>
#include <string>

namespace oe::legacy_api {
namespace OEPlayers {
namespace {

const sim::Simulation::PlayerEntry* entry(int player) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || player <= 0) {
        return nullptr;
    }
    const auto it = s->players().find(static_cast<std::uint32_t>(player));
    return it != s->players().end() ? &it->second : nullptr;
}

} // namespace

int Count() {
    int count = 0;
    if (const sim::Simulation* s = bridge::simulation()) {
        for (const auto& [id, p] : s->players()) {
            count += p.connected ? 1 : 0;
        }
    }
    return count;
}

int Get(int index) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || index < 0) {
        return 0;
    }
    for (const auto& [id, p] : s->players()) {
        if (p.connected && index-- == 0) {
            return static_cast<int>(id);
        }
    }
    return 0;
}

const char* GetName(int player) {
    // A script may hold a few names at a time.
    static std::array<std::string, 8> kept;
    static std::size_t next = 0;
    std::string& slot = kept[next++ % kept.size()];
    const auto* p = entry(player);
    slot = p ? p->name : std::string();
    return slot.c_str();
}

bool IsConnected(int player) {
    const auto* p = entry(player);
    return p && p->connected;
}

int GetHost() {
    const int host = static_cast<int>(sim::kHostPlayer.value);
    return IsConnected(host) ? host : 0;
}

} // namespace OEPlayers
} // namespace oe::legacy_api

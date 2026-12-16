#pragma once

#include <string>
#include <vector>

namespace oe::simtool {

// What the integrated server's replication costs on a map (docs/multiplayer.md): `folders`
// are the game and mod folders, as for the other commands.
int net_bench(const std::vector<std::string>& folders, const std::string& map, int ticks);

} // namespace oe::simtool

#pragma once
#include <string>
#include <vector>

// `mod-bake`, `mod-export` and `mod-unused` (docs/modding/packaging.md). `args` follow the command.
int cmd_mod(const std::string& command, const std::vector<std::string>& args);

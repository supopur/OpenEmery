#pragma once

#include <string>
#include <vector>

// oe-tool scripts <game dir> [mod dir]...
int cmd_scripts(const std::vector<std::string>& positional, bool missions_only);

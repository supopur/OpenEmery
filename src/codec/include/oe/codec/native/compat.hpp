#pragma once
// `OpenEmery/compat.toml`: the names and numbers the original engine knows and the game's files
// do not say (model::CompatRules, docs/sim.md "Compatibility rules"). Ours is
// data/engine/OpenEmery/compat.toml, built into the program; a mod's file lies over it key by
// key. Anything wrong inside a file is left out with a warning; the reader does not crash on bad
// input.

#include "oe/core/result.hpp"
#include "oe/model/compat.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::string_view kCompatFile = "OpenEmery/compat.toml";

// Sets on `rules` what `text` sets: each value, each entry of default_transports and
// max_open_events, each list of [lists] and each field of [squad] replaces that one, `collapse`
// replaces all collapses, and everything else stays. Returns the warnings. Fails only on bad
// TOML or a file over 256 KB, and then changes nothing.
Result<std::vector<std::string>> apply_compat(std::string_view text, model::CompatRules& rules);

// The rules of data/engine/OpenEmery/compat.toml, and its text. Anything that sets up a
// simulation without a server (a test) starts from these.
const model::CompatRules& built_in_compat();
std::string_view built_in_compat_text();

} // namespace oe::codec::native

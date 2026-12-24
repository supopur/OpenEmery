#pragma once
// The compatibility rules a server runs with (model::CompatRules, docs/sim.md "Compatibility
// rules"): the built-in ones with every mounted `OpenEmery/compat.toml` over them.

#include "oe/model/compat.hpp"
#include "oe/vfs/vfs.hpp"

#include <functional>
#include <string>

namespace oe::server {

// What is wrong in a mounted file goes to `log`; a file that cannot be read changes nothing.
model::CompatRules load_compat(const vfs::Vfs& vfs, const std::function<void(const std::string&)>& log);

} // namespace oe::server

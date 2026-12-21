#pragma once
// The interface state scripts drive and read (sim::NavigatorState). Scripts run on the
// server's thread; the server replicates the state to its players and takes what their
// interfaces report (docs/multiplayer.md). Shared under a lock: read it with
// navigator_state(), change it with change_navigator().

#include "oe/sim/interface_state.hpp"

#include <functional>

namespace oe::script {

using sim::NavigatorState;

NavigatorState navigator_state();
void change_navigator(const std::function<void(NavigatorState&)>& change);
// Only the host answers mouse queries. Successful orders come from the server.
void report_mouse(float x, float y);
void report_vehicle_order(const std::string& unit, bool targeted);
// Back to the start (a new game).
void reset_navigator();

} // namespace oe::script

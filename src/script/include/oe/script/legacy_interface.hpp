#pragma once
// The current script player's interface, accessed only on the simulation thread.
#include "oe/sim/interface_state.hpp"

#include <functional>

namespace oe::script {

using sim::NavigatorState;

NavigatorState navigator_state();
void change_navigator(const std::function<void(NavigatorState&)>& change);
void report_mouse(float x, float y);
void report_vehicle_order(const std::string& unit, bool targeted);
// Reset the current player only. Outside a host, queries return defaults and writes do nothing.
void reset_navigator();

} // namespace oe::script

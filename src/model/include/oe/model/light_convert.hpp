#pragma once
// A starting point for a light sidecar from a prototype's legacy lights: its flashing blue lights
// become the group stage3 and its special lights the group "special", as step patterns that look
// the same (docs/presentation.md "Lights", "Step 8 spec": Convert).

#include "oe/model/light.hpp"
#include "oe/model/light_setup.hpp"

#include <span>

namespace oe::model {

// `lights`: the prototype's and its parts'. Empty if it has no blue or special light. The blue
// light switch turns stage3 on. Headlights, brake lights and blinkers stay as they are.
LightSetup convert_legacy_lights(std::span<const Light> lights);

} // namespace oe::model

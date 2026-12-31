#pragma once

#include "oe/model/map.hpp"
#include "oe/model/water_surface.hpp"

namespace oe::model {

// Empty widths describe a filled polygon. An open river has two widths
// whose sum is the distance from its centreline to the outer bank.
WaterSurface liquid_surface(const MapEntity& liquid);

} // namespace oe::model

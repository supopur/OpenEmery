#pragma once

#include "oe/model/map.hpp"

namespace oe::codec::legacy {

// Also used for maps converted before the river widths were identified.
void promote_liquid_widths(model::MapEntity& entity);

} // namespace oe::codec::legacy

#pragma once
// The <lights> of a prototype (binary or XML .e4p, read by read_e4p) as model lights. The only
// place that knows the legacy field names and units (docs/formats/e4p.md "Lights",
// docs/legacy/vehicle-lights.md). Attached children carry their own lights in their own space;
// read each child prototype and place its lights with the child's transform.

#include "oe/model/light.hpp"
#include "oe/model/property_tree.hpp"

#include <vector>

namespace oe::codec::legacy {

// `prototype` is the document's <Prototype> node. Every <light> is returned, in file order, also
// ones with nothing to draw. Broken values (not finite, out of range) become defaults; never fails.
std::vector<model::Light> read_lights(const model::PropertyNode& prototype);

} // namespace oe::codec::legacy

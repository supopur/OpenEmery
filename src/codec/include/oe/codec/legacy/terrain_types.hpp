#pragma once
// Specs/terrain.xml: terrain types and the speed of each mover class on them.
// Layout: docs/formats/specs-xml.md.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/terrain_types.hpp"

namespace oe::codec::legacy {

// Reads the terrain types. Classes a type does not list get speed 0; unknown
// class elements and values that are not numbers are ignored.
Result<model::TerrainTypes> read_terrain_types(ByteView data);

} // namespace oe::codec::legacy

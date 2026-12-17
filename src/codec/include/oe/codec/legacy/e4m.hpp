#pragma once
// Maps (.e4m) and their floor textures (.eft). See docs/formats/e4m.md.
//
// Both read into format-free models and write back byte for byte: values whose
// meaning is unknown are kept in the records' `extra` nodes (raw byte blocks as
// lowercase hex strings), so a map read and written unchanged is the same file.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/map.hpp"
#include "oe/model/script_view.hpp"

#include <optional>
#include <vector>

namespace oe::codec::legacy {

// Reads format versions 0x105 and 0x122 to 0x124. Fails on anything the layout
// does not allow; there is no partial result.
Result<model::Map> read_e4m(ByteView data);

// Fails if the map cannot be stored: missing extra values, strings outside
// Windows-1252 where the format has single-byte strings, heights that are not
// on the format's 1/16 grid, decals with more than 65536 vertices.
Result<Bytes> write_e4m(const model::Map& map);

// The map's entry points, decoded from the 44-byte records the map keeps in
// `extra` ("entry_points"). Records that are not finite numbers are left out.
std::vector<model::MapEntryPoint> map_entry_points(const model::Map& map);

// The map's named cameras (docs/formats/e4m.md, "Named cameras"), from the records the map
// keeps in `extra`. Records that are not finite numbers are left out.
std::vector<model::MapCameraView> map_cameras(const model::Map& map);

// The inverses, for the editor: write what map_entry_points() and map_cameras() read back into the
// map's extra values (the "camera" nodes are replaced, other nodes stay).
void set_entry_points(model::Map& map, const std::vector<model::MapEntryPoint>& points);
void set_cameras(model::Map& map, const std::vector<model::MapCameraView>& cameras);
// The camera the map starts with (24 bytes like a named camera, **likely**), without a name.
std::optional<model::MapCameraView> map_start_camera(const model::Map& map);
// Writes it, or leaves the map's as it is for none.
void set_start_camera(model::Map& map, const std::optional<model::MapCameraView>& camera);

Result<model::TerrainTexture> read_eft(ByteView data);

// Tiles must be 512 x 512 BC1.
Result<Bytes> write_eft(const model::TerrainTexture& texture);

} // namespace oe::codec::legacy

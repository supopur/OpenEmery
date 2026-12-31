#pragma once
// OpenEXR pictures (.exr), as Poly Haven, ambientCG and Blender write normal, roughness and height maps.
// Read by OpenEXRCore, every compression including DWAA and DWAB (D-198). Flat scanline files only.

#include "oe/codec/image/image.hpp"

namespace oe::codec::image {

bool is_exr(ByteView data) noexcept;
Result<ImageSize> exr_size(ByteView data);

// To RGBA8. `colour`: the light values become sRGB; false: data, the values as they are. Values outside
// 0..1 are cut. A single channel (Y, R or any other name) fills red, green and blue. While the longer side
// is above `max_side` the picture is halved as it is read, so that a huge one never lies in memory whole.
Result<model::Image> read_exr(ByteView data, bool colour, std::uint32_t max_side = 16384);

} // namespace oe::codec::image

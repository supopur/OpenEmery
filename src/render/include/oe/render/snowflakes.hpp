#pragma once
// The snowflake atlas of the falling snow (docs/presentation.md "Weather", D-124): 8 x 8
// procedural six-fold flakes of 32 x 32 pixels, one byte each (coverage), made by
// tools/gen_snowflakes.py from random parameters (no third-party data). A flake close enough to
// show its shape picks a cell from its hash; the GPU reads the picture as an R8 texture.

#include <cstdint>
#include <span>

namespace oe::render {

inline constexpr std::uint32_t kSnowflakeCells = 8;      // per side
inline constexpr std::uint32_t kSnowflakeCellPixels = 32; // per side
inline constexpr std::uint32_t kSnowflakeAtlasPixels = kSnowflakeCells * kSnowflakeCellPixels;

// kSnowflakeAtlasPixels squared bytes, row by row, the first row at the top.
std::span<const std::uint8_t> snowflake_atlas();
// FNV-1a of those bytes as the generator computed them (the test compares).
std::uint32_t snowflake_atlas_checksum();

} // namespace oe::render

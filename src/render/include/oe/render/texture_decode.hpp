#pragma once
// CPU decoding of GPU texture formats, for GPUs without block-compression support,
// for mipmap generation, and for tests.

#include "oe/core/math.hpp"
#include "oe/model/image.hpp"

#include <optional>
#include "oe/model/texture.hpp"

namespace oe::render {

// Decodes mip level 0 of an RGBA8 or BC1/2/3 texture to RGBA8. BC1 blocks with
// the 3-colour mode give transparent black for index 3, as Direct3D does. Returns
// an empty image for other formats or if the data is too short.
model::Image decode_texture(const model::Texture& texture);

// A blank top level, or a small dummy texture with zero alpha throughout.
bool invisible_placeholder(const model::Texture& texture);

// Both solid artwork and transparent background in the top level, ignoring block padding.
bool has_cutout_artwork(const model::Texture& texture);

// One wrapped diffuse sample in linear RGB, decoding only the addressed BC block.
std::optional<Vec3> ray_texel(const model::Texture& texture, Vec2 uv);
std::optional<Vec3> ray_texel(const model::Image& image, Vec2 uv);
// The alpha of the same sample, 0..1: for the cut-outs of alpha-tested surfaces.
std::optional<float> ray_texel_alpha(const model::Texture& texture, Vec2 uv);
std::optional<float> ray_texel_alpha(const model::Image& image, Vec2 uv);

} // namespace oe::render

#pragma once
// Which mip level of a texture the screen needs (docs/presentation.md "Texture streaming"): the
// renderer keeps only that level and the smaller ones on the GPU.

#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>

namespace oe::render {

// An RGBA8 picture with all its mip levels. Colours are averaged in linear light (the picture is
// sRGB), alpha as it is. An invalid picture gives an empty texture.
model::Texture with_mips(const model::Image& image);

// Does this submesh predominantly sample translucent texels of an RGBA atlas?
bool samples_translucency(const RenderMesh& mesh, const Submesh& submesh, const model::Texture& texture);

// Can an alpha test at one half discard anything of this texture: is a texel of any level below it?
// Much legacy data marks solid surfaces as alpha-tested; without holes they are drawn as opaque.
bool has_cutouts(const model::Texture& texture);

// Model units one repeat of the texture covers on a submesh: sqrt(area / area in UV). 0 if the
// submesh has no area in either.
float texture_world_size(const RenderMesh& mesh, const Submesh& submesh);

// The largest level worth having for a texture of `size` texels (its longer side) when one repeat
// of it covers `pixels` pixels of the screen: level `n` has size >> n texels, at least `pixels`.
std::uint32_t wanted_texture_level(std::uint32_t size, float pixels);

} // namespace oe::render

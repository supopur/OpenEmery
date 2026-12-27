#pragma once
// Picture cards: what a small model on the screen is drawn as. Five flat quads (front, back, left,
// right, top), each with a picture of the model from that side, whatever the model is made of. A
// tree of 400 triangles or a kiosk of 120 is ten triangles then, and a map seen from far above is
// mostly such objects.

#include "oe/model/image.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/mesh.hpp"

#include <functional>
#include <optional>

namespace oe::render {

inline constexpr std::uint32_t kCardPixels = 32; // longest side of a picture

// The small picture that a material's colour is taken from (about 64 pixels a side, sRGB, alpha as
// in the texture); not valid or empty: the material's colour alone.
using CardTexture = std::function<model::Image(std::size_t material)>;

// Adds cards to the levels of a prepared mesh (`mesh.lods`) and returns their picture. Their material
// is the one after the mesh's own: whoever uploads the mesh appends card_material(). Nothing for a
// skinned mesh, one that is drawn with few triangles anyway, or one with nothing solid in it.
std::optional<model::Texture> add_object_cards(RenderMesh& mesh, const CardTexture& texture);

Material card_material(std::uint32_t texture);

} // namespace oe::render

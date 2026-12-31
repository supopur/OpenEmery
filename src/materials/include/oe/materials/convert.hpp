#pragma once
// A material's pictures -> the textures the renderer draws (docs/presentation.md "Material maps").
//
// color:    base colour (sRGB), alpha: opacity.                                       BC7
// surface:  without an emission map: tangent normal X, Y.                             BC5
//           with one: normal X, Y, height, roughness.                                 BC7
// response: without an emission map: occlusion, roughness, metallic, height.          BC7
//           with one: metallic, occlusion, emission, dielectric F0.                   BC7
//
// The format of `surface` therefore says which layout a set has. Normals here always have +Y up (OpenGL)
// and roughness is never gloss. Values of the material (sliders) are not baked in: the renderer applies
// them, so moving one needs no new textures.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/image.hpp"
#include "oe/model/surface_material.hpp"
#include "oe/model/texture.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace oe::materials {

using FileReader = std::function<Result<Bytes>(const std::string& path)>;
// Reads another material, whole (codec::native::read_material): the layers of a layered one.
using MaterialLookup = std::function<Result<model::SurfaceMaterial>(const std::string& path)>;

inline constexpr std::uint32_t kMaxSourceSide = 16384; // larger pictures are refused from their header
inline constexpr std::uint32_t kPixelsPerMetre = 512;  // what a picture laid on the ground can show
inline constexpr std::uint32_t kMinSide = 512, kUsualSide = 4096, kMaxSide = 8192;

struct TextureSet {
    std::optional<model::Texture> color, surface, response; // with all their mips
    std::vector<std::string> warnings;                      // maps left out, and why
    std::uint32_t source_side = 0;                          // the longest side of the pictures read
    std::uint64_t bytes() const;
};

// The longest side worth making of pictures of `source_side`: the material's own `resolution`, else what
// one repeat can show (`size_m`), a power of two between kMinSide and kUsualSide, never larger than the
// picture. `world_size_m` > 0: one repeat covers this much on the models that use it, instead of size_m.
std::uint32_t target_side(const model::SurfaceMaterial& material, std::uint32_t source_side,
                          float world_size_m = 0);

// Reads, shrinks, packs and compresses. Only one conversion runs at a time in a program, so that the
// pictures of several large materials never lie in memory together. A map that is missing or broken is
// left out with a warning; an error means that nothing could be made. `max_side`: a further limit.
// `compress` false: RGBA8, for a quick preview (surface then has 4 channels: layout by has_emission).
Result<TextureSet> convert(const model::SurfaceMaterial& material, const FileReader& read,
                           const MaterialLookup& lookup = {}, std::uint32_t max_side = kMaxSide,
                           float world_size_m = 0, bool compress = true);

// Changes whenever the textures would: the pictures' bytes, what of the material they depend on, and the
// converter's version. For the names of cached files. Empty if a file cannot be read.
std::string fingerprint(const model::SurfaceMaterial& material, const FileReader& read,
                        const MaterialLookup& lookup = {}, float world_size_m = 0);

// Which of the two layouts above convert() makes of this material.
bool emissive_layout(const model::SurfaceMaterial& material);
// The values the renderer applies on top of the textures. Those of a material with layers are in its
// textures already, each layer has its own: what is left of them is neutral.
model::SurfaceMaterial drawn_values(const model::SurfaceMaterial& material);

enum class Part : std::uint8_t { Color, Surface, Response };
// Where a baked mod has them: "Materials/a.oemat.toml" -> "Materials/a.oemat.baked/color.dds". The game
// uses them if the material's own file is not from a mod further up.
std::string baked_file(const std::string& material, Part part);

// A picture of any format a material may name (EXR, PNG, JPEG, TGA, BMP, DDS) as RGBA8, halved while it is
// larger than `max_side`; refused above kMaxSourceSide. `colour` matters to EXR only.
Result<model::Image> read_picture(ByteView data, bool colour, std::uint32_t max_side);

} // namespace oe::materials

#pragma once
// What turns a model::Mesh and its textures into the RenderMesh the renderer gets: the rules that
// give each material its alpha and shading, and the stored form of prepare_mesh's result
// (`<model>.oelod`, docs/formats/oemod.md). The asset loader and `oe-tool mod-bake` share both, so
// that the bake computes what the loader would.

#include "oe/core/bytes.hpp"
#include "oe/model/mesh.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/mesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oe::render {

// The paths a model's texture reference is looked for under, best first: a virtual path, relative
// to the model's folder, the bare file name there and in "basedata" (each as written), then each of
// those with the other image extensions. Bare names may also be shared one directory up.
// Empty for no reference ("" or "0").
std::vector<std::string> model_texture_candidates(const std::string& model_path, const std::string& reference);

// Beside the resolved texture, independent of its own extension. Shared with the mod exporter.
inline constexpr const char* kReflectionMaskExtensions[] = {
    ".png", ".dds", ".tga", ".jpg", ".jpeg", ".bmp", ".gif", ".psd", ".hdr", ".pic", ".pgm", ".ppm", ".pnm"};

// What the rules need to know about each material's texture. Asked only when needed.
class MaterialTextures {
  public:
    virtual ~MaterialTextures() = default;
    // It has a texture that loads (false: none referenced, missing or broken).
    virtual bool usable(std::size_t material) const = 0;
    // An alpha test at one half can discard something of it (has_cutouts).
    virtual bool cut_out(std::size_t material) const = 0;
    virtual bool invisible(std::size_t material) const = 0;
    virtual bool shine_mask(std::size_t material) const = 0; // carries_shine_mask
    virtual bool reflection_mask(std::size_t) const { return false; } // separate mask, alpha stays opacity
    virtual const model::Texture* pixels(std::size_t material) const = 0; // for glass inference
};

// Sets alpha, matte, reflective and glass of `mesh.materials` (from build_render_mesh of `source`).
// `reflective`: AlphaReflection uses texture alpha for shine unless a separate mask supplies it.
// Mixed surfaces gain a glass submesh. Returns the source slots of the appended materials, in order.
std::vector<std::uint32_t> apply_material_rules(const model::Mesh& source, RenderMesh& mesh, bool reflective,
                                                const MaterialTextures& textures);

// Raise when order_mesh, the levels of detail (mesh_lod.cpp, mesh_simplify.cpp) or their tuning
// constants change: stored results of the old version are then computed again.
inline constexpr std::uint32_t kPrepareVersion = 1;

using MeshHash = std::array<std::uint8_t, 16>;

// Whether prepare_mesh's result of this mesh can be stored: static geometry, not skinned. (A
// morph-animated mesh must not be prepared at all; the caller knows that.)
bool prepared_mesh_storable(const RenderMesh& mesh);

// Of everything prepare_mesh reads: the vertices, indices, submeshes, each material's alpha and
// shading, allow_lod, the level table and kPrepareVersion.
MeshHash hash_prepare_inputs(const RenderMesh& mesh);

// Adds the result (`prepared`, with its lods) of a mesh with the input hash `hash` to a `.oelod` file
// (an empty `file` is started). One file can hold a model's variants. Nothing is added without lods.
void append_prepared_mesh(Bytes& file, const MeshHash& hash, const RenderMesh& prepared);

// Replaces mesh's vertices, indices, submeshes and lods by the stored result for `hash`. False, with
// `mesh` untouched, if there is none or anything about the file is wrong.
bool read_prepared_mesh(ByteView file, const MeshHash& hash, RenderMesh& mesh);

} // namespace oe::render

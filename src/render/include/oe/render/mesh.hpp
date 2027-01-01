#pragma once
// RenderMesh: geometry laid out for drawing, independent of any GPU API.
//
// Triangles are grouped into submeshes, one per material, so a renderer draws a
// mesh with one call per material. Vertex i of a RenderMesh built from a
// model::Mesh is vertex i of that mesh, so animation can rewrite vertices in place.

#include "oe/core/math.hpp"
#include "oe/model/mesh.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace oe::render {

// One vertex as the GPU reads it (36 bytes).
struct Vertex {
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    // RGBA8, R in the lowest byte (bytes R G B A in memory on little-endian machines).
    std::uint32_t color = 0xffffffff;
};
static_assert(sizeof(Vertex) == 36);

// Vertex of a skinned mesh, skinned on the GPU (128 bytes). Following the mesh
// model (decision D-011) every influence carries the vertex in its bone's space;
// the posed position is sum(weight * bone_transform * position). At most four
// influences, weights summing to 1. A vertex without influences has all weights 0
// and its model-space position and normal in influence 0.
struct SkinnedVertex {
    Vec4 influence[4]; // xyz: position in the bone's space; w: weight
    Vec3 normal[4];    // normal in the bone's space
    std::uint8_t bones[4] = {};
    Vec2 uv;
    std::uint32_t color = 0xffffffff; // as Vertex::color
};
static_assert(sizeof(SkinnedVertex) == 128);

inline constexpr std::uint32_t kMaxSkinInfluences = 4;
inline constexpr std::uint32_t kMaxSkinBones = 256;

inline constexpr std::uint32_t kNoTexture = 0xffffffff;

enum class AlphaMode : std::uint8_t {
    Opaque, // alpha ignored
    Test,   // pixels with alpha below one half are discarded
    Blend,  // drawn after opaque geometry, without writing depth
};

// How a surface is shaded.
enum class Shading : std::uint8_t {
    Surface, // textured and lit (or unlit), lighting.glsl
    Glass,   // Blend at the surface depth, independent of the decal setting
    Water,   // the water shader (water.frag): waves, Fresnel, sky, sun, depth from the terrain
    Detail,  // with AlphaMode::Blend: a detail texture multiplied onto what is under it, twice
             // the texture's color (mid grey changes nothing), faded by the vertex alpha
    Modulate, // as Detail, but multiplied once: white changes nothing, all else darkens
};

// What a surface looks like, independent of the source format: legacy material
// data (texture, SRF flags) is mapped to this, not to the original's shaders. New
// properties (normal maps, roughness, emissive) are added here as lighting grows.
// The values of an editor material (model::SurfaceMaterial), as the shaders take them. Colours are linear.
struct SurfaceValues {
    float roughness_min = 0.5f, roughness_max = 0.5f; // what 0 and 1 of the roughness map mean
    float metallic = 0, occlusion = 1, normal_strength = 1;
    float height_level = 0.5f;
    float depth = 0; // from the lowest to the highest point, in repeats of the texture; 0: no parallax
    float f0 = 0.04f;
    Vec3 emission{};
    float coat = 0, coat_roughness = 0.1f, flakes = 0;
    float translucency = 0;
    float absorbs = 0.5f;    // how much rain darkens it
    float edge_blend = 0;    // overlays: their soft border follows the height
    float cutoff = 0.5f;     // of an alpha test
    std::uint8_t break_up = 0; // model::BreakUp
    bool emissive_layout = false; // the maps' second layout (materials/convert.hpp)
    bool operator==(const SurfaceValues&) const = default;
};

struct MaterialMaps {
    std::uint32_t surface = kNoTexture;  // tangent XY, height, roughness
    std::uint32_t response = kNoTexture; // metallic, occlusion, emission, dielectric F0
    Vec4 uv{1, 1, 0, 0}; // scale, offset into a whole-map texture
    float relief = 2;      // parallax depth of the surface map's height, in its texels (0: none)
    bool clamp_uv = false; // the mesh UVs are one tile (a floor chunk): parallax must not leave it
    // An editor material: `values` apply, and the maps (if any) have the layouts of materials/convert.hpp
    // instead of the one above.
    bool ground = false; // an editor material laid on the terrain: holds puddles, hides what is under it
    // Ground: opaque everywhere, so nothing beneath it need be drawn (OverlayBatcher sorts such triangles out).
    bool solid = false;
    std::uint8_t order = 0; // among overlays of one layer: the higher lies on top
    bool pbr = false;
    bool reflection_mask = false; // surface holds a standalone shine mask instead of normal/height data
    SurfaceValues values{};
    // Does drawing it need the full surface shaders?
    bool used() const { return pbr || (surface != kNoTexture && !reflection_mask) || response != kNoTexture; }
};

struct Material {
    std::uint32_t texture = kNoTexture; // handle given by the renderer; kNoTexture draws untextured
    AlphaMode alpha = AlphaMode::Opaque;
    bool unlit = false;     // drawn with its own color, without lighting
    // The reflection picture is added where the shine mask is set (hi-vis clothing, signs).
    // The mask comes from texture alpha unless maps.reflection_mask supplies it separately.
    bool reflective = false;
    Vec4 color{1, 1, 1, 1}; // linear; multiplies the texture
    Shading shading = Shading::Surface;
    std::uint8_t layer = 0; // Blend: overlays are drawn in increasing layer order
    // Water: texture scroll of its two layers, texture repeats per second (x, y and z, w).
    Vec4 scroll{};
    MaterialMaps maps{};
    // Opaque, but the data marks it alpha-tested (its texture has no holes): it keeps the look of
    // alpha-tested surfaces, which hold no puddles and are never taken for glass or paint.
    bool matte = false;
    // The texture is one tile whose neighbour is another texture (a floor chunk): sampling stops at
    // its edge. Repeating would blend in the tile's opposite side and draw a line along the border.
    bool clamp_texture = false;
};

struct Submesh {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::uint32_t material = 0; // index into RenderMesh::materials
};

struct MeshLods;

struct RenderMesh {
    std::vector<Vertex> vertices; // for skinned meshes: posed in the bind pose, or as stored
    // Non-empty for meshes skinned on the GPU: one entry per entry of `vertices`.
    std::vector<SkinnedVertex> skinned_vertices;
    std::vector<std::uint32_t> indices; // triangle list
    std::vector<Submesh> submeshes;
    std::vector<Material> materials;
    Aabb bounds;
    bool allow_lod = false; // only self-contained models; ground has levels of its own (terrain_lod.hpp)
    // Set by prepare_mesh (mesh_lod.hpp), on a loader's thread: the renderer then does neither the ordering
    // nor the levels again. Whoever changes the vertices, indices or submeshes afterwards clears it.
    std::shared_ptr<const MeshLods> lods;
    bool ground = false; // Terrain, road surfaces, building floors and map overlays form the ground pass.
};

// Two-sided triangle hit on a rigid instance. Returns limit when the ray misses.
float ray_mesh(Vec3 origin, Vec3 direction, const RenderMesh& mesh, const Mat4& world, float limit);

// Copies the geometry of a mesh and groups its triangles by material. Materials
// are created with default values (one per mesh material); the caller assigns
// textures. Triangles with an invalid vertex or material index are dropped.
// Vertex colors of the mesh (0xAARRGGBB) are converted to Vertex::color.
RenderMesh build_render_mesh(const model::Mesh& mesh);

// GPU skinning data for a skinned mesh: per vertex the (up to) four strongest
// influences with valid bones, weights renormalized. Empty if the mesh has no
// skin or more than kMaxSkinBones bones. `truncated` counts vertices that had
// more than four influences.
std::vector<SkinnedVertex> build_skinned_vertices(const model::Mesh& mesh, std::size_t* truncated = nullptr);

// Bounds of the vertex positions; an empty mesh gives a zero box.
Aabb compute_bounds(const std::vector<Vertex>& vertices);

} // namespace oe::render

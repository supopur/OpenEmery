#pragma once
// RenderMesh: geometry laid out for drawing, independent of any GPU API.
//
// Triangles are grouped into submeshes, one per material, so a renderer draws a
// mesh with one call per material. Vertex i of a RenderMesh built from a
// model::Mesh is vertex i of that mesh, so animation can rewrite vertices in place.

#include "oe/core/math.hpp"
#include "oe/model/mesh.hpp"

#include <cstdint>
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

inline constexpr std::uint32_t kNoTexture = 0xffffffff;

enum class AlphaMode : std::uint8_t {
    Opaque, // alpha ignored
    Test,   // pixels with alpha below one half are discarded
};

struct Material {
    std::uint32_t texture = kNoTexture; // handle given by the renderer; kNoTexture draws untextured
    AlphaMode alpha = AlphaMode::Opaque;
    Vec4 color{1, 1, 1, 1}; // multiplies the texture
};

struct Submesh {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::uint32_t material = 0; // index into RenderMesh::materials
};

struct RenderMesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices; // triangle list
    std::vector<Submesh> submeshes;
    std::vector<Material> materials;
    Aabb bounds;
};

// Copies the geometry of a mesh and groups its triangles by material. Materials
// are created with default values (one per mesh material); the caller assigns
// textures. Triangles with an invalid vertex or material index are dropped.
// Vertex colors of the mesh (0xAARRGGBB) are converted to Vertex::color.
RenderMesh build_render_mesh(const model::Mesh& mesh);

// Bounds of the vertex positions; an empty mesh gives a zero box.
Aabb compute_bounds(const std::vector<Vertex>& vertices);

} // namespace oe::render

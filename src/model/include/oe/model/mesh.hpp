#pragma once
// Mesh: triangles with materials, optional skinning and morph (vertex) animation.
//
// Units are game units (the original data's model units), Z up. Indices are 0-based.

#include "oe/core/math.hpp"
#include "oe/model/property_tree.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

struct MeshMaterial {
    std::string name;
    // Texture as referenced by the source, unresolved (may be a bare file name,
    // a relative path or a "mod:" path; resolution is the asset layer's job).
    std::string texture;
    // Source values whose meaning is not established yet, kept so that nothing is
    // lost. Keys are chosen by the codec; see the format docs.
    PropertyNode extra;

    bool operator==(const MeshMaterial&) const = default;
};

struct MeshVertex {
    Vec3 position;
    Vec3 normal; // unit length, or zero if the source had none
    Vec2 uv;

    bool operator==(const MeshVertex&) const = default;
};

struct MeshTriangle {
    std::array<std::uint32_t, 3> vertices{};
    std::uint32_t material = 0;

    bool operator==(const MeshTriangle&) const = default;
};

struct MeshBone {
    std::string name;
    std::int32_t parent = -1; // index into Mesh::bones, -1 for a root
    Aabb local_bounds;        // in the bone's own space
    Mat4 transform;           // as stored; identity in all known data

    bool operator==(const MeshBone&) const = default;
};

// One bone's influence on a vertex. The vertex position and normal are given in
// that bone's local space: the skinned position is the sum over influences of
// weight * (bone pose * local_position). There is no separate bind pose.
struct SkinInfluence {
    std::uint32_t bone = 0;
    float weight = 0;
    Vec3 local_position;
    Vec3 local_normal;

    bool operator==(const SkinInfluence&) const = default;
};

// Sparse vertex pose in one key of a morph animation.
struct MorphVertex {
    std::uint32_t vertex = 0;
    Vec3 position_offset; // added to the vertex's rest position
    Vec3 normal;          // replaces the rest normal

    bool operator==(const MorphVertex&) const = default;
};

struct MorphKey {
    std::uint32_t duration_ms = 0;
    std::vector<MorphVertex> vertices; // vertices not listed keep their rest pose

    bool operator==(const MorphKey&) const = default;
};

struct MorphAnimation {
    std::string name;
    std::vector<MorphKey> keys;

    bool operator==(const MorphAnimation&) const = default;
};

// One occurrence of a mesh in scene order. Vertices already include its node transform.
struct MeshNode {
    std::string name;
    Vec3 origin{};
    std::uint32_t first = 0, count = 0; // range in Mesh::triangles
    bool operator==(const MeshNode&) const = default;
};

struct Mesh {
    std::vector<MeshMaterial> materials;
    std::vector<MeshVertex> vertices;
    std::vector<MeshTriangle> triangles;

    // Skinning: empty for rigid meshes. If present, skin[i] lists the influences
    // of vertices[i] (first influence = the vertex's primary bone, whose local
    // position also appears in vertices[i].position).
    std::vector<MeshBone> bones;
    std::vector<std::vector<SkinInfluence>> skin;

    std::vector<MorphAnimation> morph_animations;
    // Per-vertex colors, packed 0xAARRGGBB; empty if the source has none.
    std::vector<std::uint32_t> vertex_colors;

    Aabb bounds; // in model space, also for skinned meshes (rest pose)
    Vec3 sphere_center;
    float sphere_radius = 0;

    // Free-form information from the source (exporter name, options).
    PropertyNode metadata;
    std::vector<MeshNode> nodes{}; // empty for models without separate objects

    bool operator==(const Mesh&) const = default;
};

} // namespace oe::model

#pragma once
// Posing meshes: skeletal clips and morph (vertex) animations, on the CPU. The GPU
// skins with the bone transforms computed here (see SkinnedVertex in mesh.hpp);
// skin() is the CPU reference, used for bounds and tests.
//
// Skinning follows the mesh model (decision D-011): every influence of a vertex
// stores the vertex in its bone's space, so the posed vertex is
// sum(weight * bone_world * local_position). No inverse bind matrices are needed.

#include "oe/model/animation.hpp"
#include "oe/model/mesh.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

// For every bone of the skeleton, the index of the clip track with the same name
// (ASCII case-insensitive), or -1.
std::vector<int> match_tracks(const std::vector<model::MeshBone>& bones, const model::AnimationClip& clip);

// Length of a clip in milliseconds (time of its last key).
double clip_duration_ms(const model::AnimationClip& clip);

// Parent-relative transforms of every bone at `time_ms`, interpolating between keys.
// Bones without a track (-1 in `track_of_bone`) keep their value in `local`, which
// must have one entry per bone. Times outside the clip are clamped.
void sample_clip(const model::AnimationClip& clip, std::span<const int> track_of_bone, double time_ms,
                 std::vector<Mat4>& local);

// Model-space transforms from parent-relative ones: world[b] = world[parent] * local[b].
std::vector<Mat4> bone_world_transforms(const std::vector<model::MeshBone>& bones,
                                        std::span<const Mat4> local);

// The bones ordered so that every parent comes before its children; computed once
// per skeleton for pose_bones. Bones in a parent cycle (broken data) count as roots.
std::vector<std::uint32_t> bone_order(const std::vector<model::MeshBone>& bones);
// bone_world_transforms without allocating once `done` (scratch) has grown:
// `world` must have one entry per bone.
void pose_bones(const std::vector<model::MeshBone>& bones, std::span<const std::uint32_t> order,
                std::span<const Mat4> local, std::span<Mat4> world, std::vector<std::uint8_t>& done);

// Writes posed positions and normals of a skinned mesh into `vertices` (one per
// mesh vertex). Vertices without influences are left unchanged.
void skin(const model::Mesh& mesh, std::span<const Mat4> bone_world, std::vector<Vertex>& vertices);

// Length of a morph animation in milliseconds (sum of its key durations).
double morph_duration_ms(const model::MorphAnimation& animation);

// Writes the vertices of a morph animation at `time_ms` (wrapping around the
// animation's length) into `vertices`, starting from the mesh's rest pose.
void apply_morph(const model::Mesh& mesh, const model::MorphAnimation& animation, double time_ms,
                 std::vector<Vertex>& vertices);

// The same without allocating once `scratch` has grown (for every frame).
struct MorphScratch {
    std::vector<Vec3> offset;
    std::vector<std::uint8_t> touched;
};
void apply_morph(const model::Mesh& mesh, const model::MorphAnimation& animation, double time_ms,
                 std::vector<Vertex>& vertices, MorphScratch& scratch);

} // namespace oe::render

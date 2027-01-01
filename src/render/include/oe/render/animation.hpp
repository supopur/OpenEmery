#pragma once
// Posing meshes: skeletal clips and morph (vertex) animations, on the CPU. The GPU
// skins with the bone transforms computed here (see SkinnedVertex in mesh.hpp);
// skin() is the CPU reference, used for bounds and tests.
//
// Skinning follows the mesh model (decision D-011): every influence of a vertex
// stores the vertex in its bone's space, so the posed vertex is
// sum(weight * bone_world * local_position). No inverse bind matrices are needed.

#include "oe/model/animation.hpp"
#include "oe/model/compat.hpp"
#include "oe/model/mesh.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace oe::render {

// Uniform samples of one part's transform relative to its rest pose in prototype space.
struct PartKey {
    Mat4 rigid;
    Vec3 scale{1, 1, 1};
};
struct PartTrack {
    std::string channel;
    std::vector<PartKey> keys;
    // Rotate into the local scale axes before applying the sampled transform.
    Mat4 to_local;
    Mat4 sample(float phase) const;
};
Mat4 sample_part(std::span<const PartKey> keys, float phase);

// A roof monitor swivels around its mount. The target is in vehicle space, or
// absent to return to the rest pose. Keep yaw (radians) between frames.
Mat4 turn_monitor(const Mat4& mount, std::optional<Vec3> target, float dt, float& yaw);
Vec3 monitor_tip(std::span<const Vertex> vertices);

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

// Index of the bone of this name (ASCII case ignored), or -1.
int find_bone(const std::vector<model::MeshBone>& bones, std::string_view name);

// The upper body of a person skeleton, one entry per bone (1: upper body): `spine_2` and every bone
// under it (neck, head, clavicles, arms, hands). In the shared person skeleton the thighs hang under
// `spine_1`, so the pelvis, spine_1 and the legs stay with the base clip. All 0 without a spine_2.
// Computed once per skeleton.
std::vector<std::uint8_t> upper_body_mask(const std::vector<model::MeshBone>& bones);

// Layers an upper-body pose over a base pose (parent-relative transforms of one skeleton, one entry
// per bone; docs/legacy/animations.md "Layering"). The bones of `mask` take `upper`'s transforms,
// except the roots of the mask (spine_2): their orientation in model space is `upper`'s, turned by
// `yaw` radians about +Z (to point at a target), and their place is where `base` puts them. So a
// torso aiming in a kneeling clip sits upright on a walking pelvis. `upper` may be `base` itself
// (only the turn). Writes into `base`; allocates nothing. Cost: a few 4x4 products per mask root.
void layer_upper_body(const std::vector<model::MeshBone>& bones, std::span<const std::uint8_t> mask,
                      std::span<const Mat4> upper, float yaw, std::span<Mat4> base);

// Cross-fades two poses bone by bone (rotation by slerp, translation by lerp): `to` becomes
// from * (1 - t) + to * t. For a short blend when a person's clip changes.
void blend_poses(std::span<const Mat4> from, float t, std::span<Mat4> to);

// Writes posed positions and normals of a skinned mesh into `vertices` (one per
// mesh vertex). Vertices without influences are left unchanged.
void skin(const model::Mesh& mesh, std::span<const Mat4> bone_world, std::vector<Vertex>& vertices);

// Length of a morph animation in milliseconds (sum of its key durations).
double morph_duration_ms(const model::MorphAnimation& animation);

// Switchable children (child ID >= 0) follow their parent even when named.
// Other named attachments have independent timelines except for flight rotors.
bool follows_object_animation(const model::Mesh& mesh, bool named_attachment,
                              const model::RotorAnimations& rotor = {}, std::int64_t child = -1);

// Scene instances share a bounded set of mesh poses for each clip. A looping
// clip includes the final transition to the first key. A one-shot holds the last.
struct MorphPose {
    int cache_key;
    double time_ms;
};
MorphPose morph_pose_sample(const model::MorphAnimation& clip, double phase, bool loop);

// Writes the vertices of a morph animation at `time_ms` (wrapping around the
// animation's length) into `vertices`, starting from the mesh's rest pose.
void apply_morph(const model::Mesh& mesh, const model::MorphAnimation& animation, double time_ms,
                 std::vector<Vertex>& vertices);

// The same without allocating once `scratch` has grown (for every frame).
struct MorphScratch {
    std::vector<Vec3> offset, normal;
    std::vector<std::uint8_t> touched;
};
void apply_morph(const model::Mesh& mesh, const model::MorphAnimation& animation, double time_ms,
                 std::vector<Vertex>& vertices, MorphScratch& scratch);

} // namespace oe::render

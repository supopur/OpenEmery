#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <numbers>
#include <utility>
#include <vector>

using namespace oe;
using namespace oe::render;

TEST_CASE("object animation follows named rotors but leaves doors independent") {
    model::Mesh mesh;
    auto& clip = mesh.morph_animations.emplace_back();
    clip.name = "open";
    clip.keys.emplace_back();
    CHECK(follows_object_animation(mesh, false));
    CHECK_FALSE(follows_object_animation(mesh, true));
    clip.name = "Fly";
    CHECK(follows_object_animation(mesh, true));
    clip.keys.clear();
    CHECK_FALSE(follows_object_animation(mesh, true));
}

TEST_CASE("a named roll-off container follows the truck's animation") {
    model::Mesh mesh;
    auto& clip = mesh.morph_animations.emplace_back();
    clip.name = "wlf_ab";
    clip.keys.emplace_back();
    CHECK(follows_object_animation(mesh, true, {}, 73346));
    CHECK_FALSE(follows_object_animation(mesh, true, {}, -1));
}

namespace {

bool near(Vec3 a, Vec3 b, float eps = 1e-4f) {
    return length(a - b) < eps;
}

model::Mesh two_bone_mesh() {
    model::Mesh m;
    // Bone 1 is stored before its parent, bone 0 (the original data allows any order).
    m.bones.resize(2);
    m.bones[0] = {"Child", 1, {}, {}};
    m.bones[1] = {"ROOT", -1, {}, {}};
    m.vertices.resize(2);
    m.skin.resize(2);
    // Vertex 0: one unit along X of the child bone. Vertex 1: half root, half child.
    m.skin[0] = {{0, 1.0f, {1, 0, 0}, {0, 0, 1}}};
    m.skin[1] = {{1, 0.5f, {0, 0, 2}, {0, 0, 1}}, {0, 0.5f, {0, 0, 0}, {0, 0, 1}}};
    return m;
}

model::AnimationClip clip_with_two_keys() {
    model::AnimationClip c;
    c.name = "move";
    c.key_times_ms = {0, 100};
    c.key_bounds.resize(2);
    c.tracks.resize(2);
    c.tracks[0].bone = "root";
    c.tracks[0].local_transforms = {translation({0, 0, 0}), translation({10, 0, 0})};
    c.tracks[1].bone = "child";
    c.tracks[1].local_transforms = {translation({0, 0, 5}), translation({0, 0, 5})};
    return c;
}

} // namespace

TEST_CASE("vehicle monitor turns about its mount and returns by the shortest arc") {
    const std::vector<Vertex> mesh{{{0, 0, 0}, {}, {}}, {{60, -3, 10}, {}, {}}, {{60, 3, 20}, {}, {}}};
    const Vec3 tip = monitor_tip(mesh);
    CHECK(near(tip, {60, 0, 15}));
    const Vec3 pivot{23, 10, 126};
    const Mat4 mount = translation(pivot);
    float yaw = 0;
    const auto side = pivot + Vec3{0, 2400, 0};
    Mat4 pose = turn_monitor(mount, side, 0.125f, yaw);
    CHECK(yaw == doctest::Approx(std::numbers::pi_v<float> / 4));
    pose = turn_monitor(mount, side, 0.125f, yaw);
    CHECK(near(transform_point(pose, {}), pivot));
    CHECK(near(transform_point(pose, tip), {23, 70, 141}));
    yaw = 3.1f;
    pose = turn_monitor(mount, pivot + Vec3{-100, -5, 0}, 0.02f, yaw);
    CHECK(transform_direction(pose, {1, 0, 0}).y < 0);
    pose = turn_monitor(mount, std::nullopt, 0.5f, yaw);
    CHECK(near(transform_point(pose, tip), pivot + tip));
}

TEST_CASE("tracks match bones by name, ignoring case") {
    const auto mesh = two_bone_mesh();
    const auto clip = clip_with_two_keys();
    const auto tracks = match_tracks(mesh.bones, clip);
    CHECK(tracks == std::vector<int>{1, 0});
    model::AnimationClip other;
    other.tracks.push_back({"tail", {}});
    CHECK(match_tracks(mesh.bones, other) == std::vector<int>{-1, -1});
}

TEST_CASE("clips interpolate between keys and pose a skinned mesh") {
    const auto mesh = two_bone_mesh();
    const auto clip = clip_with_two_keys();
    const auto tracks = match_tracks(mesh.bones, clip);
    CHECK(clip_duration_ms(clip) == 100);

    std::vector<Mat4> local(2);
    sample_clip(clip, tracks, 50, local);
    const auto world = bone_world_transforms(mesh.bones, local);
    CHECK(near(transform_point(world[1], {}), {5, 0, 0}));
    CHECK(near(transform_point(world[0], {}), {5, 0, 5})); // child = root * local

    std::vector<Vertex> v(2);
    skin(mesh, world, v);
    CHECK(near(v[0].position, {6, 0, 5}));
    CHECK(near(v[1].position, {5, 0, 3.5f})); // (5,0,2) and (5,0,5) averaged
    CHECK(near(v[0].normal, {0, 0, 1}));

    // Past the end the last key holds.
    sample_clip(clip, tracks, 1000, local);
    CHECK(near(transform_point(local[1], {}), {10, 0, 0}));
}

TEST_CASE("bone hierarchies with cycles do not hang") {
    std::vector<model::MeshBone> bones(2);
    bones[0].parent = 1;
    bones[1].parent = 0;
    std::vector<Mat4> local = {translation({1, 0, 0}), translation({0, 1, 0})};
    const auto world = bone_world_transforms(bones, local);
    CHECK(world.size() == 2);
}

TEST_CASE("rotor poses loop through the last transition while shutdown holds the last key") {
    model::MorphAnimation clip;
    CHECK(morph_pose_sample(clip, 4, true).time_ms == 0);
    clip.keys.resize(2);
    clip.keys[0].duration_ms = 300;
    clip.keys[1].duration_ms = 100;
    const auto flight = morph_pose_sample(clip, 0.95, true);
    CHECK(flight.time_ms == doctest::Approx(380));
    CHECK(morph_pose_sample(clip, 1.95, true).cache_key == flight.cache_key);
    CHECK(morph_pose_sample(clip, 2, true).time_ms == 0);
    CHECK(morph_pose_sample(clip, 5, false).time_ms == 300);
    CHECK(morph_pose_sample(clip, 0, true).cache_key != morph_pose_sample(clip, 0, false).cache_key);
}

TEST_CASE("long one-shot morphs move in steps shorter than a frame") {
    model::MorphAnimation clip;
    clip.keys.resize(3);
    clip.keys[0].duration_ms = 7000;
    clip.keys[1].duration_ms = 1000;
    clip.keys[2].duration_ms = 100;
    double last = 0;
    for (int i = 1; i <= 480; ++i) { // 60 pictures a second for its 8 s
        const double at = morph_pose_sample(clip, i / 480.0, false).time_ms;
        CHECK(at > last);
        CHECK(at - last < 26);
        last = at;
    }
    CHECK(last == 8000);
}

TEST_CASE("morph animations turn normals between keys") {
    model::Mesh m;
    m.vertices.resize(1);
    m.vertices[0].normal = {0, 0, 1};
    model::MorphAnimation a;
    a.keys.resize(2);
    a.keys[0].duration_ms = 100;
    a.keys[0].vertices = {{0, {0, 0, 0}, {0, 0, 1}}};
    a.keys[1].duration_ms = 100;
    a.keys[1].vertices = {{0, {0, 0, 0}, {1, 0, 0}}};
    std::vector<Vertex> v(1);
    apply_morph(m, a, 50, v);
    CHECK(near(v[0].normal, {0.70711f, 0, 0.70711f}));
}

TEST_CASE("morph animations blend sparse offsets between keys") {
    model::Mesh m;
    m.vertices.resize(2);
    m.vertices[0].position = {1, 0, 0};
    m.vertices[1].position = {0, 1, 0};
    model::MorphAnimation a;
    a.name = "wave";
    a.keys.resize(2);
    a.keys[0].duration_ms = 100;
    a.keys[0].vertices = {{0, {0, 0, 2}, {0, 0, 1}}};
    a.keys[1].duration_ms = 100;
    a.keys[1].vertices = {};
    CHECK(morph_duration_ms(a) == 200);
    std::vector<Vertex> v(2);
    apply_morph(m, a, 50, v);
    CHECK(near(v[0].position, {1, 0, 1}));
    CHECK(near(v[1].position, {0, 1, 0}));
    apply_morph(m, a, 250, v); // wraps: key 0 at 50 ms again
    CHECK(near(v[0].position, {1, 0, 1}));
}

namespace {

// The shared person skeleton's hierarchy (Models/Persons/*.v3o): the thighs hang under spine_1,
// the clavicles under the neck.
std::vector<model::MeshBone> person_bones() {
    const std::pair<const char*, int> list[] = {
        {"anchor", -1},     {"pelvis", 0},      {"spine_1", 1},     {"spine_2", 2},   {"thigh_l", 2},
        {"thigh_r", 2},     {"neck", 3},        {"clavicle_l", 6},  {"clavicle_r", 6}, {"head", 6},
        {"upperarm_l", 7},  {"forearm_l", 10},  {"hand_l", 11},     {"upperarm_r", 8}, {"forearm_r", 13},
        {"hand_r", 14},     {"calf_l", 4},      {"foot_l", 16},     {"calf_r", 5},    {"foot_r", 18},
    };
    std::vector<model::MeshBone> bones;
    for (const auto& [name, parent] : list) {
        bones.push_back({name, parent, {}, {}});
    }
    return bones;
}

Vec3 x_axis(const Mat4& m) {
    return {m.m[0][0], m.m[1][0], m.m[2][0]};
}

} // namespace

TEST_CASE("the upper body is spine_2 and what hangs under it") {
    const auto bones = person_bones();
    CHECK(find_bone(bones, "HAND_R") == 15);
    CHECK(find_bone(bones, "tail") == -1);
    const auto mask = upper_body_mask(bones);
    REQUIRE(mask.size() == bones.size());
    for (const char* upper : {"spine_2", "neck", "head", "clavicle_r", "hand_r", "hand_l"}) {
        CHECK(mask[static_cast<std::size_t>(find_bone(bones, upper))] == 1);
    }
    for (const char* lower : {"anchor", "pelvis", "spine_1", "thigh_l", "calf_r", "foot_l"}) {
        CHECK(mask[static_cast<std::size_t>(find_bone(bones, lower))] == 0);
    }
    std::vector<model::MeshBone> other(2);
    CHECK(upper_body_mask(other) == std::vector<std::uint8_t>{0, 0});
}

TEST_CASE("an upper body layers over walking legs and turns to its target") {
    const auto bones = person_bones();
    const auto mask = upper_body_mask(bones);
    const std::size_t pelvis = 1, spine_2 = 3, thigh_l = 4, hand_r = 15;
    // Walking legs: the pelvis bobbing up; the upper clip kneels (pelvis low, tilted forward).
    std::vector<Mat4> base(bones.size(), translation({0, 0, 10}));
    base[pelvis] = translation({0, 0, 55});
    std::vector<Mat4> upper(bones.size(), translation({0, 0, 10}));
    upper[pelvis] = matrix_from(axis_angle({0, 1, 0}, 0.5f), {0, 0, 25});
    upper[spine_2] = matrix_from(axis_angle({0, 1, 0}, -0.5f), {0, 0, 10}); // upright again in the model
    upper[hand_r] = translation({30, 0, 0});
    const auto base_world = bone_world_transforms(bones, base);
    const auto upper_world = bone_world_transforms(bones, upper);

    std::vector<Mat4> out = base;
    layer_upper_body(bones, mask, upper, 0, out);
    const auto world = bone_world_transforms(bones, out);
    // The joint stays on the walking pelvis; the torso keeps the upper clip's orientation.
    CHECK(near(transform_point(world[spine_2], {}), transform_point(base_world[spine_2], {})));
    CHECK(near(x_axis(world[spine_2]), x_axis(upper_world[spine_2])));
    CHECK(near(x_axis(world[spine_2]), {1, 0, 0}));
    CHECK(out[hand_r] == upper[hand_r]); // below the root: the upper clip's own transforms
    CHECK(out[thigh_l] == base[thigh_l]); // the legs stay
    CHECK(out[pelvis] == base[pelvis]);

    // Turned a quarter to the left: the arms point along +Y.
    std::vector<Mat4> turned = base;
    layer_upper_body(bones, mask, upper, std::numbers::pi_v<float> / 2, turned);
    const auto tw = bone_world_transforms(bones, turned);
    CHECK(near(x_axis(tw[spine_2]), {0, 1, 0}));
    CHECK(near(transform_point(tw[spine_2], {}), transform_point(base_world[spine_2], {})));
    // Only a turn, on the pose itself.
    std::vector<Mat4> self = base;
    layer_upper_body(bones, mask, self, std::numbers::pi_v<float> / 2, self);
    CHECK(near(x_axis(bone_world_transforms(bones, self)[spine_2]), {0, 1, 0}));
    CHECK(self[thigh_l] == base[thigh_l]);
}

TEST_CASE("two poses cross-fade bone by bone") {
    const std::vector<Mat4> from = {translation({0, 0, 0}), matrix_from(axis_angle({0, 0, 1}, 0), {})};
    std::vector<Mat4> to = {translation({10, 0, 0}), matrix_from(axis_angle({0, 0, 1}, 1.0f), {})};
    const std::vector<Mat4> target = to;
    blend_poses(from, 0.5f, to);
    CHECK(near(transform_point(to[0], {}), {5, 0, 0}));
    CHECK(near(x_axis(to[1]), x_axis(matrix_from(axis_angle({0, 0, 1}, 0.5f), {}))));
    std::vector<Mat4> whole = target;
    blend_poses(from, 1, whole);
    CHECK(whole == target);
}

TEST_CASE("part tracks combine translation, rotation and independent local scale") {
    const std::vector<PartKey> keys{
        {}, {matrix_from(axis_angle({0, 0, 1}, std::numbers::pi_v<float> / 2), {0, 0, 10}), {3, 1, 1}}};
    CHECK(sample_part({}, 0.5f) == Mat4{});
    CHECK(sample_part(keys, -1) == Mat4{});
    CHECK(near(transform_point(sample_part(keys, 0.5f), {1, 0, 0}), {1.414214f, 1.414214f, 5}));
    CHECK(near(transform_point(sample_part(keys, 2), {1, 0, 0}), {0, 3, 10}));
}

TEST_CASE("a part can extend along an inclined hydraulic cylinder") {
    const auto axes = matrix_from(axis_angle({0, 0, 1}, std::numbers::pi_v<float> / 4), {});
    const PartTrack piston{"extend", {{axes}, {axes, {2, 1, 1}}}, inverse_rigid(axes)};
    CHECK(near(transform_point(piston.sample(0), {1, 1, 0}), {1, 1, 0}));
    CHECK(near(transform_point(piston.sample(1), {1, 1, 0}), {2, 2, 0}));
    CHECK(near(transform_point(piston.sample(1), {-1, 1, 0}), {-1, 1, 0}));
}

#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::render;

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

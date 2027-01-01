// glTF import and export (D-118): a mesh written as .glb reads back the same, a hand-written .gltf
// with an external buffer, node transforms and attachment points, and bad input of every kind
// (cut off, bit flips, nonsense) gives an error and never a crash.

#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/model/mesh_children.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <random>

using namespace oe;
namespace gltf = oe::codec::gltf;

namespace {

model::Mesh sample_mesh() {
    model::Mesh m;
    model::MeshMaterial plain;
    plain.name = "body";
    model::MeshMaterial leaf;
    leaf.name = "leaf";
    leaf.texture = "Textures/leaf 1.png";
    leaf.extra.set("alpha_mode", std::string("MASK"));
    leaf.extra.set("double_sided", 1);
    m.materials = {plain, leaf};
    const Vec3 points[] = {{0, 0, 0}, {100, 0, 0}, {100, 50, 0}, {0, 50, 25}, {0, 0, 75}};
    for (std::size_t i = 0; i < 5; ++i) {
        model::MeshVertex v;
        v.position = points[i];
        v.normal = {0, 0, 1};
        v.uv = {static_cast<float>(i) * 0.25f, 1 - static_cast<float>(i) * 0.25f};
        m.vertices.push_back(v);
    }
    m.triangles = {{{0, 1, 2}, 0}, {{0, 2, 3}, 0}, {{0, 3, 4}, 1}};
    m.vertex_colors = {0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0x80FFFFFFu, 0xFF000000u};
    return m;
}

bool near(float a, float b, float eps = 1e-3f) {
    return std::fabs(a - b) <= eps;
}

// A .gltf with one triangle (or strip) in an external buffer, written by hand.
struct Handmade {
    std::string json;
    Bytes bin;
};

Handmade triangle(const std::string& node_json, int mode = 4, bool indices = true) {
    Handmade h;
    const float p[] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0};
    const std::size_t vertices = mode == 4 ? 3 : 4;
    h.bin.resize(sizeof(float) * 3 * vertices + 16);
    std::memcpy(h.bin.data(), p, sizeof(float) * 3 * vertices);
    const std::uint16_t idx[] = {0, 1, 2, 3};
    const std::size_t index_at = sizeof(float) * 3 * vertices;
    std::memcpy(h.bin.data() + index_at, idx, 8);
    h.json = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],"nodes":[)" + node_json +
             R"(,{"name":"wheel_fl","translation":[1,0.5,2]}],)"
             R"("buffers":[{"uri":"tri.bin","byteLength":)" +
             std::to_string(h.bin.size()) + R"(}],)"
             R"("bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":)" +
             std::to_string(sizeof(float) * 3 * vertices) + R"(},{"buffer":0,"byteOffset":)" + std::to_string(index_at) +
             R"(,"byteLength":8}],)"
             R"("accessors":[{"bufferView":0,"componentType":5126,"count":)" +
             std::to_string(vertices) + R"(,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
             R"({"bufferView":1,"componentType":5123,"count":)" +
             std::to_string(vertices) + R"(,"type":"SCALAR"}],)"
             R"("meshes":[{"primitives":[{"attributes":{"POSITION":0})" +
             (indices ? R"(,"indices":1)" : "") + R"(,"mode":)" + std::to_string(mode) + R"(}]}]})";
    return h;
}

gltf::ExternalReader reader_of(const Handmade& h) {
    return [&h](const std::string& name) -> std::optional<Bytes> {
        return name == "tri.bin" ? std::optional<Bytes>(h.bin) : std::nullopt;
    };
}

Bytes bytes_of(const std::string& s) {
    return Bytes(s.begin(), s.end());
}

} // namespace

TEST_CASE("gltf import settings read, write and refuse nonsense") {
    gltf::ImportSettings s;
    s.scale = 25;
    s.y_up = false;
    const auto back = gltf::parse_import_settings(gltf::write_import_settings(s));
    REQUIRE(back.ok());
    CHECK(*back == s);
    CHECK(gltf::parse_import_settings("")->scale == 50);
    CHECK_FALSE(gltf::parse_import_settings("scale = 0").ok());
    CHECK_FALSE(gltf::parse_import_settings("scale = \"big\"").ok());
    CHECK_FALSE(gltf::parse_import_settings("scale = 1e12").ok());
    CHECK_FALSE(gltf::parse_import_settings("up = \"x\"").ok());
    CHECK_FALSE(gltf::parse_import_settings("scale = ").ok());
}

TEST_CASE("gltf: a mesh written as .glb reads back the same") {
    const model::Mesh mesh = sample_mesh();
    const auto glb = gltf::write_glb(mesh);
    REQUIRE(glb.ok());
    const auto in = gltf::read_gltf(*glb);
    REQUIRE_MESSAGE(in.ok(), (in.ok() ? std::string() : in.error().message));
    REQUIRE(in->mesh.vertices.size() == mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const auto& a = mesh.vertices[i];
        const auto& b = in->mesh.vertices[i];
        CHECK(near(a.position.x, b.position.x));
        CHECK(near(a.position.y, b.position.y));
        CHECK(near(a.position.z, b.position.z));
        CHECK(near(a.normal.z, b.normal.z));
        CHECK(near(a.uv.x, b.uv.x));
        CHECK(near(a.uv.y, b.uv.y));
    }
    CHECK(in->mesh.vertex_colors == mesh.vertex_colors);
    // Triangles keep their order and materials (the writer groups by material, so compare as sets).
    REQUIRE(in->mesh.triangles.size() == 3);
    std::map<std::uint32_t, int> per_material;
    for (const auto& t : in->mesh.triangles) {
        ++per_material[t.material];
    }
    CHECK(per_material[0] == 2);
    CHECK(per_material[1] == 1);
    REQUIRE(in->mesh.materials.size() == 2);
    CHECK(in->mesh.materials[1].name == "leaf");
    CHECK(in->mesh.materials[1].texture == "Textures/leaf 1.png");
    CHECK(in->mesh.materials[1].extra.get_string("alpha_mode") == "MASK");
    CHECK(in->mesh.materials[1].extra.get_int("double_sided") == 1);
    CHECK(in->mesh.materials[0].texture.empty());
    CHECK(in->material_image[1] == 0);
    CHECK(in->material_image[0] == -1);
    CHECK(in->images.size() == 1);
    CHECK(near(in->mesh.bounds.max.x, 100));
    CHECK(near(in->mesh.bounds.max.z, 75));
    // Writing the imported mesh and reading it again changes nothing that matters.
    const auto again = gltf::write_glb(in->mesh);
    REQUIRE(again.ok());
    const auto twice = gltf::read_gltf(*again);
    REQUIRE(twice.ok());
    CHECK(twice->mesh.vertices.size() == in->mesh.vertices.size());
    CHECK(twice->mesh.triangles == in->mesh.triangles);
    CHECK(twice->mesh.materials == in->mesh.materials);
}

TEST_CASE("gltf: Y up becomes Z up, scale applies, Z up files are only scaled") {
    model::Mesh mesh = sample_mesh();
    gltf::ImportSettings settings;
    settings.scale = 10;
    const auto glb = gltf::write_glb(mesh, settings);
    REQUIRE(glb.ok());
    // The same file read as Z up (no turn) shows the glTF's own coordinates scaled: x/s*s, z/s*s as y.
    gltf::ImportSettings as_z = settings;
    as_z.y_up = false;
    const auto in = gltf::read_gltf(*glb, as_z);
    REQUIRE(in.ok());
    CHECK(near(in->mesh.vertices[3].position.x, 0));
    CHECK(near(in->mesh.vertices[3].position.y, 25));  // engine z 25 was glTF y
    CHECK(near(in->mesh.vertices[3].position.z, -50)); // engine y 50 was glTF -z
}

TEST_CASE("gltf: a .gltf with an external buffer, node transforms and attachment points") {
    const Handmade h = triangle(R"({"name":"hull","mesh":0,"translation":[10,0,0],"scale":[2,2,2]})");
    const auto in = gltf::read_gltf(bytes_of(h.json), {}, reader_of(h));
    REQUIRE_MESSAGE(in.ok(), (in.ok() ? std::string() : in.error().message));
    REQUIRE(in->mesh.vertices.size() == 3);
    REQUIRE(in->mesh.nodes.size() == 1);
    CHECK(in->mesh.nodes.front().name == "hull");
    CHECK(near(in->mesh.nodes.front().origin.x, 500));
    CHECK(in->mesh.nodes.front().count == 1);
    // glTF (10, 0, 0) is the node's origin: x 10 m = 500 units; its (1,0,0) vertex is at 12 m.
    CHECK(near(in->mesh.vertices[0].position.x, 500));
    CHECK(near(in->mesh.vertices[1].position.x, 600));
    CHECK(near(in->mesh.vertices[2].position.z, 100)); // glTF y 1 * 2 * 50 = engine z
    REQUIRE(in->attachments.size() == 1);
    CHECK(in->attachments[0].name == "wheel_fl");
    CHECK(near(in->attachments[0].position.x, 50));
    CHECK(near(in->attachments[0].position.y, -100)); // glTF z 2 m, engine y = -z
    CHECK(near(in->attachments[0].position.z, 25));
    CHECK(in->mesh.triangles.size() == 1);
    CHECK(in->mesh.materials.size() == 1); // the default material

    // Separate occurrences, even with a shared geometry and a case-insensitive name collision.
    const auto twin = triangle(R"({"name":"lamp","mesh":0},{"name":"LAMP","mesh":0,"translation":[0,1,0]})");
    const auto repeated = gltf::read_gltf(bytes_of(twin.json), {}, reader_of(twin));
    REQUIRE(repeated);
    const auto& nodes = repeated->mesh.nodes;
    REQUIRE(nodes.size() == 2);
    CHECK(nodes[0].first == 0);
    CHECK(nodes[1].first == 1);
    CHECK(near(nodes[1].origin.z, 50));
    model::MeshChildNames names(model::PropertyNode{});
    const auto first = names.add(nodes[0].name, nodes[0].origin);
    const auto second = names.add(nodes[1].name, nodes[1].origin);
    CHECK(first.name == "lamp");
    CHECK(second.name == "LAMP#2");
    CHECK(first.id != second.id);

    // Without the buffer there is an error, not a crash.
    CHECK_FALSE(gltf::read_gltf(bytes_of(h.json)).ok());
}

TEST_CASE("gltf: strips, a mirrored node keeps the surface facing out") {
    const Handmade strip = triangle(R"({"name":"s","mesh":0})", 5);
    const auto a = gltf::read_gltf(bytes_of(strip.json), {}, reader_of(strip));
    REQUIRE(a.ok());
    CHECK(a->mesh.triangles.size() == 2);

    // Unindexed triangle, mirrored in x: the winding flips so that the face still points the same way.
    const Handmade plain = triangle(R"({"name":"p","mesh":0})", 4, false);
    const Handmade mirrored = triangle(R"({"name":"p","mesh":0,"scale":[-1,1,1]})", 4, false);
    const auto facing = [](const gltf::Import& in) {
        const auto& t = in.mesh.triangles[0];
        const Vec3 p0 = in.mesh.vertices[t.vertices[0]].position, p1 = in.mesh.vertices[t.vertices[1]].position,
                   p2 = in.mesh.vertices[t.vertices[2]].position;
        const Vec3 u{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z}, v{p2.x - p0.x, p2.y - p0.y, p2.z - p0.z};
        return u.z * v.x - u.x * v.z; // y of the cross product: the triangle lies in the engine's XZ plane
    };
    const auto b = gltf::read_gltf(bytes_of(plain.json), {}, reader_of(plain));
    const auto c = gltf::read_gltf(bytes_of(mirrored.json), {}, reader_of(mirrored));
    REQUIRE(b.ok());
    REQUIRE(c.ok());
    CHECK(facing(*b) * facing(*c) != 0);
    // Mirrored, the triangle lies on the other side of the origin and the winding is turned back,
    // so both face the same side.
    CHECK((facing(*b) > 0) == (facing(*c) > 0));
}

TEST_CASE("gltf: bad input is an error, never a crash") {
    CHECK_FALSE(gltf::read_gltf({}).ok());
    CHECK_FALSE(gltf::read_gltf(bytes_of("not a model at all")).ok());
    CHECK_FALSE(gltf::read_gltf(bytes_of("{}")).ok());
    CHECK_FALSE(gltf::read_gltf(bytes_of(R"({"asset":{"version":"2.0"}})")).ok()); // nothing to draw
    gltf::ImportSettings bad;
    bad.scale = -1;
    CHECK_FALSE(gltf::read_gltf(bytes_of("{}"), bad).ok());
    model::Mesh too_many_bones = sample_mesh();
    too_many_bones.bones.resize(300);
    too_many_bones.skin.resize(too_many_bones.vertices.size());
    CHECK_FALSE(gltf::write_glb(too_many_bones).ok());
    CHECK_FALSE(gltf::write_glb(model::Mesh{}).ok());
    model::Mesh broken = sample_mesh();
    broken.triangles[0].vertices[0] = 99;
    CHECK_FALSE(gltf::write_glb(broken).ok());
}

TEST_CASE("gltf: skinned mesh and skeletal animations round-trip through GLB and .oemesh") {
    model::Mesh mesh = sample_mesh();
    model::MeshBone root;
    root.name = "pelvis";
    root.parent = -1;
    root.transform = Mat4::identity();
    root.transform.m[2][3] = 25.0f;
    model::MeshBone child;
    child.name = "spine";
    child.parent = 0;
    child.transform = Mat4::identity();
    child.transform.m[2][3] = 25.0f;
    mesh.bones = {root, child};
    mesh.skin.resize(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        const std::uint32_t b = i < 2 ? 0u : 1u;
        const float z_off = b == 0 ? 25.0f : 50.0f;
        const Vec3 lp{mesh.vertices[i].position.x, mesh.vertices[i].position.y, mesh.vertices[i].position.z - z_off};
        mesh.skin[i].push_back({b, 1.0f, lp, mesh.vertices[i].normal});
    }

    model::SkeletalAnimationSet anims;
    model::AnimationClip clip;
    clip.name = "wave";
    clip.key_times_ms = {0, 500};
    clip.key_bounds = {mesh.bounds, mesh.bounds};
    model::BoneTrack t0, t1;
    t0.bone = "pelvis";
    t0.local_transforms = {root.transform, root.transform};
    t1.bone = "spine";
    Mat4 lifted = child.transform;
    lifted.m[2][3] = 35.0f;
    t1.local_transforms = {child.transform, lifted};
    clip.tracks = {t0, t1};
    anims.clips.push_back(clip);

    const auto glb = gltf::write_glb(mesh, {}, &anims);
    REQUIRE(glb.ok());
    const auto in = gltf::read_gltf(*glb);
    REQUIRE(in.ok());
    CHECK(in->warnings.empty());
    REQUIRE(in->mesh.bones.size() == 2);
    CHECK(in->mesh.bones[0].name == "pelvis");
    CHECK(in->mesh.bones[0].parent == -1);
    CHECK(in->mesh.bones[1].name == "spine");
    CHECK(in->mesh.bones[1].parent == 0);
    REQUIRE(in->mesh.skin.size() == mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        REQUIRE(in->mesh.skin[i].size() == 1);
        CHECK(in->mesh.skin[i][0].bone == (i < 2 ? 0u : 1u));
        CHECK(in->mesh.skin[i][0].weight == doctest::Approx(1.0f));
        CHECK(in->mesh.vertices[i].position.x == doctest::Approx(mesh.vertices[i].position.x).epsilon(1e-3f));
        CHECK(in->mesh.vertices[i].position.y == doctest::Approx(mesh.vertices[i].position.y).epsilon(1e-3f));
        CHECK(in->mesh.vertices[i].position.z == doctest::Approx(mesh.vertices[i].position.z).epsilon(1e-3f));
    }
    REQUIRE(in->animations.clips.size() == 1);
    CHECK(in->animations.clips[0].name == "wave");
    REQUIRE(in->animations.clips[0].key_times_ms.size() == 2);
    CHECK(in->animations.clips[0].key_times_ms[1] == 500);
    REQUIRE(in->animations.clips[0].tracks.size() == 2);
    CHECK(in->animations.clips[0].tracks[1].local_transforms[1].m[2][3] == doctest::Approx(35.0f).epsilon(1e-2f));

    // Bake to .oemesh and verify round-trip + block reuse + corruption resistance.
    codec::native::BakedMesh bm;
    bm.mesh = in->mesh;
    bm.animations = in->animations;
    bm.images.push_back({"tex.png", "", {0x89, 0x50, 0x4E, 0x47}});
    bm.material_image = {0, -1};
    const auto baked = codec::native::bake_mesh(bm);
    REQUIRE(baked.ok());
    std::size_t reused = 0;
    const auto rebaked = codec::native::bake_mesh(bm, *baked, &reused);
    REQUIRE(rebaked.ok());
    CHECK(reused == 3);
    const auto decoded = codec::native::read_baked_mesh(*baked);
    REQUIRE(decoded.ok());
    CHECK(*decoded == bm);
    CHECK_FALSE(codec::native::read_baked_mesh(ByteView(baked->data(), baked->size() / 2)).ok());
    CHECK(codec::native::baked_mesh_path("Models/a.glb") == "Models/a.oemesh");

    // Fuzz the skinned GLB with truncations and byte flips.
    std::mt19937 rng(123);
    for (std::size_t n = 0; n < glb->size(); n += 19) {
        CHECK_FALSE(gltf::read_gltf(ByteView(glb->data(), n)).ok());
    }
    for (int i = 0; i < 1000; ++i) {
        Bytes damaged = *glb;
        for (int k = 0; k < 3; ++k) {
            damaged[rng() % damaged.size()] = static_cast<std::uint8_t>(rng());
        }
        (void)gltf::read_gltf(damaged);
    }
}

TEST_CASE("gltf: animations of a skin that no mesh uses are left out") {
    model::Mesh mesh = sample_mesh();
    model::MeshBone bone;
    bone.name = "pelvis";
    bone.parent = -1;
    bone.transform = Mat4::identity();
    mesh.bones = {bone};
    mesh.skin.resize(mesh.vertices.size());
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        mesh.skin[i].push_back({0, 1.0f, mesh.vertices[i].position, mesh.vertices[i].normal});
    }
    model::SkeletalAnimationSet anims;
    model::AnimationClip clip;
    clip.name = "wave";
    clip.key_times_ms = {0, 500};
    clip.key_bounds = {mesh.bounds, mesh.bounds};
    model::BoneTrack track;
    track.bone = "pelvis";
    track.local_transforms = {bone.transform, bone.transform};
    clip.tracks = {track};
    anims.clips.push_back(clip);
    auto glb = gltf::write_glb(mesh, {}, &anims);
    REQUIRE(glb.ok());
    REQUIRE(gltf::read_gltf(*glb)->animations.clips.size() == 1);

    // The skin and the animation stay in the file, but the mesh's node no longer names the skin.
    const std::string use = R"(,"skin":0)";
    const auto at = std::search(glb->begin(), glb->end(), use.begin(), use.end());
    REQUIRE(at != glb->end());
    std::fill(at, at + static_cast<std::ptrdiff_t>(use.size()), static_cast<std::uint8_t>(' '));
    const auto in = gltf::read_gltf(*glb);
    REQUIRE(in.ok());
    CHECK(in->mesh.triangles.size() == mesh.triangles.size());
    CHECK(in->mesh.bones.empty());
    CHECK(in->mesh.skin.empty());
    CHECK(in->animations.clips.empty());
    CHECK(in->warnings.size() == 1);
}

TEST_CASE("gltf: a cut off or damaged file is refused or imported, never a crash") {
    const auto glb = gltf::write_glb(sample_mesh());
    REQUIRE(glb.ok());
    for (std::size_t n = 0; n < glb->size(); n += 7) {
        const auto r = gltf::read_gltf(ByteView(glb->data(), n));
        CHECK_FALSE(r.ok()); // a cut file is never a whole model
    }
    std::mt19937 random(42);
    std::size_t imported = 0;
    for (int i = 0; i < 3000; ++i) {
        Bytes damaged = *glb;
        const int flips = 1 + static_cast<int>(random() % 4);
        for (int k = 0; k < flips; ++k) {
            damaged[random() % damaged.size()] = static_cast<std::uint8_t>(random());
        }
        if (const auto r = gltf::read_gltf(damaged); r.ok()) {
            ++imported;
            for (const auto& t : r->mesh.triangles) { // what comes out is always consistent
                for (const std::uint32_t v : t.vertices) {
                    REQUIRE(v < r->mesh.vertices.size());
                }
                REQUIRE(t.material < r->mesh.materials.size());
            }
        }
    }
    MESSAGE(imported, " of 3000 damaged files still imported");
    // The JSON text alone, damaged the same way.
    const Handmade h = triangle(R"({"name":"hull","mesh":0})");
    for (int i = 0; i < 3000; ++i) {
        std::string json = h.json;
        for (int k = 0; k < 3; ++k) {
            json[random() % json.size()] = static_cast<char>(random());
        }
        (void)gltf::read_gltf(bytes_of(json), {}, reader_of(h));
    }
    for (std::size_t n = 0; n < h.json.size(); n += 3) {
        CHECK_FALSE(gltf::read_gltf(bytes_of(h.json.substr(0, n)), {}, reader_of(h)).ok());
    }
}

TEST_CASE("gltf: a small file cannot claim huge amounts of data") {
    // One node, one primitive; `positions` is the count of an accessor with no buffer view.
    const auto unbacked = [](const std::string& count) {
        return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
               R"("accessors":[{"componentType":5126,"type":"VEC3","count":)" +
               count + R"(}],"meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}]})";
    };
    const auto huge = gltf::read_gltf(bytes_of(unbacked("999999999")));
    REQUIRE_FALSE(huge.ok());
    CHECK(huge.error().message.find("accessor") != std::string::npos);

    const std::string buffer =
        R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":3000000000,)"
        R"("uri":"data:application/octet-stream;base64,AAAA"}]})";
    const auto big = gltf::read_gltf(bytes_of(buffer));
    REQUIRE_FALSE(big.ok());
    CHECK(big.error().message.find("buffers") != std::string::npos);
}

TEST_CASE("gltf: a misaligned sparse accessor is refused") {
    Handmade h = triangle(R"({"name":"hull","mesh":0})");
    // Indices of 16 bits at an odd offset.
    const std::string from = R"({"bufferView":0,"componentType":5126,)";
    const std::size_t at = h.json.find(from);
    REQUIRE(at != std::string::npos);
    h.json.insert(at + 1, R"("sparse":{"count":1,"indices":{"bufferView":1,"byteOffset":1,"componentType":5123},)"
                          R"("values":{"bufferView":0}},)");
    const auto in = gltf::read_gltf(bytes_of(h.json), {}, reader_of(h));
    REQUIRE_FALSE(in.ok());
    CHECK(in.error().message.find("sparse") != std::string::npos);
}

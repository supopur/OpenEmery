// The stored result of prepare_mesh (`.oelod`): it comes back as computed, is taken only for the
// inputs it was made from, and nothing in a damaged file is trusted. And the texture candidates.

#include "oe/render/mesh_lod.hpp"
#include "oe/render/model_prepare.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
using namespace oe;

// A wavy grid: enough triangles for levels of detail.
render::RenderMesh grid() {
    constexpr std::uint32_t kSide = 40;
    render::RenderMesh mesh;
    mesh.allow_lod = true;
    mesh.materials.resize(1);
    for (std::uint32_t y = 0; y <= kSide; ++y) {
        for (std::uint32_t x = 0; x <= kSide; ++x) {
            render::Vertex v;
            v.position = {static_cast<float>(x), static_cast<float>(y), std::sin(static_cast<float>(x) * 0.2f)};
            v.normal = {0, 0, 1};
            v.uv = {static_cast<float>(x) / kSide, static_cast<float>(y) / kSide};
            mesh.vertices.push_back(v);
        }
    }
    for (std::uint32_t y = 0; y < kSide; ++y) {
        for (std::uint32_t x = 0; x < kSide; ++x) {
            const std::uint32_t at = y * (kSide + 1) + x;
            mesh.indices.insert(mesh.indices.end(),
                                {at, at + 1, at + kSide + 2, at, at + kSide + 2, at + kSide + 1});
        }
    }
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    return mesh;
}

template <class T> bool same(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0);
}

} // namespace

TEST_CASE("model prepare: the stored mesh comes back as prepared") {
    const render::RenderMesh input = grid();
    REQUIRE(render::prepared_mesh_storable(input));
    const auto hash = render::hash_prepare_inputs(input);
    render::RenderMesh prepared = input;
    render::prepare_mesh(prepared);
    REQUIRE(prepared.lods);

    Bytes file;
    render::append_prepared_mesh(file, hash, prepared);
    render::RenderMesh loaded = input;
    REQUIRE(render::read_prepared_mesh(file, hash, loaded));
    CHECK(same(loaded.vertices, prepared.vertices));
    CHECK(same(loaded.indices, prepared.indices));
    CHECK(same(loaded.submeshes, prepared.submeshes));
    REQUIRE(loaded.lods);
    CHECK(loaded.lods->contiguous == prepared.lods->contiguous);
    CHECK(same(loaded.lods->extra.vertices, prepared.lods->extra.vertices));
    CHECK(same(loaded.lods->extra.indices, prepared.lods->extra.indices));
    for (std::size_t level = 0; level < render::kMeshLods; ++level) {
        CHECK(same(loaded.lods->levels[level], prepared.lods->levels[level]));
    }
    CHECK(std::memcmp(loaded.lods->whole.data(), prepared.lods->whole.data(), sizeof prepared.lods->whole) == 0);
}

TEST_CASE("model prepare: changed inputs are not served a stored mesh") {
    const render::RenderMesh input = grid();
    const auto hash = render::hash_prepare_inputs(input);
    render::RenderMesh prepared = input;
    render::prepare_mesh(prepared);
    Bytes file;
    render::append_prepared_mesh(file, hash, prepared);

    render::RenderMesh moved = input;
    moved.vertices[7].position.z += 0.5f;
    render::RenderMesh tested = input;
    tested.materials[0].alpha = render::AlphaMode::Test;
    render::RenderMesh whole = input;
    whole.allow_lod = false;
    for (const render::RenderMesh* other : {&moved, &tested, &whole}) {
        const auto changed = render::hash_prepare_inputs(*other);
        CHECK(changed != hash);
        render::RenderMesh loaded = *other;
        CHECK_FALSE(render::read_prepared_mesh(file, changed, loaded));
        CHECK_FALSE(loaded.lods);
        CHECK(same(loaded.indices, other->indices));
    }
}

TEST_CASE("model prepare: a cut or damaged stored mesh is refused") {
    const render::RenderMesh input = grid();
    const auto hash = render::hash_prepare_inputs(input);
    render::RenderMesh prepared = input;
    render::prepare_mesh(prepared);
    Bytes file;
    render::append_prepared_mesh(file, hash, prepared);

    render::RenderMesh loaded = input;
    for (const std::size_t size : {std::size_t{0}, std::size_t{7}, std::size_t{12}, std::size_t{40},
                                   file.size() / 2, file.size() - 1}) {
        CHECK_FALSE(render::read_prepared_mesh(ByteView(file).first(size), hash, loaded));
    }
    // The first index points past the vertices. The header is 12 bytes, the entry 16 + 4, its counts
    // 21 + 4 a level.
    const std::size_t indices = 12 + 20 + 21 + 4 * render::kMeshLods +
                                prepared.vertices.size() * sizeof(render::Vertex);
    Bytes bad = file;
    std::fill_n(bad.begin() + static_cast<std::ptrdiff_t>(indices), 4, std::uint8_t{0xff});
    CHECK_FALSE(render::read_prepared_mesh(bad, hash, loaded));
    // A vertex count far past the file.
    bad = file;
    std::fill_n(bad.begin() + 32, 4, std::uint8_t{0xff});
    CHECK_FALSE(render::read_prepared_mesh(bad, hash, loaded));
    CHECK_FALSE(loaded.lods);
    CHECK(same(loaded.indices, input.indices));
}

TEST_CASE("model prepare: texture references are looked for beside the model and in basedata") {
    const auto found = render::model_texture_candidates("mod:Models/x/a.v3o", "C:\\art\\skin.tif");
    REQUIRE(found.size() == 2 + 2 * 5);
    CHECK(found[0] == "mod:Models/x/skin.tif");
    CHECK(found[1] == "basedata/skin.tif");
    CHECK(found[2] == "mod:Models/x/skin.dds");
    const auto shared = render::model_texture_candidates("mod:Models/x/a.v3o", "skin.png");
    const auto higher = std::find(shared.begin(), shared.end(), "mod:Models/skin.png");
    REQUIRE(higher != shared.end());
    CHECK(std::find(shared.begin(), shared.end(), "mod:Models/x/skin.dds") < higher);
    CHECK(std::find(higher, shared.end(), "mod:Models/skin.dds") != shared.end());
    CHECK(std::find(shared.begin(), shared.end(), "mod:/skin.png") == shared.end());
    CHECK(render::model_texture_candidates("a.v3o", "0").empty());
}

TEST_CASE("model prepare: mixed surfaces preserve material slots, triangle order and reflection masks") {
    struct Atlas final : render::MaterialTextures {
        model::Texture image{model::PixelFormat::Rgba8, 2, 1,
                             std::vector<std::uint8_t>{0, 0, 0, 255, 0, 0, 0, 128}};
        bool usable(std::size_t) const override { return true; }
        bool holes = false;
        bool cut_out(std::size_t i) const override { return i == 0 || (i == 1 && holes); }
        bool invisible(std::size_t i) const override { return i != 1; }
        bool shine_mask(std::size_t) const override { return true; }
        bool separate = false;
        bool reflection_mask(std::size_t i) const override { return separate && (i == 1 || i == 3); }
        const model::Texture* pixels(std::size_t) const override { return &image; }
    } atlas;
    model::Mesh source;
    source.materials.resize(4);
    source.materials[0].extra.set("srf7", 0);
    source.materials[1].extra.set("srf7", 0);
    source.materials[1].extra.set("infer_opacity", 1);
    source.materials[2].extra.set("alpha_mode", std::string("OPAQUE"));
    source.materials[3].extra.set("alpha_mode", std::string("BLEND"));
    source.vertices.resize(27);
    source.triangles.push_back({{0, 0, 0}, 0});
    std::vector<std::uint32_t> solid{0, 0, 0}, glass;
    for (std::uint32_t i = 1; i <= 24; ++i) {
        const bool pane = i % 3 == 0;
        source.vertices[i].uv.x = pane ? 0.75f : 0.25f;
        source.triangles.push_back({{i, i, i}, 1});
        auto& expected = pane ? glass : solid;
        expected.insert(expected.end(), 3, i);
    }
    source.triangles.push_back({{25, 25, 25}, 2});
    source.triangles.push_back({{26, 26, 26}, 3});
    auto mesh = render::build_render_mesh(source);
    auto reflective = mesh;
    const auto slots = render::apply_material_rules(source, mesh, false, atlas);
    CHECK(slots == std::vector<std::uint32_t>{1});
    REQUIRE(mesh.materials.size() == 5);
    CHECK(mesh.materials[0].alpha == render::AlphaMode::Test);
    CHECK(mesh.materials[1].alpha == render::AlphaMode::Opaque);
    CHECK(mesh.materials[2].alpha == render::AlphaMode::Opaque);
    CHECK(mesh.materials[3].shading == render::Shading::Glass);
    CHECK(mesh.materials[3].alpha == render::AlphaMode::Blend);
    CHECK(mesh.materials[4].shading == render::Shading::Glass);
    CHECK(mesh.materials[4].alpha == render::AlphaMode::Blend);
    const std::vector<render::Submesh> parts{{0, 3, 0}, {3, 48, 1}, {51, 24, 4}, {75, 3, 2}, {78, 3, 3}};
    CHECK(same(mesh.submeshes, parts));
    solid.insert(solid.end(), glass.begin(), glass.end());
    solid.insert(solid.end(), 3, 25);
    solid.insert(solid.end(), 3, 26);
    CHECK(mesh.indices == solid);
    // The same mode-0 atlas with transparent patches in the solid part.
    atlas.holes = true;
    atlas.image.data.edit()[3] = 0;
    auto cutout = render::build_render_mesh(source);
    REQUIRE(render::apply_material_rules(source, cutout, false, atlas) == slots);
    CHECK(cutout.materials[1].alpha == render::AlphaMode::Test);
    CHECK(cutout.materials[4].alpha == render::AlphaMode::Blend);
    CHECK(cutout.indices == solid);
    // A sign can have a hard cutout but no glass. A wholly unused alpha channel is different.
    atlas.image.data.edit()[7] = 255;
    auto sign = render::build_render_mesh(source);
    CHECK(render::apply_material_rules(source, sign, false, atlas).empty());
    CHECK(sign.materials[1].alpha == render::AlphaMode::Test);
    atlas.image.data.edit()[7] = 0;
    auto unused = render::build_render_mesh(source);
    CHECK(render::apply_material_rules(source, unused, false, atlas).empty());
    CHECK(unused.materials[1].alpha == render::AlphaMode::Opaque);
    atlas.image.data.edit()[7] = 128;
    CHECK(render::apply_material_rules(source, reflective, true, atlas).empty());
    for (const auto& m : reflective.materials) {
        CHECK(m.alpha == render::AlphaMode::Opaque);
        CHECK(m.reflective);
    }
    // Standalone masks leave alpha available for cutouts and for both inferred and explicit glass.
    atlas.separate = true;
    // A small window on a large vehicle may be just two triangles, even on an older export.
    source.materials[1].extra.set("infer_opacity", 0);
    for (std::uint32_t i = 7; i <= 24; ++i) source.vertices[i].uv.x = 0.25f;
    for (const bool legacy : {false, true}) {
        auto masked = render::build_render_mesh(source);
        REQUIRE(render::apply_material_rules(source, masked, legacy, atlas) == slots);
        REQUIRE(masked.materials.size() == 5);
        REQUIRE(masked.submeshes.size() == 5);
        CHECK(masked.submeshes[2].index_count == 6);
        CHECK(masked.materials[0].reflective == legacy);
        CHECK(masked.materials[0].alpha == (legacy ? render::AlphaMode::Opaque : render::AlphaMode::Test));
        CHECK(masked.materials[1].reflective);
        CHECK(masked.materials[1].alpha == render::AlphaMode::Test);
        for (const auto index : {3u, 4u}) {
            CHECK(masked.materials[index].alpha == render::AlphaMode::Blend);
            CHECK(masked.materials[index].reflective);
        }
    }
}

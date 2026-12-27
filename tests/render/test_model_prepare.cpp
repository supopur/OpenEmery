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
    CHECK(render::model_texture_candidates("a.v3o", "0").empty());
}

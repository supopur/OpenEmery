// The .v3o reader over the whole base game, checked against the totals of the
// independent Python survey in docs/formats/v3o.md. Needs OE_GAME_DIR.

#include "oe/codec/legacy/v3o.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>

TEST_CASE("all base game models read with the surveyed totals" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    std::size_t files = 0, failed = 0, vertices = 0, triangles = 0, bones = 0, keys = 0, morph_vertices = 0;
    std::size_t skinned_vertices = 0, bad_weight_sums = 0, outside_bounds = 0;
    for (const auto& rel : vfs.list()) {
        if (rel.size() < 4 || oe::vfs::fold_case(rel.substr(rel.size() - 4)) != ".v3o") {
            continue;
        }
        ++files;
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto mesh = oe::codec::legacy::read_v3o(*data);
        if (!mesh) {
            ++failed;
            MESSAGE(rel << ": " << mesh.error().message);
            continue;
        }
        INFO(rel);
        const auto summary = oe::codec::legacy::read_v3o_summary(*data, true);
        REQUIRE(summary);
        CHECK(summary->bounds.min.x == mesh->bounds.min.x);
        CHECK(summary->bounds.min.y == mesh->bounds.min.y);
        CHECK(summary->bounds.min.z == mesh->bounds.min.z);
        CHECK(summary->bounds.max.x == mesh->bounds.max.x);
        CHECK(summary->bounds.max.y == mesh->bounds.max.y);
        CHECK(summary->bounds.max.z == mesh->bounds.max.z);
        REQUIRE(summary->morph_animations.size() == mesh->morph_animations.size());
        for (std::size_t i = 0; i < mesh->morph_animations.size(); ++i) {
            const auto& expected = mesh->morph_animations[i];
            const auto& actual = summary->morph_animations[i];
            CHECK(actual.name == expected.name);
            REQUIRE(actual.keys.size() == expected.keys.size());
            for (std::size_t j = 0; j < expected.keys.size(); ++j)
                CHECK(actual.keys[j].duration_ms == expected.keys[j].duration_ms);
        }
        vertices += mesh->vertices.size();
        triangles += mesh->triangles.size();
        bones += mesh->bones.size();
        for (const auto& a : mesh->morph_animations) {
            keys += a.keys.size();
            for (const auto& k : a.keys) {
                morph_vertices += k.vertices.size();
            }
        }
        for (const auto& influences : mesh->skin) {
            if (influences.empty()) {
                continue;
            }
            ++skinned_vertices;
            float sum = 0;
            for (const auto& i : influences) {
                sum += i.weight;
            }
            if (std::fabs(sum - 1.0f) > 3.0f / 1024.0f) {
                ++bad_weight_sums;
            }
        }
        if (mesh->bones.empty()) { // positions are in model space only for rigid meshes
            const auto& b = mesh->bounds;
            for (const auto& v : mesh->vertices) {
                const float eps = 0.011f;
                if (v.position.x < b.min.x - eps || v.position.x > b.max.x + eps || v.position.y < b.min.y - eps ||
                    v.position.y > b.max.y + eps || v.position.z < b.min.z - eps || v.position.z > b.max.z + eps) {
                    ++outside_bounds;
                }
            }
        }
    }
    CHECK(files == 3670);
    CHECK(failed == 0);
    CHECK(vertices == 1507646);
    CHECK(triangles == 943242);
    CHECK(bones == 3207);
    CHECK(keys == 3543);             // includes the frames of the 3 truncated files
    CHECK(morph_vertices == 756956); // the 3 lines cut off at the end of truncated files are skipped
    CHECK(skinned_vertices == 89903);
    CHECK(bad_weight_sums == 0);
    CHECK(outside_bounds == 0);
}

// What keeps a large map fast when seen from far above: ground levels, picture cards, less detail in
// crowds and the light grid's shape.
#include "oe/model/map.hpp"
#include "oe/render/lights.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/mesh_order.hpp"
#include "oe/render/object_cards.hpp"
#include "oe/render/terrain.hpp"
#include "oe/render/terrain_lod.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <memory>
#include <utility>
#include <vector>

using namespace oe;

namespace {

// One terrain chunk of 32 x 32 cells.
render::RenderMesh ground(bool hilly) {
    model::Heightfield f;
    f.width = f.height = 33;
    f.spacing = 64;
    f.origin = {0, 0};
    for (int y = 0; y < 33; ++y) {
        for (int x = 0; x < 33; ++x) {
            f.heights.push_back(hilly ? 300 * std::sin(static_cast<float>(x) * 0.7f) *
                                            std::cos(static_cast<float>(y) * 0.9f)
                                      : 0.0f);
        }
    }
    auto chunks = render::build_terrain(f, {1, 1});
    REQUIRE(chunks);
    return std::move(chunks->front());
}

// Of the level drawn in place of `level`: an empty one stands for the finer one.
std::uint32_t triangles(const render::RenderMesh& mesh, unsigned level) {
    while (level > 0 && mesh.lods->levels[level - 1].empty()) {
        --level;
    }
    if (level == 0) {
        return static_cast<std::uint32_t>(mesh.indices.size() / 3);
    }
    std::uint32_t n = 0;
    for (const auto& sm : mesh.lods->levels[level - 1]) {
        n += sm.index_count / 3;
    }
    return n;
}

// A ball of `rings` x `rings` quads, with lumps that no few triangles can stand for.
render::RenderMesh ball(std::uint32_t rings) {
    render::RenderMesh mesh;
    for (std::uint32_t y = 0; y <= rings; ++y) {
        for (std::uint32_t x = 0; x <= rings; ++x) {
            const float a = 6.2831853f * static_cast<float>(x) / static_cast<float>(rings);
            const float b = 3.1415927f * static_cast<float>(y) / static_cast<float>(rings);
            render::Vertex v;
            v.normal = {std::cos(a) * std::sin(b), std::sin(a) * std::sin(b), std::cos(b)};
            const float r = 65 + 35 * std::sin(5 * a) * std::sin(4 * b);
            v.position = {v.normal.x * r, v.normal.y * r, v.normal.z * r};
            mesh.vertices.push_back(v);
        }
    }
    for (std::uint32_t y = 0; y < rings; ++y) {
        for (std::uint32_t x = 0; x < rings; ++x) {
            const std::uint32_t i = y * (rings + 1) + x, j = i + rings + 1;
            mesh.indices.insert(mesh.indices.end(), {i, j, j + 1, i, j + 1, i + 1});
        }
    }
    mesh.allow_lod = true; // like a model
    mesh.materials.resize(1);
    mesh.submeshes.push_back({0, static_cast<std::uint32_t>(mesh.indices.size()), 0});
    mesh.bounds = {{-100, -100, -100}, {100, 100, 100}};
    return mesh;
}

render::LightObjectGpu lamp(float x, float y) {
    render::LightObjectGpu o;
    o.rows[0][3] = x;
    o.rows[1][3] = y;
    return o;
}

} // namespace

TEST_CASE("large maps: flat ground needs few triangles far away, hilly ground more") {
    auto flat = ground(false), hilly = ground(true);
    render::add_terrain_lods(flat, 32);
    render::add_terrain_lods(hilly, 32);
    REQUIRE(flat.lods);
    REQUIRE(hilly.lods);
    CHECK(triangles(flat, 1) < 20); // two triangles and skirts, near or far
    CHECK(triangles(hilly, 1) > triangles(flat, 1));
    CHECK(triangles(hilly, render::kMeshLods) < triangles(hilly, 1));
    for (unsigned level = 1; level <= render::kMeshLods; ++level) {
        CAPTURE(level);
        CHECK(render::ground_lod_error(level) > 0);
        if (level > 1) {
            CHECK(render::ground_lod_error(level) >= render::ground_lod_error(level - 1));
        }
        for (const auto* mesh : {&flat, &hilly}) {
            const auto& extra = mesh->lods->extra;
            for (const auto& sm : mesh->lods->levels[level - 1]) {
                REQUIRE(sm.first_index + sm.index_count <= mesh->indices.size() + extra.indices.size());
            }
            for (const std::uint32_t i : extra.indices) {
                REQUIRE(i < mesh->vertices.size() + extra.vertices.size());
            }
        }
    }
}

TEST_CASE("large maps: a chunk whose side is no power of two keeps its mesh") {
    auto mesh = ground(false);
    render::add_terrain_lods(mesh, 31);
    CHECK_FALSE(mesh.lods);
}

TEST_CASE("large maps: picture cards are five quads after the mesh's own data") {
    auto mesh = ball(40);
    CHECK_FALSE(render::add_object_cards(mesh, [](std::size_t) { return model::Image{}; })); // not prepared
    render::prepare_mesh(mesh);
    REQUIRE(mesh.lods);
    const auto picture = render::add_object_cards(mesh, [](std::size_t) { return model::Image{}; });
    REQUIRE(picture);
    CHECK(picture->width > 0);
    const auto& cards = mesh.lods->cards;
    CHECK(cards.index_count == 30);
    CHECK(cards.material == 1); // the one that the uploader appends
    const auto& extra = mesh.lods->extra;
    REQUIRE(cards.first_index + cards.index_count == mesh.indices.size() + extra.indices.size());
    for (std::size_t i = extra.indices.size() - cards.index_count; i < extra.indices.size(); ++i) {
        REQUIRE(extra.indices[i] < mesh.vertices.size() + extra.vertices.size());
    }
    auto small = ball(2); // drawn with few triangles anyway
    render::prepare_mesh(small);
    CHECK_FALSE(render::add_object_cards(small, [](std::size_t) { return model::Image{}; }));
}

TEST_CASE("large maps: only a crowd gives up detail, and no more than a limit") {
    const render::MeshLodThresholds tier{24, 48, 2, 24};
    CHECK(render::crowd_thresholds(tier, 0) == tier);
    CHECK(render::crowd_thresholds(tier, render::kCrowd) == tier);
    const auto twice = render::crowd_thresholds(tier, render::kCrowd * 2);
    CHECK(twice.coarse_px == doctest::Approx(48));
    CHECK(twice.card_px == doctest::Approx(48));
    CHECK(twice.cull_px == doctest::Approx(3));
    CHECK(render::crowd_thresholds(tier, render::kCrowd * 5) == render::crowd_thresholds(tier, render::kCrowd * 50));
}

TEST_CASE("large maps: small instances are drawn as cards, ground by the size of its pixels") {
    render::DrawList list;
    list.instances.resize(1);
    list.instances[0].rows[2][3] = -100;
    const render::DrawRange range{0, 0, 1};
    render::LodShape shape;
    shape.radius = 1;
    for (unsigned i = 0; i <= render::kMeshLods; ++i) {
        shape.level[i] = static_cast<std::uint8_t>(i);
    }
    const render::MeshLodThresholds limits{24, 48, 2, 24};
    render::LodList out;
    const auto level = [&](float focal, int forced = -1) {
        out.clear();
        render::split_by_lod(list, range, shape, Mat4{}, focal, limits, forced, out);
        REQUIRE(out.levels.size() == 1);
        return static_cast<unsigned>(out.levels[0]);
    };
    CHECK(level(1000) != render::kCardLevel); // about 20 pixels, without cards
    shape.cards = true;
    CHECK(level(1000) == render::kCardLevel);
    CHECK(level(1000, 2) == 2); // a forced level wins
    CHECK(level(10000) != render::kCardLevel);
    shape.cards = false;
    const unsigned own = level(3000);
    shape.level_radius = 100;
    CHECK(level(3000) < own);
}

TEST_CASE("large maps: the light grid grows until lamps a period apart do not meet") {
    const render::GroundGridShape usual;
    CHECK(render::ground_grid_shape({}) == usual);
    const std::vector<render::LightObjectGpu> town{lamp(-16000, -16000), lamp(16000, 16000)};
    CHECK(render::ground_grid_shape(town) == usual);
    for (const float side : {40000.0f, 65536.0f, 131072.0f, 262144.0f}) {
        CAPTURE(side);
        const std::vector<render::LightObjectGpu> far{lamp(0, 0), lamp(side, side / 2)};
        const auto shape = render::ground_grid_shape(far);
        const auto cell = static_cast<float>(1u << shape.cell_log2);
        CHECK(static_cast<float>(shape.across()) * cell * 1.1f >= side);
        CHECK(static_cast<float>(shape.down()) * cell * 1.1f >= side / 2);
        CHECK(shape.cells() <= 512 * 512);
    }
}

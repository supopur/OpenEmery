// How placed objects of a map are transformed: the stored 3x3 rotation holds the
// rows of the object-to-world matrix (docs/formats/e4m.md). Checked against the
// world bounds the map stores for each object: wherever the two readings of the
// matrix give different bounds, the row reading matches (all but one of 500+).
// Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/mesh.hpp"
#include "oe/render/pick_grid.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <optional>

namespace {

using namespace oe;

Aabb transform_bounds(const Aabb& b, const Mat3& r, Vec3 t) {
    const Mat4 m = render::affine(r, t);
    Aabb out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < 8; ++i) {
        const Vec3 p = render::transform_point(
            m, {i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z});
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

bool fits(const Aabb& a, const Aabb& b, float tolerance) {
    return std::abs(a.min.x - b.min.x) < tolerance && std::abs(a.min.y - b.min.y) < tolerance &&
           std::abs(a.min.z - b.min.z) < tolerance && std::abs(a.max.x - b.max.x) < tolerance &&
           std::abs(a.max.y - b.max.y) < tolerance && std::abs(a.max.z - b.max.z) < tolerance;
}

} // namespace

TEST_CASE("base helicopter rotor meshes have playable startup, flight and shutdown keys" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto root = std::filesystem::path(std::getenv("OE_GAME_DIR"));
    if (std::filesystem::is_directory(root / "Data")) root /= "Data";
    auto mount = vfs::DirectoryMount::open(root);
    REQUIRE(mount.ok());
    vfs::Vfs fs;
    fs.add_mount("base", std::move(*mount));
    for (const std::string name : {"rhc", "phc", "fgr_t", "tvheli"}) {
        CAPTURE(name);
        const auto data = fs.read("Models/Objects/ObjectChildren/" + name + "_rotor.V3O");
        REQUIRE(data);
        const auto mesh = codec::legacy::read_v3o(*data);
        REQUIRE(mesh);
        for (const std::string action : {"start", "fly", "stop"}) {
            CAPTURE(action);
            const auto& clips = mesh->morph_animations;
            const auto it = std::ranges::find(clips, action, &model::MorphAnimation::name);
            REQUIRE(it != clips.end());
            REQUIRE(it->keys.size() > 1);
            const auto duration = render::morph_duration_ms(*it);
            CHECK(duration > 0);
            auto drawn = render::build_render_mesh(*mesh);
            const auto sample = render::morph_pose_sample(*it, 0.4, action == "fly");
            render::apply_morph(*mesh, *it, sample.time_ms, drawn.vertices);
            bool moved = false;
            for (std::size_t i = 0; i < std::min(mesh->vertices.size(), drawn.vertices.size()); ++i) {
                if (drawn.vertices[i].position != mesh->vertices[i].position) moved = true;
            }
            CHECK(moved);
        }
    }
}

TEST_CASE("map object rotations are rows of the object-to-world matrix" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));

    auto data = vfs.read("Maps/m05.e4m");
    REQUIRE(data.ok());
    auto map = codec::legacy::read_e4m(*data);
    REQUIRE(map.ok());

    std::map<std::string, std::optional<Aabb>> model_bounds; // by prototype
    std::size_t rows_only = 0, columns_only = 0;
    for (const auto& obj : map->objects) {
        auto [it, fresh] = model_bounds.try_emplace(vfs::fold_case(obj.prototype));
        if (fresh) {
            auto proto_data = vfs.read(obj.prototype);
            auto proto =
                proto_data ? codec::legacy::read_e4p(*proto_data) : Result<model::PropertyDocument>(Error{});
            const model::PropertyNode* node = proto ? proto->root.child("Prototype") : nullptr;
            const std::string model = node ? node->get_string("ModelName").value_or("") : "";
            if (auto mesh_data = model.empty() ? Result<Bytes>(Error{}) : vfs.read(model)) {
                if (auto mesh = codec::legacy::read_v3o(*mesh_data); mesh && mesh->skin.empty()) {
                    it->second = mesh->bounds;
                }
            }
        }
        if (!it->second) {
            continue;
        }
        Mat3 transposed;
        for (std::size_t i = 0; i < 3; ++i) {
            for (std::size_t j = 0; j < 3; ++j) {
                transposed.m[i][j] = obj.rotation.m[j][i];
            }
        }
        const float size = render::length(render::operator-(obj.bounds.max, obj.bounds.min));
        const float tolerance = 2 + size * 0.02f;
        const bool rows =
            fits(transform_bounds(*it->second, obj.rotation, obj.position), obj.bounds, tolerance);
        const bool columns =
            fits(transform_bounds(*it->second, transposed, obj.position), obj.bounds, tolerance);
        rows_only += rows && !columns;
        columns_only += columns && !rows;
    }
    // Only the prototype's own model is considered (not its attached child
    // prototypes), so a few objects whose children widen the bounds fit neither or,
    // by chance, only the other reading.
    MESSAGE("rows only: " << rows_only << ", columns only: " << columns_only);
    CHECK(rows_only > 400);
    CHECK(columns_only * 100 < rows_only);
}

TEST_CASE("AUBMP crashed Sprinter: the space beside the body is inside the box but misses the model" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_AUBMP_DIR"))) {
    auto mod = vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_AUBMP_DIR")) / "Models");
    REQUIRE(mod);
    vfs::Vfs fs;
    fs.add_mount("mod", std::move(*mod));
    const auto data = fs.read("Vehicles/Zivilfahrzeuge/MB_Sprinter19/Sprinter_flach_crash.v3o");
    REQUIRE(data);
    const auto model = codec::legacy::read_v3o(*data);
    REQUIRE(model);
    const auto mesh = render::build_render_mesh(*model);
    constexpr Vec3 down{0, 0, -1}, beside{0, 90, 200};
    CHECK(render::ray_box(beside, down, mesh.bounds, 500));
    CHECK(render::ray_mesh(beside, down, mesh, {}, 500) == 500);
    CHECK(render::ray_mesh({0, 0, 200}, down, mesh, {}, 500) < 500);
}

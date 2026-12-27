#pragma once

#include "oe/render/instances.hpp"
#include "oe/render/mesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

// Largest projected diameters (pixels) for the coarse and medium index lists. The finer and the
// tiniest lists follow from them (mesh_lod_level). Smaller than `cull_px`: not drawn at all.
struct MeshLodThresholds {
    float coarse_px = 24, medium_px = 48, cull_px = 2;
    float card_px = 24; // up to here a model with picture cards (object_cards.hpp) is drawn as those
    bool operator==(const MeshLodThresholds&) const = default;
};

// Level 0 is the full mesh, 1 to kMeshLods are simplified ones.
inline constexpr unsigned kMeshLods = 6;
// The level number of the picture cards.
inline constexpr unsigned kCardLevel = kMeshLods + 1;

// A level's vertex clusters along the mesh's longest side, and the share of leaves it keeps.
struct MeshLodSpec {
    unsigned cells;
    float leaves;
};
inline constexpr std::array<MeshLodSpec, kMeshLods> kMeshLodSpecs{
    {{256, 1.0f}, {128, 0.5f}, {64, 0.25f}, {32, 0.12f}, {12, 0.06f}, {6, 0.04f}}};

// The thresholds for a frame of so many instances. A view of a large map from high up holds tens of
// thousands of small objects, more triangles than the screen has pixels: each then gives up some detail.
// By the count alone, so that it is steady; usual views (up to kCrowd instances) keep the tier's.
MeshLodThresholds crowd_thresholds(const MeshLodThresholds& tier, std::size_t instances);
inline constexpr std::size_t kCrowd = 10'000;

// The level for an instance of this projected diameter: a cluster stays about one or two pixels.
constexpr unsigned mesh_lod_level(float diameter_px, const MeshLodThresholds& t) {
    return diameter_px <= t.coarse_px * 0.5f ? 6
           : diameter_px <= t.coarse_px      ? 5
           : diameter_px <= t.medium_px      ? 4
           : diameter_px <= t.medium_px * 2  ? 3
           : diameter_px <= t.medium_px * 4  ? 2
           : diameter_px <= t.medium_px * 8  ? 1
                                             : 0;
}

// What the levels add behind the mesh's own indices and vertices.
struct MeshLodData {
    std::vector<std::uint32_t> indices;
    std::vector<Vertex> vertices;
};

// For a validated triangle list. Returned ranges index the original indices followed by those of
// `extra`, which index the original vertices followed by those of `extra`. Empty means no worthwhile
// reduction. Solid surfaces merge the vertices of a cluster. Foliage (alpha-tested, many small loose
// pieces) keeps a share of its pieces instead, enlarged so that they cover as much as all did; a
// coarser level's pieces are among the finer level's.
// `finer`: per submesh the triangles of the finer level by collapsed edges (mesh_simplify.hpp; empty: the
// mesh's own). With it a solid surface takes whichever is smaller, the clusters or the collapsed edges,
// and it is brought to this level. Null: clusters only.
std::vector<Submesh> build_mesh_lod(const RenderMesh& mesh, const MeshLodSpec& spec, MeshLodData& extra,
                                    std::vector<std::vector<std::uint32_t>>* finer = nullptr);

struct MeshLods {
    MeshLodData extra;
    std::array<std::vector<Submesh>, kMeshLods> levels; // empty: not worth it, use the finer one
    std::array<Submesh, kMeshLods> whole{};             // with `contiguous`: each level as one range
    bool contiguous = false;
    // Diameter the levels were made for, if not the mesh's own: a piece of ground takes its level by the
    // size of a pixel where it lies, however large the piece is (add_ground_lods).
    float size = 0;
    Submesh cards{}; // the picture cards; no indices: none (add_object_cards)
};
// All levels. `contiguous`: every level is one run of indices (opaque casters are one shadow draw).
MeshLods build_mesh_lods(const RenderMesh& mesh, bool contiguous);

// Whether the submeshes follow each other and all are solid: the mesh casts its shadow as one draw.
bool casts_whole(const RenderMesh& mesh);
// Orders the mesh (order_mesh, if it is not skinned) and builds its levels, into `mesh.lods`. Slow, for a
// loader's thread. Not for a mesh whose vertices are rewritten by their index (morphs).
void prepare_mesh(RenderMesh& mesh);

// Largest projected diameter in an instanced draw.
float projected_diameter(Vec3 center, float radius, const Mat4& view, float focal,
                         std::span<const GpuInstance> instances);

// A draw list whose ranges each have one level.
struct LodList {
    DrawList list;
    std::vector<std::uint8_t> levels; // one per range
    std::vector<std::uint8_t> scratch;

    void clear() {
        list.clear();
        levels.clear();
    }
};

struct LodShape {
    Vec3 center{};
    float radius = 0;
    float level_radius = 0; // the level follows this size instead (0: `radius`)
    std::array<std::uint8_t, kMeshLods + 1> level{}; // the level drawn in place of each (missing ones)
    bool keep = false;                               // never culled for its size
    bool cards = false;                              // has picture cards
};

// Appends the instances of `range` to `out`, one range per level in use, without those too small to
// see. `forced`: this level for all (-1: by size). Returns the largest projected diameter.
float split_by_lod(const DrawList& list, const DrawRange& range, const LodShape& shape, const Mat4& view,
                   float focal, const MeshLodThresholds& thresholds, int forced, LodList& out);

} // namespace oe::render

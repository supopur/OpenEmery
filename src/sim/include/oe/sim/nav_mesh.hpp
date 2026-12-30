#pragma once

#include "oe/core/math.hpp"
#include "oe/model/terrain_types.hpp"

#include <limits>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace oe::model {
struct Map;
struct TerrainTypes;
} // namespace oe::model

namespace oe::sim {

using model::MoverClass;

// One per querying thread. Reusable across meshes.
class NavMeshScratch {
  public:
    NavMeshScratch();
    ~NavMeshScratch();
    NavMeshScratch(NavMeshScratch&&) noexcept;
    NavMeshScratch& operator=(NavMeshScratch&&) noexcept;

  private:
    friend class NavMesh;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Owns the navigation mesh. A new or moved-from mesh is empty.
class NavMesh {
  public:
    struct WalkRect {
        float x = 0, y = 0, half_length = 0, half_width = 0, heading = 0;
        auto operator<=>(const WalkRect&) const = default;
    };
    struct WalkMesh {
        std::vector<Vec3> vertices;
        std::vector<std::uint32_t> indices; // triangle list (3 indices per triangle)
        bool walkable = true;               // true: slope-filtered surface; false: unwalkable blocker
        bool valid() const;
    };
    struct Options {
        const model::TerrainTypes* terrain_types = nullptr;
        std::span<const WalkRect> obstacles{};
        std::span<const WalkMesh> meshes{};
        unsigned threads = 0; // zero selects a bounded hardware default
    };

    // Invalid input or a failed tile build returns an empty mesh.
    static NavMesh build(const model::Map& map, const Options& options);
    static NavMesh build(const model::Map& map) { return build(map, Options{}); }

    NavMesh();
    ~NavMesh();
    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;
    NavMesh(NavMesh&&) noexcept;
    NavMesh& operator=(NavMesh&&) noexcept;

    // Edits are visible to queries after the next rebuild. Identical rectangles
    // are reference counted, including those supplied at build time.
    void add_obstacle(WalkRect rect);
    void remove_obstacle(WalkRect rect);
    bool set_area_terrain(std::span<const Vec3> polygon, std::string_view type);
    // As NavGrid::set_layer and remove_layer: terrain over everything else that can be taken away.
    bool set_layer(std::uint32_t key, std::span<const Vec3> polygon, std::string_view type);
    void remove_layer(std::uint32_t key);
    bool has_dirty_tiles() const noexcept;
    // Exclusive with queries. Returns the number of tile locations rebuilt.
    std::size_t rebuild_dirty_tiles();
    // Whether the segment crosses a tile the last rebuild replaced.
    bool rebuilt_touches(Vec3 a, Vec3 b) const noexcept;

    // Strict endpoints by default. When allow_partial is true, a cut-off destination
    // returns the closest reachable point on the corridor instead of failing.
    // Reserve out for allocation-free reuse. Snap explicitly with nearest_passable
    // (horizontal distance) when off the mesh.
    bool find_path(MoverClass c, Vec3 from, Vec3 to, NavMeshScratch& scratch, std::vector<Vec3>& out,
                   bool allow_partial = false) const;
    std::optional<Vec3> nearest_passable(MoverClass c, Vec3 p, float max_distance,
                                         NavMeshScratch& scratch) const;
    bool line_passable(MoverClass c, Vec3 a, Vec3 b, NavMeshScratch& scratch) const;
    // `z` picks the layer at a bridge.
    float speed(MoverClass c, float x, float y, NavMeshScratch& scratch, float z = 0) const;

    // The full oriented footprint must be covered by terrain this class can use.
    // At a bridge, pass the `level` (height) the footprint stands on: only that layer counts.
    bool footprint_passable(MoverClass c, WalkRect rect,
                            float level = std::numeric_limits<float>::quiet_NaN()) const;

    struct DebugTriangle {
        Vec3 a, b, c;
        std::uint8_t area = 0;
        bool passable = false;
    };
    // World-space polygon fans in the tiles touching the requested square.
    std::vector<DebugTriangle> debug_polygons(Vec3 centre, float radius, MoverClass c,
                                              std::size_t limit = 512) const;

    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] std::size_t tile_count() const noexcept;
    // NavGrid terrain index (4 + TerrainTypes index for named areas), or kOutside
    // when no polygon covers this point. Does not snap to nearby polygons.
    [[nodiscard]] std::uint8_t area_at(float x, float y) const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace oe::sim

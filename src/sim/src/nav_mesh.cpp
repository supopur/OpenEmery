#include "oe/sim/nav_mesh.hpp"

#include "nav_mesh_coordinates.hpp"
#include "nav_polygon.hpp"

#include "oe/sim/nav_grid.hpp"
#include "oe/sim/vec.hpp"

#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <atomic>
#include <thread>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <vector>

namespace oe::sim {
namespace detail {

// Rotate Z-up to Y-up without changing handedness or world units.
std::array<float, 3> to_recast(Vec3 point) {
    return {point.x, point.z, -point.y};
}

Vec3 from_recast(const float point[3]) {
    return {point[0], -point[2], point[1]};
}

} // namespace detail
namespace {
using detail::from_recast;
using detail::to_recast;

// 62.5 units/metre. A person needs 112 units of clearance, radius 16,
// and can step up 24 units. The halo keeps erosion continuous across seams.
constexpr float kCell = 16, kVertical = 4, kSlope = 45;
constexpr int kHeight = 28, kRadius = 1, kClimb = 6;
constexpr int kTile = 64, kBorder = kRadius + 3, kSide = kTile + 2 * kBorder;
constexpr float kSize = kTile * kCell;
using Point = std::array<float, 3>;

struct Areas {
    std::array<unsigned char, 256> encode{};
    std::array<std::uint8_t, 64> decode{};
    unsigned char next = 1;

    std::array<unsigned short, 64> flags{};

    bool include(std::uint8_t type) {
        if (type && !encode[type]) {
            if (next == RC_WALKABLE_AREA) {
                return false;
            }
            encode[type] = next;
            decode[next++] = type;
        }
        return true;
    }
};

// The compact field and contours use whole bytes. Split regions on
// footprints, then strip the extra bit before writing six-bit Detour areas.
constexpr unsigned char kBlocked = 64;

struct Tile {
    std::unique_ptr<unsigned char, decltype(&dtFree)> data{nullptr, dtFree};
    int size = 0;
};

bool serialize(rcPolyMesh& mesh, int tx, int ty, const Areas& areas, Tile& out) {
    for (int i = 0; i < mesh.npolys; ++i) {
        const bool blocked = mesh.areas[i] & kBlocked;
        mesh.areas[i] &= ~kBlocked;
        mesh.flags[i] = areas.flags[mesh.areas[i]];
        if (blocked) {
            for (auto c : {MoverClass::Civilian, MoverClass::Squad, MoverClass::Animal}) {
                mesh.flags[i] &= static_cast<unsigned short>(~(1u << static_cast<unsigned>(c)));
            }
        }
    }
    dtNavMeshCreateParams p{};
    p.verts = mesh.verts;
    p.vertCount = mesh.nverts;
    // Detour 1.6 aligns sections to four bytes. dtLink contains a 64-bit ref.
    // Pad the vertex section with one unused vertex if links would be misaligned.
    static_assert(sizeof(dtMeshHeader) % 4 == 0 && sizeof(dtPoly) % 4 == 0 && alignof(dtLink) <= 8);
    const auto offset = sizeof(dtMeshHeader) + sizeof(float) * 3 * mesh.nverts + sizeof(dtPoly) * mesh.npolys;
    std::vector<unsigned short> padded;
    if (offset % alignof(dtLink)) {
        padded.assign(mesh.verts, mesh.verts + mesh.nverts * 3);
        padded.resize(padded.size() + 3);
        p.verts = padded.data();
        ++p.vertCount;
    }
    p.polys = mesh.polys;
    p.polyAreas = mesh.areas;
    p.polyFlags = mesh.flags;
    p.polyCount = mesh.npolys;
    p.nvp = mesh.nvp;
    p.tileX = tx;
    p.tileY = ty;
    dtVcopy(p.bmin, mesh.bmin);
    dtVcopy(p.bmax, mesh.bmax);
    p.cs = kCell;
    p.ch = kVertical;
    p.walkableHeight = kHeight * kVertical;
    p.walkableRadius = kRadius * kCell;
    p.walkableClimb = kClimb * kVertical;
    p.buildBvTree = true;
    unsigned char* data = nullptr;
    if (!dtCreateNavMeshData(&p, &data, &out.size)) {
        return false;
    }
    out.data.reset(data);
    return true;
}

// Keep only the resolved tile stencils, including their seam halos. Open
// terrain restores ground and streets when a runtime gate opens.
struct Override {
    std::vector<Vec3> polygon;
    std::uint8_t type = 0; // zero restores open terrain
};

struct PolygonBounds {
    float min_x, min_y, max_x, max_y;
};

// A tile's polygons by place, so that a small query does not scan the whole tile (drivers'
// searches ask tens of millions of times). A polygon is listed in every bucket it reaches.
struct PolygonBuckets {
    static constexpr int kAcross = 8;
    float x = 0, y = 0;            // low corner of the tile's polygons
    float per_x = 0, per_y = 0;    // buckets per world unit
    std::array<std::vector<std::uint16_t>, kAcross * kAcross> items;

    static int index(float v, float low, float per) {
        return static_cast<int>(std::clamp((v - low) * per, 0.0f, static_cast<float>(kAcross - 1)));
    }
    int column(float v) const { return index(v, x, per_x); }
    int row(float v) const { return index(v, y, per_y); }

    void build(const std::vector<PolygonBounds>& bounds) {
        for (auto& list : items) {
            list.clear();
        }
        if (bounds.empty()) {
            return;
        }
        PolygonBounds all = bounds.front();
        for (const auto& b : bounds) {
            all = {std::min(all.min_x, b.min_x), std::min(all.min_y, b.min_y), std::max(all.max_x, b.max_x),
                   std::max(all.max_y, b.max_y)};
        }
        x = all.min_x;
        y = all.min_y;
        per_x = kAcross / std::max(1.0f, all.max_x - all.min_x);
        per_y = kAcross / std::max(1.0f, all.max_y - all.min_y);
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            const auto& b = bounds[i];
            for (int r = row(b.min_y); r <= row(b.max_y); ++r) {
                for (int c = column(b.min_x); c <= column(b.max_x); ++c) {
                    items[r * kAcross + c].push_back(static_cast<std::uint16_t>(i));
                }
            }
        }
    }
};

struct DeckCell {
    int cell = 0;
    float z = 0;
    std::uint8_t under = 0; // what lies below, where people fit under it
};

struct TileInput {
    std::vector<PolygonBounds> bounds; // installed tile's polygon order, world XY
    PolygonBuckets buckets;            // of `bounds`
    std::array<std::uint8_t, kSide * kSide> terrain{}, open{};
    std::vector<DeckCell> decks;
    std::map<NavMesh::WalkRect, unsigned> obstacles;
    std::vector<std::size_t> meshes;
    std::vector<std::shared_ptr<const Override>> edits;
    // Run-time areas over the tile, and its terrain without them once one touched it.
    std::vector<std::pair<std::uint32_t, std::shared_ptr<const Override>>> layers;
    std::unique_ptr<std::array<std::uint8_t, kSide * kSide>> under;
    bool dirty = false;
    bool footprints_changed = false;
};

struct Builder {
    model::Heightfield hf;
    Areas areas;
    Point origin{};
    float ceiling = 0;
    int nx = 0, ny = 0;
    std::vector<NavMesh::WalkMesh> meshes;
    std::vector<TileInput> inputs;

    Point corner(int tx, int ty) const {
        Point lo = origin;
        lo[0] += static_cast<float>(tx) * kSize - kBorder * kCell;
        lo[2] += static_cast<float>(ty) * kSize - kBorder * kCell;
        return lo;
    }

    Vec3 cell_centre(int tx, int ty, int i) const {
        auto p = corner(tx, ty);
        p[0] += (static_cast<float>(i % kSide) + .5f) * kCell;
        p[2] += (static_cast<float>(i / kSide) + .5f) * kCell;
        return from_recast(p.data());
    }

    void stencil(int tx, int ty, const NavGrid& grid, Vec2 extent) {
        auto& input = inputs[ty * nx + tx];
        for (int i = 0; i < kSide * kSide; ++i) {
            const auto [x, y, height] = cell_centre(tx, ty, i);
            const auto cell = grid.cell_at(x, y);
            if (!cell || x - hf.origin.x >= extent.x || y - hf.origin.y >= extent.y) {
                continue;
            }
            input.open[i] = grid.open_type(*cell);
            if (input.open[i]) {
                input.terrain[i] = grid.type_of_cell(*cell);
                if (auto deck = grid.deck_height(x, y)) {
                    input.decks.push_back({i, *deck, grid.under_type(*cell)});
                }
            }
        }
    }

    bool rasterize(int tx, int ty, rcContext& ctx, rcHeightfield& field) const;
    bool build_tile(int tx, int ty, Tile& out) const;
};

bool Builder::rasterize(int tx, int ty, rcContext& ctx, rcHeightfield& field) const {
    const auto a = from_recast(field.bmin), b = from_recast(field.bmax);
    auto index = [&](float distance, unsigned limit) {
        return static_cast<unsigned>(std::clamp(distance / hf.spacing, 0.f, static_cast<float>(limit)));
    };
    const auto x0 = index(a.x - hf.origin.x, hf.width - 1);
    const auto y0 = index(b.y - hf.origin.y, hf.height - 1);
    const auto x1 = index(b.x - hf.origin.x, hf.width - 2) + 1;
    const auto y1 = index(a.y - hf.origin.y, hf.height - 2) + 1;
    auto vertex = [&](unsigned x, unsigned y) {
        return to_recast({hf.origin.x + static_cast<float>(x) * hf.spacing,
                          hf.origin.y + static_cast<float>(y) * hf.spacing,
                          hf.heights[std::size_t{y} * hf.width + x]});
    };
    constexpr int triangles[]{0, 1, 2, 0, 2, 3};
    for (auto y = y0; y < y1; ++y) {
        for (auto x = x0; x < x1; ++x) {
            float verts[12];
            dtVcopy(verts, vertex(x, y).data());
            dtVcopy(verts + 3, vertex(x + 1, y).data());
            dtVcopy(verts + 6, vertex(x + 1, y + 1).data());
            dtVcopy(verts + 9, vertex(x, y + 1).data());
            unsigned char ids[2]{};
            rcMarkWalkableTriangles(&ctx, kSlope, verts, 4, triangles, 2, ids);
            if (!rcRasterizeTriangles(&ctx, verts, 4, triangles, ids, 2, field, kClimb)) {
                return false;
            }
        }
    }
    const auto& input = inputs[ty * nx + tx];
    std::vector<float> mesh_verts;
    std::vector<int> mesh_tris;
    std::vector<unsigned char> mesh_ids;
    for (const std::size_t idx : input.meshes) {
        const auto& m = meshes[idx];
        const int nverts = static_cast<int>(m.vertices.size());
        const int ntris = static_cast<int>(m.indices.size() / 3);
        if (nverts <= 0 || ntris <= 0) {
            continue;
        }
        mesh_verts.resize(static_cast<std::size_t>(nverts) * 3);
        for (int i = 0; i < nverts; ++i) {
            const auto p = to_recast(m.vertices[i]);
            mesh_verts[3 * i + 0] = p[0];
            mesh_verts[3 * i + 1] = p[1];
            mesh_verts[3 * i + 2] = p[2];
        }
        mesh_tris.resize(static_cast<std::size_t>(ntris) * 3);
        for (int i = 0; i < ntris * 3; ++i) {
            mesh_tris[i] = static_cast<int>(m.indices[i]);
        }
        mesh_ids.assign(static_cast<std::size_t>(ntris), RC_NULL_AREA);
        if (m.walkable) {
            rcMarkWalkableTriangles(&ctx, kSlope, mesh_verts.data(), nverts, mesh_tris.data(), ntris, mesh_ids.data());
        }
        if (!rcRasterizeTriangles(&ctx, mesh_verts.data(), nverts, mesh_tris.data(), mesh_ids.data(), ntris, field,
                                  kClimb)) {
            return false;
        }
    }
    return true;
}

bool Builder::build_tile(int tx, int ty, Tile& out) const {
    rcContext ctx(false);
    const auto lo = corner(tx, ty);
    const auto& input = inputs[ty * nx + tx];
    const Point hi{lo[0] + kSide * kCell, ceiling, lo[2] + kSide * kCell};
    rcHeightfield field;
    if (!rcCreateHeightfield(&ctx, field, kSide, kSide, lo.data(), hi.data(), kCell, kVertical) ||
        !rasterize(tx, ty, ctx, field)) {
        return false;
    }

    auto centre = [&](int x, int z, float height) {
        return Point{lo[0] + (static_cast<float>(x) + .5f) * kCell, height,
                     lo[2] + (static_cast<float>(z) + .5f) * kCell};
    };
    std::array<unsigned char, kSide * kSide> ids{};
    for (int i = 0; i < kSide * kSide; ++i) {
        ids[i] = areas.encode[input.terrain[i]];
    }
    // Paint each oriented footprint only inside its projected bounds.
    const auto start = from_recast(centre(0, 0, 0).data());
    auto limit = [](float d) {
        return static_cast<int>(std::clamp(d / kCell, 0.f, static_cast<float>(kSide - 1)));
    };
    for (const auto& entry : input.obstacles) {
        const auto& r = entry.first;
        const float c = std::cos(r.heading), s = std::sin(r.heading);
        const float ex = std::abs(c) * r.half_length + std::abs(s) * r.half_width;
        const float ey = std::abs(s) * r.half_length + std::abs(c) * r.half_width;
        // Test the whole cell so even a thin door between centres stays solid.
        const float half = kCell * .5f;
        const float reach = half * (std::abs(c) + std::abs(s));
        const int last_x = limit(r.x - start.x + ex + half);
        const int last_z = limit(start.y - r.y + ey + half);
        for (int z = limit(start.y - r.y - ey - half); z <= last_z; ++z) {
            for (int x = limit(r.x - start.x - ex - half); x <= last_x; ++x) {
                const auto p = from_recast(centre(x, z, 0).data());
                const float dx = p.x - r.x, dy = p.y - r.y;
                auto& id = ids[z * kSide + x];
                if (id && std::abs(dx) < ex + half && std::abs(dy) < ey + half &&
                    std::abs(dx * c + dy * s) < r.half_length + reach &&
                    std::abs(dy * c - dx * s) < r.half_width + reach) {
                    id |= kBlocked;
                }
            }
        }
    }
    // A deck replaces what is in its column, but ground with a person's height under it stays:
    // a second layer. `split` marks its cells, with a height between the two.
    std::vector<std::pair<std::size_t, float>> split;
    for (std::size_t d = 0; d < input.decks.size(); ++d) {
        const auto& [i, deck, under] = input.decks[d];
        const auto top = static_cast<unsigned short>(std::clamp(
            std::ceil((deck - lo[1]) / kVertical), 1.f, static_cast<float>(RC_SPAN_MAX_HEIGHT)));
        rcSpan* kept = nullptr;
        for (rcSpan* span = field.spans[i]; span && static_cast<int>(span->smax) + kHeight < top;
             span = span->next) {
            kept = span;
        }
        if (kept) {
            kept->next = nullptr;
            split.emplace_back(d, lo[1] + static_cast<float>(top - kHeight / 2) * kVertical);
        } else {
            field.spans[i] = nullptr;
        }
        if (!rcAddSpan(&ctx, field, i % kSide, i / kSide, static_cast<unsigned short>(top - 1), top,
                       RC_WALKABLE_AREA, kClimb)) {
            return false;
        }
    }
    if (rcGetHeightFieldSpanCount(&ctx, field) == 0) {
        return true;
    }
    rcCompactHeightfield compact;
    if (!rcBuildCompactHeightfield(&ctx, kHeight, kClimb, field, compact)) {
        return false;
    }
    // Mark horizontal runs, preserving null spans from the slope test.
    for (int z = 0; z < kSide; ++z) {
        for (int x = 0; x < kSide;) {
            const auto id = ids[z * kSide + x];
            int end = x + 1;
            while (end < kSide && ids[z * kSide + end] == id) {
                ++end;
            }
            rcMarkBoxArea(&ctx, centre(x, z, lo[1]).data(), centre(end - 1, z, hi[1]).data(), id, compact);
            x = end;
        }
    }
    for (const auto& [d, height] : split) {
        const auto& deck = input.decks[d];
        const int x = deck.cell % kSide, z = deck.cell / kSide;
        const auto id = static_cast<unsigned char>(areas.encode[deck.under] | (ids[deck.cell] & kBlocked));
        rcMarkBoxArea(&ctx, centre(x, z, lo[1]).data(), centre(x, z, height).data(), id, compact);
    }
    rcContourSet contours;
    if (!rcErodeWalkableArea(&ctx, kRadius, compact) ||
        !rcBuildRegionsMonotone(&ctx, compact, kBorder, 0, 0) ||
        !rcBuildContours(&ctx, compact, .5f, 16, contours)) {
        return false;
    }
    if (!contours.nconts) {
        return true;
    }
    rcPolyMesh mesh;
    return rcBuildPolyMesh(&ctx, contours, DT_VERTS_PER_POLYGON, mesh) &&
           (!mesh.npolys || serialize(mesh, tx, ty, areas, out));
}

} // namespace

struct NavMesh::Impl : Builder {
    dtNavMesh mesh;
    float width = 0, height = 0;
    model::TerrainTypes types;
    std::vector<int> dirty;
    std::vector<int> rebuilt; // by the last rebuild
    std::array<dtQueryFilter, model::kMoverClassCount> filters;
    std::array<std::array<float, model::kMoverClassCount>, 256> speeds{};
    std::size_t count = 0;

    void configure(std::uint8_t type, unsigned char id, const model::TerrainType& terrain) {
        areas.decode[id] = type;
        for (unsigned c = 0; c < model::kMoverClassCount; ++c) {
            const float factor = terrain.speed[c];
            if (factor > 0 && std::isfinite(factor)) {
                areas.flags[id] |= static_cast<unsigned short>(1u << c);
                speeds[type][c] = factor;
                const auto mover = static_cast<MoverClass>(c);
                const bool pedestrian = mover == MoverClass::Civilian || mover == MoverClass::Squad;
                const float weight = pedestrian && type == NavGrid::kRoad ? 1.2f : 1.f;
                filters[c].setAreaCost(id, weight / factor);
            }
        }
    }

    template <class Visit>
    void visit_polygons(PolygonBounds box, Visit visit) const {
        const auto low = to_recast({box.min_x, box.max_y, 0});
        const auto high = to_recast({box.max_x, box.min_y, 0});
        int x0, y0, x1, y1;
        mesh.calcTileLoc(low.data(), &x0, &y0);
        mesh.calcTileLoc(high.data(), &x1, &y1);
        for (int y = std::max(y0, 0); y <= y1 && y < ny; ++y) {
            for (int x = std::max(x0, 0); x <= x1 && x < nx; ++x) {
                const auto* tile = mesh.getTileAt(x, y, 0);
                if (!tile) {
                    continue;
                }
                const auto& input = inputs[y * nx + x];
                const auto& buckets = input.buckets;
                const int c0 = buckets.column(box.min_x), c1 = buckets.column(box.max_x);
                const int r0 = buckets.row(box.min_y), r1 = buckets.row(box.max_y);
                for (int r = r0; r <= r1; ++r) {
                    for (int c = c0; c <= c1; ++c) {
                        for (const std::uint16_t i : buckets.items[r * PolygonBuckets::kAcross + c]) {
                            const auto& b = input.bounds[i];
                            if (b.max_x < box.min_x || b.min_x > box.max_x ||
                                b.max_y < box.min_y || b.min_y > box.max_y) {
                                continue;
                            }
                            // Once: in the first bucket the polygon and the box share.
                            if (c != std::max(c0, buckets.column(b.min_x)) ||
                                r != std::max(r0, buckets.row(b.min_y))) {
                                continue;
                            }
                            visit(*tile, tile->polys[i]);
                        }
                    }
                }
            }
        }
    }

    template <class Edit>
    void overlap(Vec3 low, Vec3 high, Edit edit) {
        const auto a = to_recast({low.x, high.y, 0}), b = to_recast({high.x, low.y, 0});
        const float halo = kBorder * kCell;
        int x0, y0, x1, y1;
        const Point first{a[0] - halo, 0, a[2] - halo}, last{b[0] + halo, 0, b[2] + halo};
        mesh.calcTileLoc(first.data(), &x0, &y0);
        mesh.calcTileLoc(last.data(), &x1, &y1);
        for (int y = std::max(y0, 0); y <= y1 && y < ny; ++y) {
            for (int x = std::max(x0, 0); x <= x1 && x < nx; ++x) {
                const int index = y * nx + x;
                auto& input = inputs[index];
                if (edit(input, x, y) && !input.dirty) {
                    dirty.push_back(index);
                    input.dirty = true;
                }
            }
        }
    }

    void obstacle(WalkRect r, bool add, bool bulk = false) {
        if (!(std::abs(r.x) <= 2e6f && std::abs(r.y) <= 2e6f && r.half_length > 0 &&
              r.half_width > 0 && r.half_length <= 2e6f && r.half_width <= 2e6f &&
              std::isfinite(r.heading))) {
            return;
        }
        const float c = std::cos(r.heading), s = std::sin(r.heading);
        const float ex = std::abs(c) * r.half_length + std::abs(s) * r.half_width;
        const float ey = std::abs(s) * r.half_length + std::abs(c) * r.half_width;
        overlap({r.x - ex, r.y - ey, 0}, {r.x + ex, r.y + ey, 0}, [&](TileInput& t, int x, int y) {
            // The broad phase checked world axes. Check the rectangle axes too.
            const auto p = from_recast(corner(x, y).data());
            const float half = kSide * kCell * .5f;
            const float dx = p.x + half - r.x, dy = p.y - half - r.y;
            const float reach = half * (std::abs(c) + std::abs(s));
            if (std::abs(dx * c + dy * s) > reach + r.half_length ||
                std::abs(dy * c - dx * s) > reach + r.half_width) {
                return false;
            }
            if (add) {
                if (++t.obstacles[r] != 1 || bulk) {
                    return false;
                }
                t.footprints_changed = true;
                return true;
            }
            auto it = t.obstacles.find(r);
            if (it == t.obstacles.end() || --it->second) {
                return false;
            }
            t.obstacles.erase(it);
            t.footprints_changed = true;
            return true;
        });
    }

    bool replace(int x, int y, Tile& tile) {
        if (const auto old = mesh.getTileRefAt(x, y, 0)) {
            if (dtStatusFailed(mesh.removeTile(old, nullptr, nullptr))) {
                return false;
            }
            --count;
        }
        auto& bounds = inputs[y * nx + x].bounds;
        bounds.clear();
        inputs[y * nx + x].buckets.build(bounds);
        if (tile.data) {
            if (dtStatusFailed(mesh.addTile(tile.data.get(), tile.size, DT_TILE_FREE_DATA, 0, nullptr))) {
                return false;
            }
            tile.data.release();
            // Cache once per rebuild. Hybrid A* can test thousands of poses in one tile.
            const auto* installed = mesh.getTileAt(x, y, 0);
            if (!installed) {
                return false;
            }
            bounds.reserve(installed->header->polyCount);
            for (int i = 0; i < installed->header->polyCount; ++i) {
                const auto& poly = installed->polys[i];
                const auto first = from_recast(installed->verts + 3 * poly.verts[0]);
                PolygonBounds b{first.x, first.y, first.x, first.y};
                for (int j = 1; j < poly.vertCount; ++j) {
                    const auto p = from_recast(installed->verts + 3 * poly.verts[j]);
                    b.min_x = std::min(b.min_x, p.x);
                    b.min_y = std::min(b.min_y, p.y);
                    b.max_x = std::max(b.max_x, p.x);
                    b.max_y = std::max(b.max_y, p.y);
                }
                bounds.push_back(b);
            }
            inputs[y * nx + x].buckets.build(bounds);
            ++count;
        }
        return true;
    }
};

NavMesh::NavMesh() = default;
NavMesh::~NavMesh() = default;
NavMesh::NavMesh(NavMesh&&) noexcept = default;
NavMesh& NavMesh::operator=(NavMesh&&) noexcept = default;

bool NavMesh::WalkMesh::valid() const {
    if (vertices.empty() || indices.empty() || indices.size() % 3 != 0) return false;
    const auto bounded = [](float v) { return std::abs(v) <= 1'000'000; };
    return std::ranges::all_of(vertices, [&](Vec3 v) {
        return bounded(v.x) && bounded(v.y) && bounded(v.z);
    }) && std::ranges::all_of(indices, [&](auto index) { return index < vertices.size(); });
}

NavMesh NavMesh::build(const model::Map& map, const Options& options) {
    const auto& hf = map.terrain;
    if (hf.width < 2 || hf.height < 2 || hf.heights.size() != std::size_t{hf.width} * hf.height ||
        !(hf.spacing > 0)) {
        return {};
    }
    const Vec2 extent{static_cast<float>(hf.width - 1) * hf.spacing,
                      static_cast<float>(hf.height - 1) * hf.spacing};
    // Bound the temporary grid and reject coordinates unsafe for rasterization.
    auto valid = [](float v) { return std::abs(v) <= 1'000'000; };
    if (!valid(hf.origin.x) || !valid(hf.origin.y) || !(extent.x <= 65536 && extent.y <= 65536)) {
        return {};
    }
    float bottom = hf.heights.front(), top = bottom;
    auto include = [&](float h) {
        bottom = std::min(bottom, h);
        top = std::max(top, h);
        return valid(h);
    };
    if (!std::all_of(hf.heights.begin(), hf.heights.end(), include)) {
        return {};
    }
    for (const auto& e : map.entities) {
        if (e.kind == model::MapEntityKind::Street) {
            for (const auto& p : e.points) {
                if (!valid(p.x) || !valid(p.y) || !include(p.z)) {
                    return {};
                }
            }
            if (!std::all_of(e.widths.begin(), e.widths.end(), valid)) {
                return {};
            }
        } else if (e.kind == model::MapEntityKind::VirtualObject && e.area) {
            for (const auto& p : e.area->points) {
                if (!valid(p.x) || !valid(p.y)) {
                    return {};
                }
            }
        }
    }
    for (const auto& m : options.meshes) {
        if (!m.valid()) {
            continue;
        }
        for (const auto& v : m.vertices) {
            include(v.z);
        }
    }
    bottom -= kVertical;
    top += kVertical;
    if (top - bottom >= RC_SPAN_MAX_HEIGHT * kVertical) {
        return {};
    }

    auto impl = std::make_unique<Impl>();
    auto grid = NavGrid::build(map, {kCell, options.terrain_types});
    if (options.terrain_types) {
        impl->types = *options.terrain_types;
    }
    for (auto type : {NavGrid::kLand, NavGrid::kWater, NavGrid::kRoad}) {
        impl->areas.include(type);
    }
    for (std::uint32_t i = 0; i < grid.width() * grid.height(); ++i) {
        if (!impl->areas.include(grid.type_of_cell(i)) || !impl->areas.include(grid.under_type(i))) {
            return {};
        }
    }
    static_assert(model::kMoverClassCount <= 16);
    for (unsigned c = 0; c < model::kMoverClassCount; ++c) {
        const auto bit = static_cast<unsigned short>(1u << c);
        auto& filter = impl->filters[c];
        filter.setIncludeFlags(bit);
    }
    for (unsigned char id = 1; id < impl->areas.next; ++id) {
        const auto type = impl->areas.decode[id];
        impl->configure(type, id, grid.types()[type]);
    }
    const auto origin = to_recast({hf.origin.x, hf.origin.y + static_cast<float>(grid.height()) * kCell,
                                   bottom});
    const int nx = static_cast<int>(std::ceil(extent.x / kSize));
    const int ny = static_cast<int>(std::ceil(extent.y / kSize));
    impl->width = static_cast<float>(nx) * kSize;
    impl->height = static_cast<float>(ny) * kSize;
    dtNavMeshParams params{};
    dtVcopy(params.orig, origin.data());
    params.tileWidth = params.tileHeight = kSize;
    params.maxTiles = nx * ny;
    params.maxPolys = 2 * kTile * kTile;
    if (dtStatusFailed(impl->mesh.init(&params))) {
        return {};
    }
    impl->hf = hf;
    impl->origin = origin;
    impl->ceiling = top;
    impl->nx = nx;
    impl->ny = ny;
    impl->inputs.resize(nx * ny);
    for (const auto& m : options.meshes) {
        if (!m.valid()) continue;
        float min_x = m.vertices.front().x, max_x = min_x;
        float min_y = m.vertices.front().y, max_y = min_y;
        for (const auto& v : m.vertices) {
            min_x = std::min(min_x, v.x);
            max_x = std::max(max_x, v.x);
            min_y = std::min(min_y, v.y);
            max_y = std::max(max_y, v.y);
        }
        const std::size_t mesh_idx = impl->meshes.size();
        impl->meshes.push_back(m);
        impl->overlap({min_x, min_y, 0}, {max_x, max_y, 0}, [mesh_idx](TileInput& t, int, int) {
            t.meshes.push_back(mesh_idx);
            return false;
        });
    }
    for (const auto& r : options.obstacles) {
        impl->obstacle(r, true, true);
    }
    // Workers own disjoint slots. Insert in row order for deterministic poly refs.
    const int count = nx * ny;
    std::vector<Tile> tiles(static_cast<std::size_t>(count));
    std::atomic<int> next{0};
    std::atomic<bool> failed{false};
    auto work = [&] {
        while (!failed.load()) {
            const int i = next.fetch_add(1);
            if (i >= count) {
                break;
            }
            impl->stencil(i % nx, i / nx, grid, extent);
            if (!impl->build_tile(i % nx, i / nx, tiles[i])) {
                failed = true;
            }
        }
    };
    const unsigned wanted = options.threads ? options.threads : std::thread::hardware_concurrency();
    const unsigned workers = std::min(static_cast<unsigned>(count), std::clamp(wanted, 1u, 8u));
    {
        std::vector<std::jthread> pool;
        for (unsigned i = 1; i < workers; ++i) {
            pool.emplace_back(work);
        }
        work();
    }
    if (failed) {
        return {};
    }
    for (int i = 0; i < count; ++i) {
        if (!impl->replace(i % nx, i / nx, tiles[i])) {
            return {};
        }
    }
    NavMesh result;
    result.impl_ = std::move(impl);
    return result;
}

namespace {

// The override of a polygon with a terrain type, or null if the type cannot be used.
template <class Impl>
std::shared_ptr<Override> make_override(Impl& impl, std::span<const Vec3> polygon, std::string_view name,
                                        Vec3& low, Vec3& high) {
    if (polygon.size() < 3) {
        return nullptr;
    }
    const auto* type = impl.types.find(name);
    if (!type || type - impl.types.types.data() >= 251) {
        return nullptr;
    }
    low = high = polygon.front();
    for (auto p : polygon) {
        if (!(std::abs(p.x) <= 2e6f && std::abs(p.y) <= 2e6f)) {
            return nullptr;
        }
        low.x = std::min(low.x, p.x);
        low.y = std::min(low.y, p.y);
        high.x = std::max(high.x, p.x);
        high.y = std::max(high.y, p.y);
    }
    auto edit = std::make_shared<Override>();
    edit->polygon.assign(polygon.begin(), polygon.end());
    if (!(type->speed_of(MoverClass::Car) > 0 && type->speed_of(MoverClass::Boat) > 0)) {
        const auto index = static_cast<std::uint8_t>(4 + (type - impl.types.types.data()));
        if (!impl.areas.encode[index]) {
            if (!impl.areas.include(index)) {
                return nullptr;
            }
            impl.configure(index, impl.areas.encode[index], *type);
        }
        edit->type = index;
    }
    return edit;
}

} // namespace

void NavMesh::add_obstacle(WalkRect rect) {
    if (impl_) {
        impl_->obstacle(rect, true);
    }
}

void NavMesh::remove_obstacle(WalkRect rect) {
    if (impl_) {
        impl_->obstacle(rect, false);
    }
}

bool NavMesh::set_area_terrain(std::span<const Vec3> polygon, std::string_view name) {
    if (!impl_) {
        return false;
    }
    Vec3 low, high;
    const auto edit = make_override(*impl_, polygon, name, low, high);
    if (!edit) {
        return false;
    }
    impl_->overlap(low, high, [&](TileInput& input, int, int) {
        input.edits.push_back(edit);
        return true;
    });
    return true;
}

bool NavMesh::set_layer(std::uint32_t key, std::span<const Vec3> polygon, std::string_view name) {
    if (!impl_) {
        return false;
    }
    Vec3 low, high;
    const auto edit = make_override(*impl_, polygon, name, low, high);
    if (!edit) {
        return false;
    }
    remove_layer(key);
    impl_->overlap(low, high, [&](TileInput& input, int, int) {
        input.layers.emplace_back(key, edit);
        return true;
    });
    return true;
}

void NavMesh::remove_layer(std::uint32_t key) {
    if (!impl_) {
        return;
    }
    for (std::size_t i = 0; i < impl_->inputs.size(); ++i) {
        auto& input = impl_->inputs[i];
        if (std::erase_if(input.layers, [key](const auto& l) { return l.first == key; }) && !input.dirty) {
            impl_->dirty.push_back(static_cast<int>(i));
            input.dirty = true;
        }
    }
}

bool NavMesh::has_dirty_tiles() const noexcept {
    return impl_ && !impl_->dirty.empty();
}

std::size_t NavMesh::rebuild_dirty_tiles() {
    if (!impl_) {
        return 0;
    }
    std::size_t count = 0;
    impl_->rebuilt.clear();
    for (int index : impl_->dirty) {
        const int x = index % impl_->nx, y = index / impl_->nx;
        auto& input = impl_->inputs[index];
        bool changed = input.footprints_changed;
        const auto apply = [&](const Override& edit) {
            for (int i = 0; i < kSide * kSide; ++i) {
                const auto p = impl_->cell_centre(x, y, i);
                if (input.open[i] && point_in_polygon(edit.polygon, p.x, p.y)) {
                    const auto type = edit.type ? edit.type : input.open[i];
                    changed |= input.terrain[i] != type;
                    input.terrain[i] = type;
                }
            }
        };
        // Edits go under the layers: take them off, edit, and put them back.
        const bool layered = input.under || !input.layers.empty();
        std::array<std::uint8_t, kSide * kSide> before{};
        if (layered) {
            before = input.terrain;
            if (input.under) {
                input.terrain = *input.under;
            }
        }
        for (const auto& edit : input.edits) {
            apply(*edit);
        }
        if (layered) {
            if (input.layers.empty()) {
                input.under.reset();
            } else {
                input.under = std::make_unique<std::array<std::uint8_t, kSide * kSide>>(input.terrain);
                for (const auto& layer : input.layers) {
                    apply(*layer.second);
                }
            }
            changed = input.footprints_changed || input.terrain != before;
        }
        input.edits.clear();
        input.dirty = false;
        input.footprints_changed = false;
        if (!changed) {
            continue; // The polygon's bounds overlapped, but no terrain changed.
        }
        ++count;
        impl_->rebuilt.push_back(index);
        Tile tile;
        if (!impl_->build_tile(x, y, tile) || !impl_->replace(x, y, tile)) {
            impl_.reset(); // A partial update cannot safely serve queries. Use grid fallback.
            return 0;
        }
    }
    impl_->dirty.clear();
    return count;
}

bool NavMesh::rebuilt_touches(Vec3 a, Vec3 b) const noexcept {
    if (!impl_) {
        return false;
    }
    const auto origin = from_recast(impl_->origin.data());
    const float dx = b.x - a.x, dy = b.y - a.y;
    return std::ranges::any_of(impl_->rebuilt, [&](int index) {
        const int x = index % impl_->nx, y = index / impl_->nx;
        const float x0 = origin.x + static_cast<float>(x) * kSize - kCell;
        const float y0 = origin.y - static_cast<float>(y + 1) * kSize - kCell;
        // Clip the segment to the tile's box.
        float t0 = 0, t1 = 1;
        const auto clip = [&](float from, float delta, float low) {
            const float high = low + kSize + 2 * kCell;
            if (delta == 0) {
                return from >= low && from <= high;
            }
            const float u = (low - from) / delta, v = (high - from) / delta;
            t0 = std::max(t0, std::min(u, v));
            t1 = std::min(t1, std::max(u, v));
            return t0 <= t1;
        };
        return clip(a.x, dx, x0) && clip(a.y, dy, y0);
    });
}

bool NavMesh::empty() const noexcept {
    return tile_count() == 0;
}

std::size_t NavMesh::tile_count() const noexcept {
    return impl_ ? impl_->count : 0;
}

std::uint8_t NavMesh::area_at(float x, float y) const noexcept {
    if (empty() || !(std::abs(x) <= 2'000'000 && std::abs(y) <= 2'000'000)) {
        return NavGrid::kOutside;
    }
    const auto point = to_recast({x, y, 0});
    const auto& mesh = impl_->mesh;
    int tx, ty;
    mesh.calcTileLoc(point.data(), &tx, &ty);
    const auto* tile = mesh.getTileAt(tx, ty, 0);
    if (!tile) {
        return NavGrid::kOutside;
    }
    std::uint8_t found = NavGrid::kOutside;
    float height = std::numeric_limits<float>::lowest(); // at a bridge the upper layer answers
    for (int i = 0; i < tile->header->polyCount; ++i) {
        const auto& poly = tile->polys[i];
        float verts[3 * DT_VERTS_PER_POLYGON];
        for (int j = 0; j < poly.vertCount; ++j) {
            dtVcopy(verts + 3 * j, tile->verts + 3 * poly.verts[j]);
        }
        if (verts[1] > height && dtPointInPolygon(point.data(), verts, poly.vertCount)) {
            found = impl_->areas.decode[poly.getArea()];
            height = verts[1];
        }
    }
    return found;
}

namespace {
constexpr int kNodes = 16384;
constexpr float kTolerance = .01f;

bool valid_position(Vec3 p) {
    return std::abs(p.x) <= 2'000'000 && std::abs(p.y) <= 2'000'000 && std::abs(p.z) <= 2'000'000;
}

Point search_box(float radius) {
    return to_recast({radius, -radius, 4'000'000});
}

constexpr float kSame = .01f; // squared distances this close are the same place (two layers)
constexpr float kLayerBand = 96; // a polygon this far off a level belongs to another layer

// Detour ranks by 3D distance. Placement uses horizontal distance even when
// the caller supplies z=0 on a hillside or next to a bridge.
struct Closest final : dtPolyQuery {
    const dtNavMeshQuery& query;
    Point point;
    float best;
    float best_height = std::numeric_limits<float>::max(); // off `point`'s, among equals
    std::optional<Vec3> result;

    Closest(const dtNavMeshQuery& q, Point p, float radius) : query(q), point(p), best(radius * radius) {}

    void process(const dtMeshTile*, dtPoly**, dtPolyRef* refs, int count) override {
        for (int i = 0; i < count; ++i) {
            Point candidate;
            if (dtStatusSucceed(query.closestPointOnPoly(refs[i], point.data(), candidate.data(), nullptr))) {
                const float d = dtVdist2DSqr(point.data(), candidate.data());
                const float height = std::abs(candidate[1] - point[1]);
                if (d < best - kSame || (d <= best + kSame && height <= best_height)) {
                    best = d;
                    best_height = height;
                    result = from_recast(candidate.data());
                }
            }
        }
    }
};
} // namespace

namespace {
// Clip each convex polygon in vehicle-local coordinates. One surface per column
// means the clipped areas add without overlap, even across a tile seam.
struct Local {
    double x, y;
};
using Outline = std::array<Local, DT_VERTS_PER_POLYGON + 4>;

template <class Distance>
int clip(const Outline& in, int n, Outline& out, Distance distance) {
    if (!n) {
        return 0;
    }
    int count = 0;
    Local a = in[n - 1];
    double da = distance(a);
    for (int i = 0; i < n; ++i) {
        const Local b = in[i];
        const double db = distance(b);
        if ((da < 0) != (db < 0)) {
            const double t = da / (da - db);
            out[count++] = {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)};
        }
        if (db >= 0) {
            out[count++] = b;
        }
        a = b;
        da = db;
    }
    return count;
}
} // namespace

bool NavMesh::footprint_passable(MoverClass c, WalkRect r, float level) const {
    const Vec3 centre{r.x, r.y, 0};
    const float radius = std::hypot(r.half_length, r.half_width);
    if (empty() || c >= MoverClass::Count || !valid_position(centre) || !std::isfinite(r.heading) ||
        !(r.half_length > 0 && r.half_width > 0 && radius <= 65536)) {
        return false;
    }
    const double co = std::cos(double(r.heading)), si = std::sin(double(r.heading));
    const auto& filter = impl_->filters[static_cast<unsigned>(c)];
    double covered = 0;
    const auto ex = static_cast<float>(std::abs(co) * r.half_length + std::abs(si) * r.half_width);
    const auto ey = static_cast<float>(std::abs(si) * r.half_length + std::abs(co) * r.half_width);
    const PolygonBounds box{r.x - ex, r.y - ey, r.x + ex, r.y + ey};
    impl_->visit_polygons(box, [&](const dtMeshTile& tile, const dtPoly& poly) {
        if (!(poly.flags & filter.getIncludeFlags())) {
            return;
        }
        Outline a, b;
        int n = poly.vertCount;
        float low = std::numeric_limits<float>::max(), high = std::numeric_limits<float>::lowest();
        for (int j = 0; j < n; ++j) {
            const auto p = from_recast(tile.verts + 3 * poly.verts[j]);
            const double x = double(p.x) - r.x, y = double(p.y) - r.y;
            a[j] = {co * x + si * y, co * y - si * x};
            low = std::min(low, p.z);
            high = std::max(high, p.z);
        }
        if (std::isfinite(level) && (low > level + kLayerBand || high < level - kLayerBand)) {
            return;
        }
        // Most polygons near a vehicle lie beside it or wholly under it: only a side they
        // reach over needs cutting.
        double x0 = a[0].x, x1 = x0, y0 = a[0].y, y1 = y0;
        for (int j = 1; j < n; ++j) {
            x0 = std::min(x0, a[j].x);
            x1 = std::max(x1, a[j].x);
            y0 = std::min(y0, a[j].y);
            y1 = std::max(y1, a[j].y);
        }
        if (x0 >= r.half_length || x1 <= -r.half_length || y0 >= r.half_width || y1 <= -r.half_width) {
            return;
        }
        const auto cut = [&](bool needed, auto distance) {
            if (needed) {
                n = clip(a, n, b, distance);
                std::copy_n(b.begin(), n, a.begin());
            }
        };
        cut(x0 < -r.half_length, [&](Local p) { return r.half_length + p.x; });
        cut(x1 > r.half_length, [&](Local p) { return r.half_length - p.x; });
        cut(y0 < -r.half_width, [&](Local p) { return r.half_width + p.y; });
        cut(y1 > r.half_width, [&](Local p) { return r.half_width - p.y; });
        double twice = 0;
        for (int j = 0; j < n; ++j) {
            const auto next = a[(j + 1) % n];
            twice += a[j].x * next.y - a[j].y * next.x;
        }
        covered += std::abs(twice) * 0.5;
    });
    return covered >= 4.0 * r.half_length * r.half_width * (1 - 1e-8);
}

std::vector<NavMesh::DebugTriangle> NavMesh::debug_polygons(Vec3 centre, float radius, MoverClass c,
                                                           std::size_t limit) const {
    std::vector<DebugTriangle> result;
    if (empty() || c >= MoverClass::Count || !valid_position(centre) || !(radius >= 0 && radius <= 65536)) {
        return result;
    }
    const auto flags = impl_->filters[static_cast<unsigned>(c)].getIncludeFlags();
    const PolygonBounds box{centre.x - radius, centre.y - radius, centre.x + radius, centre.y + radius};
    impl_->visit_polygons(box, [&](const dtMeshTile& tile, const dtPoly& poly) {
        const auto vertex = [&](int j) { return from_recast(tile.verts + 3 * poly.verts[j]); };
        for (int j = 2; j < poly.vertCount && result.size() < limit; ++j) {
            result.push_back({vertex(0), vertex(j - 1), vertex(j), impl_->areas.decode[poly.getArea()],
                              (poly.flags & flags) != 0});
        }
    });
    return result;
}

struct NavMeshScratch::Impl {
    dtNavMeshQuery query;
    dtPolyRef corridor[kNodes];
    float straight[3 * (kNodes + 2)];

    bool attach(const dtNavMesh& mesh) {
        return query.getAttachedNavMesh() == &mesh || dtStatusSucceed(query.init(&mesh, kNodes));
    }

    dtPolyRef project(Vec3 p, const dtQueryFilter& filter, Point& projected) const {
        if (!valid_position(p)) {
            return 0;
        }
        const auto point = to_recast(p);
        dtPolyRef ref = 0;
        if (dtStatusFailed(query.findNearestPoly(point.data(), search_box(kTolerance).data(), &filter,
                                                 &ref, projected.data())) ||
            !ref || dtVdist2DSqr(point.data(), projected.data()) > kTolerance * kTolerance) {
            return 0;
        }
        return ref;
    }
};

NavMeshScratch::NavMeshScratch() : impl_(std::make_unique<Impl>()) {
    // Preallocate Detour's node pools before binding the first mesh.
    impl_->query.init(nullptr, kNodes);
}
NavMeshScratch::~NavMeshScratch() = default;
NavMeshScratch::NavMeshScratch(NavMeshScratch&&) noexcept = default;
NavMeshScratch& NavMeshScratch::operator=(NavMeshScratch&&) noexcept = default;

float NavMesh::speed(MoverClass c, float x, float y, NavMeshScratch& scratch, float z) const {
    if (empty() || c >= MoverClass::Count || !scratch.impl_->attach(impl_->mesh)) {
        return 0;
    }
    const auto index = static_cast<unsigned>(c);
    Point projected;
    const auto ref = scratch.impl_->project({x, y, z}, impl_->filters[index], projected);
    unsigned char area = 0;
    if (!ref || dtStatusFailed(impl_->mesh.getPolyArea(ref, &area))) {
        return 0;
    }
    return impl_->speeds[impl_->areas.decode[area]][index];
}

std::optional<Vec3> NavMesh::nearest_passable(MoverClass c, Vec3 p, float radius,
                                              NavMeshScratch& scratch) const {
    if (empty() || c >= MoverClass::Count || !valid_position(p) || !(radius >= 0) ||
        !scratch.impl_->attach(impl_->mesh)) {
        return {};
    }
    const auto& query = scratch.impl_->query;
    const auto& filter = impl_->filters[static_cast<unsigned>(c)];
    Point projected;
    if (scratch.impl_->project(p, filter, projected) &&
        dtVdist2DSqr(to_recast(p).data(), projected.data()) == 0) {
        return from_recast(projected.data());
    }
    // Clip the box to the map so an extreme script radius cannot scan empty tiles.
    const auto& params = *impl_->mesh.getParams();
    const auto origin = from_recast(params.orig);
    const float x = std::clamp(p.x, origin.x, origin.x + impl_->width);
    const float y = std::clamp(p.y, origin.y - impl_->height, origin.y);
    if (std::hypot(x - p.x, y - p.y) > radius) {
        return {};
    }
    Closest closest(query, to_recast(p), radius);
    const auto centre = to_recast({x, y, p.z});
    const auto box = search_box(std::min(radius, std::max(impl_->width, impl_->height)));
    query.queryPolygons(centre.data(), box.data(), &filter, &closest);
    return closest.result;
}

bool NavMesh::line_passable(MoverClass c, Vec3 a, Vec3 b, NavMeshScratch& scratch) const {
    auto& s = *scratch.impl_;
    if (empty() || c >= MoverClass::Count || !s.attach(impl_->mesh)) {
        return false;
    }
    const auto& filter = impl_->filters[static_cast<unsigned>(c)];
    Point start, end;
    const auto ref = s.project(a, filter, start);
    dtRaycastHit hit{};
    hit.path = s.corridor;
    hit.maxPath = kNodes;
    const dtPolyRef last = ref ? s.project(b, filter, end) : dtPolyRef{0};
    if (!last || dtStatusFailed(s.query.raycast(ref, start.data(), end.data(), &filter, 0, &hit)) ||
        hit.t < 1) {
        return false;
    }
    // The ray runs along the surface: under a bridge it does not reach a point on the deck.
    Point there;
    return !hit.pathCount || s.corridor[hit.pathCount - 1] == last ||
           (dtStatusSucceed(s.query.closestPointOnPoly(s.corridor[hit.pathCount - 1], end.data(),
                                                       there.data(), nullptr)) &&
            std::abs(there[1] - end[1]) < kLayerBand);
}

bool NavMesh::find_path(MoverClass c, Vec3 from, Vec3 to, NavMeshScratch& scratch,
                        std::vector<Vec3>& out, bool allow_partial) const {
    out.clear();
    auto& s = *scratch.impl_;
    if (empty() || c >= MoverClass::Count || !s.attach(impl_->mesh)) {
        return false;
    }
    const auto& filter = impl_->filters[static_cast<unsigned>(c)];
    Point start, end;
    const auto first = s.project(from, filter, start);
    const auto last = s.project(to, filter, end);
    if (!first || !last) {
        return false;
    }
    int count = 0;
    const auto path = s.query.findPath(first, last, start.data(), end.data(), &filter,
                                       s.corridor, &count, kNodes);
    if (dtStatusFailed(path) || !count) {
        return false;
    }
    const bool partial = (path & (DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL)) != 0 ||
                         s.corridor[count - 1] != last;
    if (!allow_partial && partial) {
        return false;
    }
    Point end_pt = end;
    if (partial && dtStatusFailed(s.query.closestPointOnPoly(s.corridor[count - 1], end.data(),
                                                             end_pt.data(), nullptr))) {
        return false;
    }
    int points = 0;
    const auto funnel = s.query.findStraightPath(start.data(), end_pt.data(), s.corridor, count,
                                                s.straight, nullptr, nullptr, &points, kNodes + 2);
    if (dtStatusFailed(funnel) || (!allow_partial && (funnel & (DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL))) ||
        !points) {
        return false;
    }
    for (int i = 1; i + 1 < points; ++i) {
        out.push_back(from_recast(s.straight + 3 * i));
    }
    if (partial) {
        const Vec3 reached = from_recast(end_pt.data());
        if (out.empty() && distance_xy(from, reached) <= 1.0f) {
            return false;
        }
        out.push_back(reached);
    } else {
        out.push_back(to);
    }
    return true;
}

} // namespace oe::sim

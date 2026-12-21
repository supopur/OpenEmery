#include "oe/sim/nav_mesh.hpp"

#include "nav_mesh_coordinates.hpp"
#include "oe/sim/nav_grid.hpp"

#include <DetourCommon.h>
#include <DetourNavMesh.h>
#include <DetourNavMeshBuilder.h>
#include <DetourNavMeshQuery.h>
#include <Recast.h>

#include <atomic>
#include <thread>

#include <algorithm>
#include <cmath>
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

struct Tile {
    std::unique_ptr<unsigned char, decltype(&dtFree)> data{nullptr, dtFree};
    int size = 0;
};

bool serialize(rcPolyMesh& mesh, int tx, int ty, const Areas& areas, Tile& out) {
    for (int i = 0; i < mesh.npolys; ++i) {
        mesh.flags[i] = areas.flags[mesh.areas[i]];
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

// All scratch and the output belong to the calling worker. Only insertion into
// Detour needs to be serial. The fine grid is a temporary terrain/deck stencil.
struct Builder {
    const model::Map& map;
    const NavGrid& grid;
    const Areas& areas;
    Vec2 extent;
    Point origin;
    float ceiling;

    bool rasterize(rcContext& ctx, rcHeightfield& field) const;
    bool build_tile(int tx, int ty, Tile& out) const;
};

bool Builder::rasterize(rcContext& ctx, rcHeightfield& field) const {
    const auto& hf = map.terrain;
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
    return true;
}

bool Builder::build_tile(int tx, int ty, Tile& out) const {
    rcContext ctx(false);
    Point lo = origin;
    lo[0] += static_cast<float>(tx) * kSize - kBorder * kCell;
    lo[2] += static_cast<float>(ty) * kSize - kBorder * kCell;
    const Point hi{lo[0] + kSide * kCell, ceiling, lo[2] + kSide * kCell};
    rcHeightfield field;
    if (!rcCreateHeightfield(&ctx, field, kSide, kSide, lo.data(), hi.data(), kCell, kVertical) ||
        !rasterize(ctx, field)) {
        return false;
    }

    auto centre = [&](int x, int z, float height) {
        return Point{lo[0] + (static_cast<float>(x) + .5f) * kCell, height,
                     lo[2] + (static_cast<float>(z) + .5f) * kCell};
    };
    std::array<unsigned char, kSide * kSide> ids{};
    for (int z = 0; z < kSide; ++z) {
        for (int x = 0; x < kSide; ++x) {
            const int i = z * kSide + x;
            const auto pos = from_recast(centre(x, z, 0).data());
            const auto cell = grid.cell_at(pos.x, pos.y);
            if (!cell) {
                continue;
            }
            // Outside is absolute, even if a named area overlaps the boundary.
            const float dx = pos.x - grid.origin().x, dy = pos.y - grid.origin().y;
            if (dx >= extent.x || dy >= extent.y) {
                continue;
            }
            if (map.cell_grid.size() == 256 * 256) {
                const auto col = std::min(255u, static_cast<unsigned>(dx / extent.x * 256));
                const auto row = std::min(255u, static_cast<unsigned>(dy / extent.y * 256));
                if (map.cell_grid[row * 256 + col] == 255) {
                    continue;
                }
            }
            ids[i] = areas.encode[grid.type_of_cell(*cell)];
            // Replace the terrain column by the highest interpolated street
            // surface. A bridge must remain level even over steep river banks.
            if (const auto deck = grid.deck_height(pos.x, pos.y)) {
                const auto top = static_cast<unsigned short>(std::clamp(
                    std::ceil((*deck - lo[1]) / kVertical), 1.f, static_cast<float>(RC_SPAN_MAX_HEIGHT)));
                field.spans[i] = nullptr; // spans are owned by the heightfield pool
                if (!rcAddSpan(&ctx, field, x, z, static_cast<unsigned short>(top - 1), top,
                               RC_WALKABLE_AREA, kClimb)) {
                    return false;
                }
            }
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

struct NavMesh::Impl {
    dtNavMesh mesh;
    float width = 0, height = 0;
    Areas areas;
    std::array<dtQueryFilter, model::kMoverClassCount> filters;
    std::array<std::array<float, model::kMoverClassCount>, 256> speeds{};
    std::size_t count = 0;
};

NavMesh::NavMesh() = default;
NavMesh::~NavMesh() = default;
NavMesh::NavMesh(NavMesh&&) noexcept = default;
NavMesh& NavMesh::operator=(NavMesh&&) noexcept = default;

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
    bottom -= kVertical;
    top += kVertical;
    if (top - bottom >= RC_SPAN_MAX_HEIGHT * kVertical) {
        return {};
    }

    auto impl = std::make_unique<Impl>();
    auto grid = NavGrid::build(map, {kCell, options.terrain_types});
    for (const auto& r : options.obstacles) {
        grid.add_obstacle({r.x, r.y, 0}, r.half_length, r.half_width, r.heading);
    }
    for (auto type : {NavGrid::kLand, NavGrid::kWater, NavGrid::kRoad}) {
        impl->areas.include(type);
    }
    for (std::uint32_t i = 0; i < grid.width() * grid.height(); ++i) {
        if (!impl->areas.include(grid.type_of_cell(i))) {
            return {};
        }
    }
    static_assert(model::kMoverClassCount <= 16);
    for (unsigned c = 0; c < model::kMoverClassCount; ++c) {
        const auto bit = static_cast<unsigned short>(1u << c);
        auto& filter = impl->filters[c];
        filter.setIncludeFlags(bit);
        for (unsigned char id = 1; id < impl->areas.next; ++id) {
            const auto type = impl->areas.decode[id];
            const float factor = grid.types()[type].speed[c];
            if (factor > 0 && std::isfinite(factor)) {
                impl->areas.flags[id] |= bit;
                impl->speeds[type][c] = factor;
                const auto mover = static_cast<MoverClass>(c);
                const bool pedestrian = mover == MoverClass::Civilian || mover == MoverClass::Squad;
                const float weight = pedestrian && type == NavGrid::kRoad ? 1.2f : 1.f;
                filter.setAreaCost(id, weight / factor);
            }
        }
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
    const Builder builder{map, grid, impl->areas, extent, origin, top};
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
            if (!builder.build_tile(i % nx, i / nx, tiles[i])) {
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
    for (auto& tile : tiles) {
        if (tile.data) {
            if (dtStatusFailed(impl->mesh.addTile(tile.data.get(), tile.size, DT_TILE_FREE_DATA, 0, nullptr))) {
                return {};
            }
            tile.data.release();
            ++impl->count;
        }
    }
    NavMesh result;
    result.impl_ = std::move(impl);
    return result;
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
    for (int i = 0; i < tile->header->polyCount; ++i) {
        const auto& poly = tile->polys[i];
        float verts[3 * DT_VERTS_PER_POLYGON];
        for (int j = 0; j < poly.vertCount; ++j) {
            dtVcopy(verts + 3 * j, tile->verts + 3 * poly.verts[j]);
        }
        if (dtPointInPolygon(point.data(), verts, poly.vertCount)) {
            return impl_->areas.decode[poly.getArea()];
        }
    }
    return NavGrid::kOutside;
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

// Detour ranks by 3D distance. Placement uses horizontal distance even when
// the caller supplies z=0 on a hillside or next to a bridge.
struct Closest final : dtPolyQuery {
    const dtNavMeshQuery& query;
    Point point;
    float best;
    std::optional<Vec3> result;

    Closest(const dtNavMeshQuery& q, Point p, float radius) : query(q), point(p), best(radius * radius) {}

    void process(const dtMeshTile*, dtPoly**, dtPolyRef* refs, int count) override {
        for (int i = 0; i < count; ++i) {
            Point candidate;
            if (dtStatusSucceed(query.closestPointOnPoly(refs[i], point.data(), candidate.data(), nullptr))) {
                const float d = dtVdist2DSqr(point.data(), candidate.data());
                if (d <= best) {
                    best = d;
                    result = from_recast(candidate.data());
                }
            }
        }
    }
};
} // namespace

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

float NavMesh::speed(MoverClass c, float x, float y, NavMeshScratch& scratch) const {
    if (empty() || c >= MoverClass::Count || !scratch.impl_->attach(impl_->mesh)) {
        return 0;
    }
    const auto index = static_cast<unsigned>(c);
    Point projected;
    const auto ref = scratch.impl_->project({x, y, 0}, impl_->filters[index], projected);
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
    return ref && s.project(b, filter, end) &&
           dtStatusSucceed(s.query.raycast(ref, start.data(), end.data(), &filter, 0, &hit)) && hit.t >= 1;
}

bool NavMesh::find_path(MoverClass c, Vec3 from, Vec3 to, NavMeshScratch& scratch,
                        std::vector<Vec3>& out) const {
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
    if (dtStatusFailed(path) || (path & (DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL)) ||
        !count || s.corridor[count - 1] != last) {
        return false;
    }
    int points = 0;
    const auto funnel = s.query.findStraightPath(start.data(), end.data(), s.corridor, count,
                                                s.straight, nullptr, nullptr, &points, kNodes + 2);
    if (dtStatusFailed(funnel) || (funnel & (DT_PARTIAL_RESULT | DT_BUFFER_TOO_SMALL)) || !points) {
        return false;
    }
    for (int i = 1; i + 1 < points; ++i) {
        out.push_back(from_recast(s.straight + 3 * i));
    }
    out.push_back(to);
    return true;
}

} // namespace oe::sim

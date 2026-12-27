#include "oe/render/mesh_lod.hpp"

#include "oe/render/math.hpp"
#include "oe/render/mesh_order.hpp"
#include "oe/render/mesh_simplify.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace oe::render {
namespace {

constexpr auto kEmpty = std::numeric_limits<std::uint32_t>::max();
constexpr auto kNoKey = std::numeric_limits<std::uint64_t>::max();

// A leaf card is a loose piece of at most this many triangles and this share of the mesh's size.
// Foliage has at least so many of them, and they are most of its triangles. (Cars and fences are
// alpha-tested too, but their faces touch.)
constexpr std::uint32_t kLeafTriangles = 16;
constexpr float kLeafSize = 0.3f;
constexpr std::size_t kLeafPieces = 32;
constexpr float kFewestLeaves = 16; // that a level keeps
constexpr float kLeafShare = 0.7f;

// A level must drop so many triangles and leave at most this share of the finer one's. Small models
// matter too: hundreds of the same lamp or bush stand on a map.
constexpr std::uint64_t kLeastSaved = 32;
constexpr double kMostKept = 0.7;
// Collapsing edges moves the surface by up to this share of a cluster, on top of the finer levels.
constexpr float kCollapseError = 0.35f;
constexpr float kSameUv = 1.0f / 32;       // of the texture: corners closer than this look the same

// An open-addressed table of 64-bit keys.
class ClusterTable {
  public:
    void reset(std::size_t most) {
        const std::size_t size = std::bit_ceil(most * 2);
        keys_.assign(size, kNoKey);
        values_.resize(size);
    }
    std::uint32_t find_or_add(std::uint64_t key, std::uint32_t value) {
        const std::size_t mask = keys_.size() - 1;
        std::size_t at = static_cast<std::size_t>(key * 0x9e3779b97f4a7c15ull >> 32) & mask;
        while (keys_[at] != kNoKey && keys_[at] != key) {
            at = (at + 1) & mask;
        }
        if (keys_[at] == kNoKey) {
            keys_[at] = key;
            values_[at] = value;
        }
        return values_[at];
    }

  private:
    std::vector<std::uint64_t> keys_;
    std::vector<std::uint32_t> values_;
};

float instance_diameter(Vec3 center, float radius, const Mat4& view, float focal,
                        const GpuInstance& instance) {
    const auto& r = instance.rows;
    float depth = -view.m[2][3];
    float scale_sq = 0;
    for (int i = 0; i < 3; ++i) {
        depth -= view.m[2][i] * (r[i][0] * center.x + r[i][1] * center.y + r[i][2] * center.z + r[i][3]);
        scale_sq = std::max(scale_sq, r[0][i] * r[0][i] + r[1][i] * r[1][i] + r[2][i] * r[2][i]);
    }
    const float extent = radius * std::sqrt(scale_sq);
    return depth > extent ? 2 * extent * focal / (depth - extent) : std::numeric_limits<float>::infinity();
}

// A number in 0..1 for a piece, the same at every level.
float piece_order(std::uint32_t piece) {
    std::uint32_t x = piece * 0x9e3779b9u;
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    return static_cast<float>((x ^ (x >> 16)) >> 8) / 16777216.0f;
}

// The loose pieces of a foliage range: the same at every level, so found once.
struct Piece {
    Vec3 low{}, high{};
    std::uint32_t corners = 0, triangles = 0;
    bool leaf = false;
};
struct Foliage {
    bool analysed = false, foliage = false;
    std::vector<std::uint32_t> used;   // sorted: vertex of local index
    std::vector<std::uint32_t> corner; // local vertex of each index
    std::vector<std::uint32_t> roots;  // piece of each local vertex
    std::vector<Piece> pieces;         // by root
    std::size_t leaves = 0;
};

// What a vertex of the mesh collapses to.
struct Corner {
    std::uint32_t vertex = 0, cluster = 0;
};

void find_pieces(const RenderMesh& mesh, const Submesh& sm, float width, Foliage& out) {
    out.analysed = true;
    const auto* indices = mesh.indices.data() + sm.first_index;
    std::vector<std::uint32_t> local(mesh.vertices.size(), kEmpty); // local index of a vertex
    for (std::uint32_t i = 0; i < sm.index_count; ++i) {
        local[indices[i]] = 0;
    }
    std::vector<std::uint32_t>& used = out.used;
    for (std::uint32_t v = 0; v < local.size(); ++v) {
        if (local[v] != kEmpty) {
            local[v] = static_cast<std::uint32_t>(used.size());
            used.push_back(v);
        }
    }
    std::vector<std::uint32_t>& corner = out.corner;
    corner.resize(sm.index_count);
    std::vector<std::uint32_t> parent(used.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto root = [&](std::uint32_t v) {
        while (parent[v] != v) {
            v = parent[v] = parent[parent[v]];
        }
        return v;
    };
    for (std::uint32_t i = 0; i < sm.index_count; ++i) {
        corner[i] = local[indices[i]];
        if (i % 3 != 0) {
            const auto a = root(corner[i]), b = root(corner[i - 1]);
            parent[std::max(a, b)] = std::min(a, b);
        }
    }
    // Faces that touch belong together even where the file does not share their corners. Positions
    // are sorted beside their vertex, not through it: far fewer cache misses.
    const auto place = [&](std::uint32_t v) { return mesh.vertices[used[v]].position; };
    std::vector<std::pair<Vec3, std::uint32_t>> by_place(used.size());
    for (std::uint32_t v = 0; v < used.size(); ++v) {
        by_place[v] = {place(v), v};
    }
    std::sort(by_place.begin(), by_place.end(), [](const auto& x, const auto& y) {
        const Vec3 p = x.first, q = y.first;
        return p.x != q.x ? p.x < q.x : p.y != q.y ? p.y < q.y : p.z < q.z;
    });
    for (std::size_t k = 1; k < by_place.size(); ++k) {
        const Vec3 p = by_place[k - 1].first, q = by_place[k].first;
        if (p.x == q.x && p.y == q.y && p.z == q.z) {
            const auto x = root(by_place[k - 1].second), y = root(by_place[k].second);
            parent[std::max(x, y)] = std::min(x, y);
        }
    }
    std::vector<Piece>& pieces = out.pieces;
    pieces.resize(used.size());
    out.roots.resize(used.size());
    for (std::uint32_t v = 0; v < used.size(); ++v) {
        out.roots[v] = root(v);
        Piece& piece = pieces[out.roots[v]];
        const Vec3 p = place(v);
        if (piece.corners++ == 0) {
            piece.low = piece.high = p;
        }
        piece.low = {std::min(piece.low.x, p.x), std::min(piece.low.y, p.y), std::min(piece.low.z, p.z)};
        piece.high = {std::max(piece.high.x, p.x), std::max(piece.high.y, p.y), std::max(piece.high.z, p.z)};
    }
    for (std::uint32_t i = 0; i < sm.index_count; i += 3) {
        ++pieces[out.roots[corner[i]]].triangles;
    }
    std::size_t leaves = 0, leaf_triangles = 0;
    for (Piece& piece : pieces) {
        const Vec3 size = piece.high - piece.low;
        piece.leaf = piece.corners > 0 && piece.triangles <= kLeafTriangles &&
                     std::max({size.x, size.y, size.z}) <= kLeafSize * width;
        leaves += piece.leaf;
        leaf_triangles += piece.leaf ? piece.triangles : 0;
    }
    out.leaves = leaves;
    out.foliage = leaves >= kLeafPieces &&
                  static_cast<float>(leaf_triangles) >= kLeafShare * static_cast<float>(sm.index_count / 3);
}

// Keeps a share of the loose pieces of a range, enlarged about their centres. False: not foliage.
bool thin_foliage(const RenderMesh& mesh, const Submesh& sm, float width, float share, MeshLodData& extra,
                  Foliage& found) {
    if (!found.analysed) {
        find_pieces(mesh, sm, width, found);
    }
    if (!found.foliage) {
        return false;
    }
    const std::vector<std::uint32_t> &used = found.used, &corner = found.corner, &roots = found.roots;
    const std::vector<Piece>& pieces = found.pieces;
    const std::size_t leaves = found.leaves;
    share = std::max(share, kFewestLeaves / static_cast<float>(leaves));
    if (share >= 1) {
        return true; // every leaf: nothing to add
    }
    const float grow = 1 / std::sqrt(share);
    std::vector<std::uint32_t> moved(used.size(), kEmpty);
    for (std::uint32_t v = 0; v < used.size(); ++v) {
        const auto piece = roots[v];
        if (!pieces[piece].leaf) {
            moved[v] = used[v]; // a trunk or a branch: as it is
            continue;
        }
        if (piece_order(piece) >= share) {
            continue;
        }
        Vertex out = mesh.vertices[used[v]];
        const Vec3 centre = (pieces[piece].low + pieces[piece].high) * 0.5f;
        out.position = centre + (out.position - centre) * grow;
        moved[v] = static_cast<std::uint32_t>(mesh.vertices.size() + extra.vertices.size());
        extra.vertices.push_back(out);
    }
    for (std::uint32_t i = 0; i < sm.index_count; ++i) {
        if (moved[corner[i]] != kEmpty) {
            extra.indices.push_back(moved[corner[i]]);
        }
    }
    return true;
}

} // namespace

float projected_diameter(Vec3 center, float radius, const Mat4& view, float focal,
                         std::span<const GpuInstance> instances) {
    float largest = 0;
    for (const auto& instance : instances) {
        largest = std::max(largest, instance_diameter(center, radius, view, focal, instance));
    }
    return largest;
}

namespace {

// build_mesh_lod, with what is the same for every level kept in `foliage`.
std::vector<Submesh> build_level(const RenderMesh& mesh, const MeshLodSpec& spec, MeshLodData& extra,
                                 std::vector<std::vector<std::uint32_t>>* finer,
                                 std::vector<Foliage>& foliage_of) {
    const unsigned cells = spec.cells;
    if (cells < 2 || cells > 1024 || mesh.indices.size() < 96) {
        return {};
    }
    // The vertices' own box: `bounds` may be the file's, and corners outside the grid would all fall
    // into its outermost cells.
    if (mesh.vertices.empty()) {
        return {};
    }
    Vec3 lo = mesh.vertices.front().position, hi = lo;
    for (const Vertex& v : mesh.vertices) {
        lo = {std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
        hi = {std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
    }
    const float width = std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
    if (!(width > 0) || !std::isfinite(width)) {
        return {};
    }
    // The corners of a cluster move to one of them. Each keeps its own texture coordinates and normal
    // unless they are about the same: taking another face's would smear the texture over the whole
    // face. Never across materials.
    // Position -> vertex; position and look -> vertex. The thread's, so that they are not allocated anew.
    thread_local ClusterTable clusters, looks;
    // Each vertex is asked for by several faces: what it collapsed to in this range is remembered.
    thread_local std::vector<std::uint32_t> known;
    thread_local std::vector<Corner> remembered;
    known.assign(mesh.vertices.size(), 0);
    remembered.resize(mesh.vertices.size());
    std::uint32_t range = 0;
    const float scale = static_cast<float>(cells) / width;
    const auto cell = [&](float offset) {
        const float x = offset * scale;
        return x > 0 ? static_cast<std::uint32_t>(std::min(x, static_cast<float>(cells - 1))) : 0u;
    };
    const bool skinned = !mesh.skinned_vertices.empty();
    const auto bone_of = [&](std::uint32_t i) -> std::uint64_t { // the one that moves the vertex most
        if (i >= mesh.skinned_vertices.size()) {
            return 0;
        }
        const SkinnedVertex& v = mesh.skinned_vertices[i];
        const auto* most = std::max_element(std::begin(v.influence), std::end(v.influence),
                                            [](const Vec4& x, const Vec4& y) { return x.w < y.w; });
        return v.bones[most - std::begin(v.influence)];
    };
    const auto collapse = [&](std::uint32_t i) -> Corner {
        const Vertex& v = mesh.vertices[i];
        const Vec3 p = v.position;
        // Corners on different bones never merge: a car's door and wheel, or an arm and the hip, lie
        // side by side in one pose (or in none at all) and far apart in the next.
        const std::uint64_t key =
            bone_of(i) << 32 | ((cell(p.z - lo.z) * cells + cell(p.y - lo.y)) * cells + cell(p.x - lo.x));
        const std::uint32_t rep = clusters.find_or_add(key, i);
        const Vertex& r = mesh.vertices[rep];
        if (p.x == r.position.x && p.y == r.position.y && p.z == r.position.z) {
            return {i, rep};
        }
        const float facing = v.normal.x * r.normal.x + v.normal.y * r.normal.y + v.normal.z * r.normal.z;
        if (skinned ||
            (std::abs(v.uv.x - r.uv.x) < kSameUv && std::abs(v.uv.y - r.uv.y) < kSameUv && facing > 0.5f)) {
            return {rep, rep};
        }
        const auto step = [](float x) {
            return static_cast<std::uint64_t>(
                       static_cast<std::int64_t>(std::floor(std::clamp(x, -1e6f, 1e6f) / kSameUv))) &
                   0x7fffu;
        };
        const std::uint64_t look = key | step(v.uv.x) << 30 | step(v.uv.y) << 45 |
                                   std::uint64_t{v.normal.x > 0} << 60 | std::uint64_t{v.normal.y > 0} << 61 |
                                   std::uint64_t{v.normal.z > 0} << 62;
        const auto next = static_cast<std::uint32_t>(mesh.vertices.size() + extra.vertices.size());
        const std::uint32_t at = looks.find_or_add(look, next);
        if (at == next) {
            extra.vertices.push_back(v);
            extra.vertices.back().position = r.position;
        }
        return {at, rep};
    };
    const auto collapsed = [&](std::uint32_t i) -> Corner {
        if (known[i] != range) {
            remembered[i] = collapse(i);
            known[i] = range;
        }
        return remembered[i];
    };
    const auto start = extra.indices.size();
    auto ranges = mesh.submeshes;
    if (finer) {
        finer->resize(ranges.size());
    }
    foliage_of.resize(ranges.size());
    for (std::size_t s = 0; s < ranges.size(); ++s) {
        Submesh& sm = ranges[s];
        if (sm.index_count < 48 || sm.index_count % 3 != 0 || sm.material >= mesh.materials.size() ||
            mesh.materials[sm.material].alpha == AlphaMode::Blend ||
            mesh.materials[sm.material].shading != Shading::Surface) {
            continue;
        }
        const auto base = extra.indices.size();
        const auto base_vertices = extra.vertices.size();
        // A skinned mesh draws other vertices than `vertices`: it can drop triangles, not add corners.
        const bool foliage = mesh.skinned_vertices.empty() &&
                             mesh.materials[sm.material].alpha == AlphaMode::Test &&
                             thin_foliage(mesh, sm, width, spec.leaves, extra, foliage_of[s]);
        if (!foliage) {
            clusters.reset(sm.index_count);
            looks.reset(sm.index_count);
            ++range;
            for (unsigned j = 0; j < sm.index_count; j += 3) {
                const auto* tri = mesh.indices.data() + sm.first_index + j;
                const Corner x = collapsed(tri[0]), y = collapsed(tri[1]), z = collapsed(tri[2]);
                if (x.cluster != y.cluster && y.cluster != z.cluster && z.cluster != x.cluster) {
                    extra.indices.insert(extra.indices.end(), {x.vertex, y.vertex, z.vertex});
                }
            }
        }
        if (!foliage && finer && !skinned) {
            std::vector<std::uint32_t>& chain = (*finer)[s];
            const auto from = chain.empty() ? std::span(mesh.indices).subspan(sm.first_index, sm.index_count)
                                            : std::span<const std::uint32_t>(chain);
            SimplifyParams params;
            params.max_error = kCollapseError / scale;
            chain = simplify(mesh.vertices, from, params);
            const auto clustered = extra.indices.size() - base;
            if (clustered < 3 || chain.size() <= clustered) {
                extra.vertices.resize(base_vertices);
                extra.indices.resize(base);
                extra.indices.insert(extra.indices.end(), chain.begin(), chain.end());
            }
        }
        const auto count = extra.indices.size() - base;
        if (count < 3 || count > sm.index_count * 3ull / 4) {
            extra.indices.resize(base);
            extra.vertices.resize(base_vertices);
        } else {
            sm.first_index = static_cast<std::uint32_t>(mesh.indices.size() + base);
            sm.index_count = static_cast<std::uint32_t>(count);
        }
    }
    return extra.indices.size() == start ? std::vector<Submesh>{} : ranges;
}

} // namespace

std::vector<Submesh> build_mesh_lod(const RenderMesh& mesh, const MeshLodSpec& spec, MeshLodData& extra,
                                    std::vector<std::vector<std::uint32_t>>* finer) {
    std::vector<Foliage> foliage;
    return build_level(mesh, spec, extra, finer, foliage);
}

MeshLods build_mesh_lods(const RenderMesh& mesh, bool contiguous) {
    MeshLods out;
    out.contiguous = contiguous;
    std::vector<std::vector<std::uint32_t>> collapsed;
    std::vector<Foliage> foliage;
    const auto total = [](const std::vector<Submesh>& parts) {
        std::uint64_t n = 0;
        for (const auto& sm : parts) {
            n += sm.index_count;
        }
        return n;
    };
    std::uint64_t finer = total(mesh.submeshes);
    for (unsigned level = 0; level < kMeshLods; ++level) {
        const auto start = out.extra.indices.size();
        const auto start_vertices = out.extra.vertices.size();
        auto parts = build_level(mesh, kMeshLodSpecs[level], out.extra, &collapsed, foliage);
        const auto count = total(parts);
        if (parts.empty() || static_cast<double>(count) > kMostKept * static_cast<double>(finer) ||
            finer - count < kLeastSaved * 3) {
            out.extra.indices.resize(start);
            out.extra.vertices.resize(start_vertices);
            continue;
        }
        if (contiguous) {
            // A simplified range can sit far from an unchanged one: the latter goes to the end.
            for (auto& sm : parts) {
                if (sm.first_index < mesh.indices.size()) {
                    const auto* first = mesh.indices.data() + sm.first_index;
                    sm.first_index =
                        static_cast<std::uint32_t>(mesh.indices.size() + out.extra.indices.size());
                    out.extra.indices.insert(out.extra.indices.end(), first, first + sm.index_count);
                }
            }
            out.whole[level] = {static_cast<std::uint32_t>(mesh.indices.size() + start),
                                static_cast<std::uint32_t>(out.extra.indices.size() - start), 0};
        }
        finer = count;
        out.levels[level] = std::move(parts);
    }
    // In the order the GPU's vertex cache wants, like the mesh itself.
    const auto vertices = static_cast<std::uint32_t>(mesh.vertices.size() + out.extra.vertices.size());
    for (const auto& level : out.levels) {
        for (const Submesh& sm : level) {
            if (sm.first_index >= mesh.indices.size() && sm.material < mesh.materials.size() &&
                mesh.materials[sm.material].alpha != AlphaMode::Blend) {
                order_for_cache(std::span(out.extra.indices)
                                    .subspan(sm.first_index - mesh.indices.size(), sm.index_count),
                                vertices);
            }
        }
    }
    return out;
}

bool casts_whole(const RenderMesh& mesh) {
    std::uint64_t next = mesh.submeshes.empty() ? 0 : mesh.submeshes.front().first_index;
    for (const Submesh& sm : mesh.submeshes) {
        if (sm.first_index != next || (sm.material < mesh.materials.size() &&
                                       (mesh.materials[sm.material].alpha == AlphaMode::Test ||
                                        mesh.materials[sm.material].shading == Shading::Glass))) {
            return false;
        }
        next += sm.index_count;
    }
    return !mesh.submeshes.empty();
}

void prepare_mesh(RenderMesh& mesh) {
    mesh.lods.reset();
    if (mesh.indices.empty() || !whole_triangles(mesh)) {
        return;
    }
    if (mesh.skinned_vertices.empty()) {
        order_mesh(mesh);
    }
    mesh.lods = std::make_shared<const MeshLods>(mesh.allow_lod ? build_mesh_lods(mesh, casts_whole(mesh))
                                                                : MeshLods{});
}

// At most: the thresholds of detail times this, and the size below which things are left out.
constexpr float kCrowdScale = 2.5f, kCrowdCull = 1.5f;

MeshLodThresholds crowd_thresholds(const MeshLodThresholds& tier, std::size_t instances) {
    const float crowd = static_cast<float>(instances) / static_cast<float>(kCrowd);
    if (!(crowd > 1)) {
        return tier;
    }
    const float scale = std::min(crowd, kCrowdScale);
    MeshLodThresholds t = tier;
    t.coarse_px *= scale;
    t.medium_px *= scale;
    t.card_px *= scale;
    t.cull_px *= std::min(scale, kCrowdCull);
    return t;
}

float split_by_lod(const DrawList& list, const DrawRange& range, const LodShape& shape, const Mat4& view,
                   float focal, const MeshLodThresholds& thresholds, int forced, LodList& out) {
    constexpr std::uint8_t kCulled = 0xff;
    const auto instances = std::span(list.instances).subspan(range.first, range.count);
    float largest = 0;
    out.scratch.resize(range.count);
    std::array<std::uint32_t, kCardLevel + 1> counts{};
    for (std::uint32_t i = 0; i < range.count; ++i) {
        const float size = instance_diameter(shape.center, shape.radius, view, focal, instances[i]);
        largest = std::max(largest, size);
        if (size < thresholds.cull_px && !shape.keep) {
            out.scratch[i] = kCulled;
            continue;
        }
        const float level_size = shape.level_radius > 0 ? size * (shape.level_radius / shape.radius) : size;
        const unsigned level =
            forced >= 0 ? static_cast<unsigned>(forced) : mesh_lod_level(level_size, thresholds);
        const std::uint8_t drawn = shape.cards && forced < 0 && size <= thresholds.card_px
                                       ? static_cast<std::uint8_t>(kCardLevel)
                                       : shape.level[std::min(level, kMeshLods)];
        out.scratch[i] = drawn;
        ++counts[drawn];
    }
    for (unsigned level = 0; level <= kCardLevel; ++level) {
        if (counts[level] == 0) {
            continue;
        }
        out.list.ranges.push_back(
            {range.mesh, static_cast<std::uint32_t>(out.list.instances.size()), counts[level]});
        out.levels.push_back(static_cast<std::uint8_t>(level));
        if (counts[level] == range.count) {
            out.list.instances.insert(out.list.instances.end(), instances.begin(), instances.end());
            break;
        }
        for (std::uint32_t i = 0; i < range.count; ++i) {
            if (out.scratch[i] == level) {
                out.list.instances.push_back(instances[i]);
            }
        }
    }
    return largest;
}

} // namespace oe::render

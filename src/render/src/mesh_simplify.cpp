#include "oe/render/mesh_simplify.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace oe::render {
namespace {

constexpr auto kNone = std::numeric_limits<std::uint32_t>::max();

// Two vertices of a point are one wedge (no seam between them) if they are about the same.
constexpr float kWedgeNormal = 0.002f; // squared difference of the normals, about 2.5 degrees
constexpr float kWedgeUv = 1.0f / 8192;
constexpr int kWedgeColor = 4;         // of 255 per channel
constexpr double kColorDrift = 8.0;    // of 255, allowed where a corner is moved
constexpr double kFlip = 0.2;          // least dot product of a triangle's old and new normal
constexpr double kSliver = 0.02;       // quality (1: equilateral) below which a triangle is a sliver
constexpr std::size_t kKeptPoints = 8; // removed points remembered per triangle
constexpr double kBorderWeight = 2.0;  // of the constraint planes, per squared edge length

struct Point3 {
    double x = 0, y = 0, z = 0;
};
Point3 sub(Point3 a, Point3 b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
Point3 add_scaled(Point3 a, Point3 b, double s) {
    return {a.x + b.x * s, a.y + b.y * s, a.z + b.z * s};
}
double dot3(Point3 a, Point3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
Point3 cross3(Point3 a, Point3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

double segment_distance_sq(Point3 p, Point3 a, Point3 b) {
    const Point3 ab = sub(b, a), ap = sub(p, a);
    const double length_sq = dot3(ab, ab);
    const double t = length_sq > 0 ? std::clamp(dot3(ap, ab) / length_sq, 0.0, 1.0) : 0.0;
    const Point3 d = sub(p, add_scaled(a, ab, t));
    return dot3(d, d);
}

// Of p to a triangle that is not degenerate.
double triangle_distance_sq(Point3 p, const std::array<Point3, 3>& t) {
    const Point3 ab = sub(t[1], t[0]), ac = sub(t[2], t[0]), n = cross3(ab, ac);
    const double nn = dot3(n, n);
    if (nn > 0) {
        const Point3 ap = sub(p, t[0]);
        const double v = dot3(cross3(ap, ac), n) / nn, w = dot3(cross3(ab, ap), n) / nn;
        if (v >= 0 && w >= 0 && v + w <= 1) {
            const double h = dot3(ap, n);
            return h * h / nn;
        }
    }
    return std::min({segment_distance_sq(p, t[0], t[1]), segment_distance_sq(p, t[1], t[2]),
                     segment_distance_sq(p, t[2], t[0])});
}

// 1 for an equilateral triangle, towards 0 for a sliver.
double quality(const std::array<Point3, 3>& t, double twice_area) {
    const Point3 a = sub(t[1], t[0]), b = sub(t[2], t[1]), c = sub(t[0], t[2]);
    const double sum = dot3(a, a) + dot3(b, b) + dot3(c, c);
    return sum > 0 ? 3.4641016151377544 * twice_area / sum : 0.0;
}

// The sum of weighted squared distances to planes.
struct Quadric {
    double xx = 0, xy = 0, xz = 0, yy = 0, yz = 0, zz = 0, x = 0, y = 0, z = 0, c = 0, weight = 0;

    void add_plane(Point3 n, Point3 through, double w) {
        const double d = -dot3(n, through);
        xx += w * n.x * n.x;
        xy += w * n.x * n.y;
        xz += w * n.x * n.z;
        yy += w * n.y * n.y;
        yz += w * n.y * n.z;
        zz += w * n.z * n.z;
        x += w * n.x * d;
        y += w * n.y * d;
        z += w * n.z * d;
        c += w * d * d;
        weight += w;
    }
    void add(const Quadric& o) {
        xx += o.xx;
        xy += o.xy;
        xz += o.xz;
        yy += o.yy;
        yz += o.yz;
        zz += o.zz;
        x += o.x;
        y += o.y;
        z += o.z;
        c += o.c;
        weight += o.weight;
    }
    double value(Point3 p) const {
        return p.x * (xx * p.x + 2 * (xy * p.y + xz * p.z + x)) + p.y * (yy * p.y + 2 * (yz * p.z + y)) +
               p.z * (zz * p.z + 2 * z) + c;
    }
};

// An edge from the point being looked at.
struct Edge {
    std::uint32_t point = 0, faces = 0;
    std::uint32_t wedge_here = 0, wedge_there = 0; // in the first face
    std::array<std::uint32_t, 2> face{};
    bool seam = false;

    bool special() const { return faces == 1 || seam; }
};

struct Candidate {
    double key = 0;
    std::uint32_t edge = 0, point = 0;
};

struct Queued {
    double key = 0;
    std::uint32_t point = 0, version = 0;
};
bool later(const Queued& a, const Queued& b) {
    return a.key != b.key ? a.key > b.key : a.point > b.point;
}

// A triangle that survives a collapse.
struct Survivor {
    std::uint32_t triangle = 0, corner = 0, vertex = 0; // the corner that moves, and to which vertex
    std::array<Point3, 3> after{};
    double drift = 0;
};

struct Removed {
    std::uint32_t survivor = 0, point = 0;
    double distance = 0;
};

// One per thread, used again and again: its vectors keep their room between calls.
class Simplifier {
  public:
    std::vector<std::uint32_t> run(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                                   const SimplifyParams& params) {
        vertices_ = vertices;
        corners_.assign(indices.begin(), indices.end());
        params_ = params;
        alive_count_ = 0;
        positions_.clear();
        queue_.clear();
        stamp_ = 0;
        build_points();
        build_triangles();
        drop_loose_parts();
        collapse_all();
        std::vector<std::uint32_t> out;
        out.reserve(alive_count_ * 3);
        for (std::size_t t = 0; t < alive_.size(); ++t) {
            if (alive_[t]) {
                out.insert(out.end(), {corners_[3 * t], corners_[3 * t + 1], corners_[3 * t + 2]});
            }
        }
        return out;
    }

  private:
    // Points (bit-equal positions) and wedges.
    void build_points() {
        const std::size_t count = vertices_.size();
        point_of_.assign(count, kNone);
        wedge_.assign(count, kNone);
        next_wedge_.assign(count, kNone);
        used_.assign(count, 0);
        std::size_t used_count = 0;
        for (const std::uint32_t v : corners_) {
            used_count += used_[v] == 0;
            used_[v] = 1;
        }
        const auto bits = [&](std::uint32_t v) {
            const Vec3 p = vertices_[v].position;
            return std::array<std::uint32_t, 3>{std::bit_cast<std::uint32_t>(p.x),
                                                std::bit_cast<std::uint32_t>(p.y),
                                                std::bit_cast<std::uint32_t>(p.z)};
        };
        // An open-addressed table from a position to its first vertex. Vertices come in order, so
        // points are numbered as their first vertices come (which keeps neighbours close), and the
        // wedges of a point (chained from that vertex) are tried in that order.
        const std::size_t mask = std::bit_ceil(used_count * 2) - 1;
        table_.assign(mask + 1, kNone);
        Point3 low{}, high{};
        for (std::uint32_t v = 0; v < count; ++v) {
            if (!used_[v]) {
                continue;
            }
            const auto at = bits(v);
            std::uint32_t hash = at[0] * 0x9e3779b1u ^ at[1] * 0x85ebca77u ^ at[2] * 0xc2b2ae3du;
            std::size_t slot = (hash ^ (hash >> 15)) & mask;
            while (table_[slot] != kNone && bits(table_[slot]) != at) {
                slot = (slot + 1) & mask;
            }
            const std::uint32_t first = table_[slot];
            if (first == kNone) {
                table_[slot] = v;
                wedge_[v] = v;
                const Vec3 p = vertices_[v].position;
                const Point3 q{p.x, p.y, p.z};
                if (positions_.empty()) {
                    low = high = q;
                }
                low = {std::min(low.x, q.x), std::min(low.y, q.y), std::min(low.z, q.z)};
                high = {std::max(high.x, q.x), std::max(high.y, q.y), std::max(high.z, q.z)};
                point_of_[v] = static_cast<std::uint32_t>(positions_.size());
                positions_.push_back(q);
                continue;
            }
            point_of_[v] = point_of_[first];
            for (std::uint32_t other = first;; other = next_wedge_[other]) {
                if (same_wedge(vertices_[v], vertices_[other])) {
                    wedge_[v] = other;
                    break;
                }
                if (next_wedge_[other] == kNone) {
                    wedge_[v] = v;
                    next_wedge_[other] = v;
                    break;
                }
            }
        }
        // Around the middle: quadrics lose precision far from the origin.
        const Point3 middle = add_scaled(low, sub(high, low), 0.5);
        for (Point3& p : positions_) {
            p = sub(p, middle);
        }
        const Point3 size = sub(high, low);
        diagonal_ = std::sqrt(dot3(size, size));
        const double error = params_.max_error > 0 ? static_cast<double>(params_.max_error) : 0.0;
        limit_ = std::min(error, 4 * diagonal_) + 1e-6 * diagonal_; // the latter for rounding
    }

    static bool same_wedge(const Vertex& a, const Vertex& b) {
        const float nx = a.normal.x - b.normal.x, ny = a.normal.y - b.normal.y, nz = a.normal.z - b.normal.z;
        if (!(nx * nx + ny * ny + nz * nz <= kWedgeNormal) || !(std::abs(a.uv.x - b.uv.x) <= kWedgeUv) ||
            !(std::abs(a.uv.y - b.uv.y) <= kWedgeUv)) {
            return false;
        }
        for (int shift = 0; shift < 32; shift += 8) {
            const int x = static_cast<int>((a.color >> shift) & 0xffu);
            const int y = static_cast<int>((b.color >> shift) & 0xffu);
            if (x - y > kWedgeColor || y - x > kWedgeColor) {
                return false;
            }
        }
        return true;
    }

    std::uint32_t point(std::size_t corner) const { return point_of_[corners_[corner]]; }

    std::array<Point3, 3> corners_of(std::uint32_t t) const {
        return {positions_[point(3 * std::size_t{t})], positions_[point(3 * std::size_t{t} + 1)],
                positions_[point(3 * std::size_t{t} + 2)]};
    }

    void build_triangles() {
        const std::size_t triangles = corners_.size() / 3, points = positions_.size();
        alive_.assign(triangles, 0);
        head_.assign(points, kNone);
        next_.assign(corners_.size(), kNone);
        valence_.assign(points, 0);
        for (std::size_t t = 0; t < triangles; ++t) {
            const std::uint32_t a = point(3 * t), b = point(3 * t + 1), c = point(3 * t + 2);
            if (a == b || b == c || c == a) {
                continue;
            }
            const auto p = corners_of(static_cast<std::uint32_t>(t));
            const Point3 u = sub(p[1], p[0]), v = sub(p[2], p[0]), n = cross3(u, v);
            const double longest = std::max(dot3(u, u), dot3(v, v));
            if (!(dot3(n, n) > 1e-20 * longest * longest)) {
                continue;
            }
            alive_[t] = 1;
            ++alive_count_;
        }
        // Backwards, so that every list runs forwards.
        for (std::size_t corner = corners_.size(); corner-- > 0;) {
            if (alive_[corner / 3]) {
                const std::uint32_t at = point(corner);
                next_[corner] = head_[at];
                head_[at] = static_cast<std::uint32_t>(corner);
                ++valence_[at];
            }
        }
    }

    void drop_loose_parts() {
        if (!(params_.max_error > 0)) {
            return;
        }
        std::vector<std::uint32_t>& parent = parent_;
        parent.resize(positions_.size());
        std::iota(parent.begin(), parent.end(), 0u);
        const auto root = [&](std::uint32_t v) {
            while (parent[v] != v) {
                v = parent[v] = parent[parent[v]];
            }
            return v;
        };
        for (std::size_t t = 0; t < alive_.size(); ++t) {
            if (!alive_[t]) {
                continue;
            }
            for (std::size_t k = 1; k < 3; ++k) {
                const auto a = root(point(3 * t)), b = root(point(3 * t + k));
                parent[std::max(a, b)] = std::min(a, b);
            }
        }
        std::vector<Part>& parts = parts_; // by root
        parts.assign(positions_.size(), {});
        for (std::uint32_t v = 0; v < positions_.size(); ++v) {
            if (valence_[v] == 0) {
                continue;
            }
            Part& part = parts[root(v)];
            const Point3 p = positions_[v];
            if (!part.seen) {
                part.low = part.high = p;
                part.seen = true;
            }
            part.low = {std::min(part.low.x, p.x), std::min(part.low.y, p.y), std::min(part.low.z, p.z)};
            part.high = {std::max(part.high.x, p.x), std::max(part.high.y, p.y), std::max(part.high.z, p.z)};
        }
        for (std::size_t t = 0; t < alive_.size(); ++t) {
            if (alive_[t]) {
                ++parts[root(point(3 * t))].triangles;
            }
        }
        std::vector<std::pair<double, std::uint32_t>>& little = little_; // squared diagonal, root
        little.clear();
        const double most = static_cast<double>(params_.max_error) * static_cast<double>(params_.max_error);
        for (std::uint32_t v = 0; v < parts.size(); ++v) {
            const Point3 size = sub(parts[v].high, parts[v].low);
            if (parts[v].triangles > 0 && dot3(size, size) < most) {
                little.emplace_back(dot3(size, size), v);
            }
        }
        std::sort(little.begin(), little.end());
        std::vector<std::uint8_t>& gone = gone_;
        gone.assign(positions_.size(), 0);
        std::size_t left = alive_count_;
        for (const auto& [size, v] : little) {
            if (left <= params_.target_triangles || parts[v].triangles >= left) {
                break;
            }
            left -= parts[v].triangles;
            gone[v] = 1;
        }
        if (left == alive_count_) {
            return;
        }
        for (std::size_t t = 0; t < alive_.size(); ++t) {
            if (alive_[t] && gone[root(point(3 * t))]) {
                alive_[t] = 0;
                --alive_count_;
                for (std::size_t k = 0; k < 3; ++k) {
                    --valence_[point(3 * t + k)];
                }
            }
        }
    }

    // The edges from `a`, in edges_.
    void gather(std::uint32_t a) {
        edges_.clear();
        ++stamp_;
        std::uint32_t previous = kNone;
        for (std::uint32_t corner = head_[a]; corner != kNone; corner = next_[corner]) {
            const std::uint32_t t = corner / 3;
            if (!alive_[t]) {
                if (previous == kNone) {
                    head_[a] = next_[corner];
                } else {
                    next_[previous] = next_[corner];
                }
                continue;
            }
            previous = corner;
            const std::uint32_t here = wedge_[corners_[corner]];
            for (std::uint32_t k = 1; k < 3; ++k) {
                const std::uint32_t other = 3 * t + (corner % 3 + k) % 3;
                const std::uint32_t n = point(other), there = wedge_[corners_[other]];
                if (seen_[n] != stamp_) {
                    seen_[n] = stamp_;
                    slot_[n] = static_cast<std::uint32_t>(edges_.size());
                    edges_.push_back({n, 1, here, there, {t, t}, false});
                    continue;
                }
                Edge& e = edges_[slot_[n]];
                if (e.faces == 1) {
                    e.face[1] = t;
                }
                ++e.faces;
                e.seam = e.seam || e.wedge_here != here || e.wedge_there != there;
            }
        }
    }

    bool has_point(std::uint32_t t, std::uint32_t p) const {
        return point(3 * std::size_t{t}) == p || point(3 * std::size_t{t} + 1) == p ||
               point(3 * std::size_t{t} + 2) == p;
    }

    // A live triangle with the points a, b and (unless kNone) c.
    bool connected(std::uint32_t a, std::uint32_t b, std::uint32_t c) const {
        for (std::uint32_t corner = head_[a]; corner != kNone; corner = next_[corner]) {
            const std::uint32_t t = corner / 3;
            if (alive_[t] && has_point(t, b) && (c == kNone || has_point(t, c))) {
                return true;
            }
        }
        return false;
    }

    static bool cheaper(const Candidate& x, const Candidate& y) {
        return x.key != y.key ? x.key < y.key : x.point < y.point;
    }

    // The collapses `a` may make by its edges (not yet checked), cheapest first, in candidates_.
    void list_candidates(std::uint32_t a) {
        gather(a);
        find_candidates(a);
        std::sort(candidates_.begin(), candidates_.end(), cheaper);
    }

    // The same from the edges in edges_, in no particular order.
    void find_candidates(std::uint32_t a) {
        candidates_.clear();
        std::uint32_t specials = 0, borders = 0;
        for (const Edge& e : edges_) {
            if (e.faces > 2) {
                return;
            }
            specials += e.special();
            borders += e.faces == 1;
        }
        // Where seams or borders end or meet, or a seam runs into a border.
        if (specials != 0 && (specials != 2 || borders == 1)) {
            return;
        }
        for (std::uint32_t i = 0; i < edges_.size(); ++i) {
            const Edge& e = edges_[i];
            if (specials != 0 && !e.special()) {
                continue;
            }
            const std::uint32_t b = e.point;
            const Point3 to = positions_[b];
            const double weight = quadrics_[a].weight + quadrics_[b].weight;
            const double squared =
                weight > 0 ? std::max(0.0, quadrics_[a].value(to) + quadrics_[b].value(to)) / weight : 0.0;
            if (squared > limit_ * limit_) {
                continue;
            }
            const Point3 d = sub(to, positions_[a]);
            // Short edges first among equals, which keeps triangles well shaped on flat ground.
            candidates_.push_back({squared + 1e-7 * dot3(d, d), i, b});
        }
    }

    // How far the corner's attributes move, as a share of what is allowed.
    double attribute_drift(std::uint32_t triangle, std::uint32_t corner, std::uint32_t to_vertex) const {
        const std::size_t base = 3 * std::size_t{triangle};
        const std::uint32_t va = corners_[corner], vp = corners_[base + (corner + 1) % 3],
                            vq = corners_[base + (corner + 2) % 3];
        const Point3 a = positions_[point_of_[va]];
        const Point3 e1 = sub(positions_[point_of_[vp]], a), e2 = sub(positions_[point_of_[vq]], a);
        const Point3 d = sub(positions_[point_of_[to_vertex]], a);
        const double g11 = dot3(e1, e1), g12 = dot3(e1, e2), g22 = dot3(e2, e2);
        const double det = g11 * g22 - g12 * g12;
        if (!(det > 0)) {
            return std::numeric_limits<double>::infinity();
        }
        // The new position in the old triangle's plane, where its mapping says what belongs there.
        const double d1 = dot3(d, e1), d2 = dot3(d, e2);
        const double s = (g22 * d1 - g12 * d2) / det, t = (g11 * d2 - g12 * d1) / det;
        const Vertex &x = vertices_[va], &y = vertices_[vp], &z = vertices_[vq], &w = vertices_[to_vertex];
        const auto off = [&](double at_a, double at_p, double at_q, double actual) {
            return std::abs(at_a + s * (at_p - at_a) + t * (at_q - at_a) - actual);
        };
        const double uv_limit = std::max(static_cast<double>(params_.max_uv_error), 1e-6);
        double worst =
            std::max(off(x.uv.x, y.uv.x, z.uv.x, w.uv.x), off(x.uv.y, y.uv.y, z.uv.y, w.uv.y)) / uv_limit;
        for (int shift = 0; shift < 32; shift += 8) {
            const auto channel = [shift](const Vertex& v) {
                return static_cast<double>((v.color >> shift) & 0xffu);
            };
            worst = std::max(worst, off(channel(x), channel(y), channel(z), channel(w)) / kColorDrift);
        }
        return worst;
    }

    // Whether `a` may collapse along edges_[index] (edges_ holds a's edges). Fills the plan.
    bool check(std::uint32_t a, std::uint32_t index) {
        const Edge edge = edges_[index];
        const std::uint32_t b = edge.point;

        // The wedges of a that the dying triangles join to wedges of b.
        std::array<std::uint32_t, 2> from{kNone, kNone}, to{kNone, kNone}, third{kNone, kNone};
        for (std::uint32_t f = 0; f < edge.faces; ++f) {
            const std::size_t base = 3 * std::size_t{edge.face[f]};
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t at = point(base + k);
                if (at == a) {
                    from[f] = wedge_[corners_[base + k]];
                } else if (at == b) {
                    to[f] = corners_[base + k];
                } else {
                    third[f] = at;
                }
            }
        }
        if (edge.faces == 2 && from[0] == from[1] && wedge_[to[0]] != wedge_[to[1]]) {
            return false;
        }
        // Any other common neighbour would leave an edge with too many triangles.
        for (const Edge& e : edges_) {
            if (e.point != b && e.point != third[0] && e.point != third[1] && connected(e.point, b, kNone)) {
                return false;
            }
        }

        survivors_.clear();
        double lost = -1;
        for (std::uint32_t corner = head_[a]; corner != kNone; corner = next_[corner]) {
            const std::uint32_t t = corner / 3;
            lost = std::max(lost, lost_[t]);
            if (has_point(t, b)) {
                continue;
            }
            const std::size_t base = 3 * std::size_t{t};
            const std::uint32_t p = point(base + (corner + 1) % 3), q = point(base + (corner + 2) % 3);
            if (connected(p, q, b)) {
                return false; // two triangles on the same points
            }
            const std::uint32_t wedge = wedge_[corners_[corner]];
            const std::uint32_t vertex = from[0] == wedge ? to[0] : from[1] == wedge ? to[1] : kNone;
            if (vertex == kNone) {
                return false; // the other side of a seam
            }
            Survivor s{t, corner, vertex, corners_of(t), 0};
            const auto before = s.after;
            s.after[corner % 3] = positions_[b];
            const Point3 n0 = cross3(sub(before[1], before[0]), sub(before[2], before[0]));
            const Point3 n1 = cross3(sub(s.after[1], s.after[0]), sub(s.after[2], s.after[0]));
            const double l0 = std::sqrt(dot3(n0, n0)), l1 = std::sqrt(dot3(n1, n1));
            if (!(l1 > 0) || !(dot3(n0, n1) >= kFlip * l0 * l1)) {
                return false;
            }
            const double q1 = quality(s.after, l1);
            if (q1 < kSliver && q1 < 0.5 * quality(before, l0)) {
                return false;
            }
            s.drift = drift_[t] + attribute_drift(t, corner, vertex);
            if (!(s.drift <= 1.0)) {
                return false;
            }
            survivors_.push_back(s);
        }
        if (survivors_.empty()) {
            return false; // the part would vanish
        }

        // Every point the surface leaves behind stays within the limit of what replaces it.
        removed_.clear();
        const auto place = [&](std::uint32_t p) {
            const double close_enough = 0.0625 * limit_ * limit_;
            double best = std::numeric_limits<double>::infinity();
            std::uint32_t where = 0;
            for (std::uint32_t i = 0; i < survivors_.size() && best > close_enough; ++i) {
                const double d = triangle_distance_sq(positions_[p], survivors_[i].after);
                if (d < best) {
                    best = d;
                    where = i;
                }
            }
            if (!(best <= limit_ * limit_)) {
                return -1.0;
            }
            const double distance = std::sqrt(best);
            removed_.push_back({where, p, distance});
            return distance;
        };
        double step = place(a);
        if (step < 0) {
            return false;
        }
        for (std::uint32_t f = 0; f < edge.faces; ++f) {
            const std::uint32_t c = third[f];
            if (f == 1 && c == third[0]) {
                break;
            }
            const std::uint32_t dying = edge.faces == 2 && third[0] == third[1] ? 2u : 1u;
            if (valence_[c] == dying) {
                const double d = place(c);
                if (d < 0) {
                    return false;
                }
                step = std::max(step, d);
            }
        }
        for (std::uint32_t corner = head_[a]; corner != kNone; corner = next_[corner]) {
            for (std::uint32_t p = first_point_[corner / 3]; p != kNone; p = next_point_[p]) {
                if (place(p) < 0) {
                    return false;
                }
            }
        }
        // Points no longer remembered may have moved by as much again.
        lost_after_ = lost < 0 ? -1.0 : lost + step;
        if (lost_after_ > limit_) {
            return false;
        }

        // A border or seam also keeps its own line: the surface above may cover a filled notch.
        other_ = kNone;
        if (edge.special()) {
            for (const Edge& e : edges_) {
                if (e.point != b && e.special()) {
                    other_ = e.point;
                }
            }
            if (other_ == kNone) {
                return false;
            }
            const Point3 kept = positions_[other_];
            const double off = std::sqrt(segment_distance_sq(positions_[a], positions_[b], kept));
            line_after_ = std::max({line_[a], line_[b], line_[other_]}) + off;
            if (!(line_after_ <= limit_)) {
                return false;
            }
        }
        return true;
    }

    // Applies the plan of the last successful check(a, ...).
    void apply(std::uint32_t a, std::uint32_t b) {
        for (std::uint32_t corner = head_[a]; corner != kNone; corner = next_[corner]) {
            first_point_[corner / 3] = kNone;
        }
        for (std::uint32_t corner = head_[a]; corner != kNone;) {
            const std::uint32_t following = next_[corner], t = corner / 3;
            if (has_point(t, b)) {
                alive_[t] = 0;
                --alive_count_;
                for (std::size_t k = 0; k < 3; ++k) {
                    --valence_[point(3 * std::size_t{t} + k)];
                }
            }
            corner = following;
        }
        // The survivors move to b's list.
        for (const Survivor& s : survivors_) {
            corners_[s.corner] = s.vertex;
            drift_[s.triangle] = s.drift;
            lost_[s.triangle] = lost_after_;
            next_[s.corner] = head_[b];
            head_[b] = s.corner;
            --valence_[a];
            ++valence_[b];
        }
        head_[a] = kNone;
        // Each triangle remembers the removed points that are farthest from it.
        std::sort(removed_.begin(), removed_.end(), [](const Removed& x, const Removed& y) {
            return x.survivor != y.survivor   ? x.survivor < y.survivor
                   : x.distance != y.distance ? x.distance > y.distance
                                              : x.point < y.point;
        });
        std::size_t kept = 0;
        for (std::size_t i = 0; i < removed_.size(); ++i) {
            const Removed& r = removed_[i];
            const std::uint32_t t = survivors_[r.survivor].triangle;
            kept = i > 0 && removed_[i - 1].survivor == r.survivor ? kept + 1 : 0;
            if (kept < kKeptPoints) {
                next_point_[r.point] = first_point_[t];
                first_point_[t] = r.point;
            } else {
                lost_[t] = std::max(lost_[t], r.distance);
            }
        }
        quadrics_[b].add(quadrics_[a]);
        if (other_ != kNone) {
            line_[b] = line_[other_] = line_after_;
        }
    }

    void build_quadrics() {
        quadrics_.assign(positions_.size(), {});
        for (std::uint32_t t = 0; t < alive_.size(); ++t) {
            if (!alive_[t]) {
                continue;
            }
            const auto p = corners_of(t);
            Point3 n = cross3(sub(p[1], p[0]), sub(p[2], p[0]));
            const double twice = std::sqrt(dot3(n, n));
            n = {n.x / twice, n.y / twice, n.z / twice};
            for (std::size_t k = 0; k < 3; ++k) {
                quadrics_[point(3 * std::size_t{t} + k)].add_plane(n, p[0], 0.5 * twice);
            }
        }
        // Planes through borders and seams, square to their faces, hold those lines in place.
        // The edges are kept for the first queueing: nothing changes in between.
        all_edges_.clear();
        edge_start_.assign(positions_.size() + 1, 0);
        for (std::uint32_t a = 0; a < positions_.size(); ++a) {
            gather(a);
            all_edges_.insert(all_edges_.end(), edges_.begin(), edges_.end());
            edge_start_[a + 1] = all_edges_.size();
            for (const Edge& e : edges_) {
                if (e.point < a || !(e.special() || e.faces > 2)) {
                    continue;
                }
                const Point3 along = sub(positions_[e.point], positions_[a]);
                for (std::uint32_t f = 0; f < std::min(e.faces, 2u); ++f) {
                    const auto p = corners_of(e.face[f]);
                    const Point3 face = cross3(sub(p[1], p[0]), sub(p[2], p[0]));
                    Point3 n = cross3(along, face);
                    const double length = std::sqrt(dot3(n, n));
                    if (!(length > 0)) {
                        continue;
                    }
                    n = {n.x / length, n.y / length, n.z / length};
                    const double weight = kBorderWeight * dot3(along, along);
                    quadrics_[a].add_plane(n, positions_[a], weight);
                    quadrics_[e.point].add_plane(n, positions_[a], weight);
                }
            }
        }
    }

    void push(const Queued& entry) {
        queue_.push_back(entry);
        std::push_heap(queue_.begin(), queue_.end(), later);
    }

    // Queues `a` by its cheapest collapse, checked or not.
    void requeue(std::uint32_t a) {
        ++version_[a];
        gather(a);
        find_candidates(a);
        if (!candidates_.empty()) {
            push({std::min_element(candidates_.begin(), candidates_.end(), cheaper)->key, a, version_[a]});
        }
    }

    void collapse_all() {
        const std::size_t points = positions_.size(), triangles = alive_.size();
        seen_.assign(points, 0);
        slot_.assign(points, 0);
        version_.assign(points, 0);
        line_.assign(points, 0.0);
        next_point_.assign(points, kNone);
        first_point_.assign(triangles, kNone);
        lost_.assign(triangles, -1.0);
        drift_.assign(triangles, 0.0);
        build_quadrics();
        queue_.reserve(points * 2);
        for (std::uint32_t a = 0; a < points; ++a) {
            ++version_[a];
            edges_.assign(all_edges_.begin() + static_cast<std::ptrdiff_t>(edge_start_[a]),
                          all_edges_.begin() + static_cast<std::ptrdiff_t>(edge_start_[a + 1]));
            find_candidates(a);
            if (!candidates_.empty()) {
                queue_.push_back({std::min_element(candidates_.begin(), candidates_.end(), cheaper)->key, a,
                                  version_[a]});
            }
        }
        std::make_heap(queue_.begin(), queue_.end(), later);
        while (!queue_.empty() && alive_count_ > params_.target_triangles) {
            std::pop_heap(queue_.begin(), queue_.end(), later);
            const Queued entry = queue_.back();
            queue_.pop_back();
            const std::uint32_t a = entry.point;
            if (entry.version != version_[a]) {
                continue;
            }
            list_candidates(a);
            for (const Candidate& c : candidates_) {
                if (!check(a, c.edge)) {
                    continue;
                }
                if (!queue_.empty() && c.key > entry.key && later({c.key, a, 0}, queue_.front())) {
                    push({c.key, a, entry.version}); // others are cheaper now
                    break;
                }
                const std::uint32_t b = c.point;
                touched_.clear();
                for (const Edge& e : edges_) {
                    touched_.push_back(e.point); // b among them
                }
                apply(a, b);
                ++version_[a];
                for (const std::uint32_t p : touched_) {
                    requeue(p); // rewrites candidates_: leave the loop
                }
                break;
            }
        }
    }

    std::span<const Vertex> vertices_;
    std::vector<std::uint32_t> corners_; // vertex of each triangle corner, as it is now
    SimplifyParams params_;
    double diagonal_ = 0, limit_ = 0;

    std::vector<std::uint32_t> point_of_, wedge_; // by vertex
    std::vector<Point3> positions_;               // by point
    std::vector<std::uint32_t> head_, next_;      // the corners at each point: linked lists
    std::vector<std::uint32_t> valence_;          // live triangles at each point
    std::vector<std::uint8_t> alive_;             // by triangle
    std::size_t alive_count_ = 0;

    std::vector<Quadric> quadrics_;
    std::vector<std::uint32_t> version_, seen_, slot_;
    std::vector<double> line_;                            // by point: how far its border or seam moved
    std::vector<std::uint32_t> first_point_, next_point_; // removed points remembered by a triangle
    std::vector<double> lost_;                            // by triangle: bound for forgotten ones, or -1
    std::vector<double> drift_;                           // by triangle: attribute drift so far
    std::uint32_t stamp_ = 0;

    std::vector<Queued> queue_;
    std::vector<Edge> edges_;
    std::vector<Candidate> candidates_;
    std::vector<Survivor> survivors_;
    std::vector<Removed> removed_;
    std::vector<std::uint32_t> touched_;
    std::uint32_t other_ = kNone;
    double lost_after_ = -1, line_after_ = 0;

    // Scratch of build_points, drop_loose_parts and build_quadrics.
    struct Part {
        Point3 low{}, high{};
        std::size_t triangles = 0;
        bool seen = false;
    };
    std::vector<std::uint8_t> used_, gone_;
    std::vector<std::uint32_t> table_, next_wedge_, parent_;
    std::vector<Part> parts_;
    std::vector<std::pair<double, std::uint32_t>> little_;
    std::vector<Edge> all_edges_;
    std::vector<std::size_t> edge_start_;
};

} // namespace

std::vector<std::uint32_t> simplify(std::span<const Vertex> vertices, std::span<const std::uint32_t> indices,
                                    const SimplifyParams& params) {
    const std::vector<std::uint32_t> unchanged(indices.begin(), indices.end());
    if (indices.size() % 3 != 0 || indices.size() >= kNone || vertices.size() >= kNone) {
        return unchanged;
    }
    for (const std::uint32_t v : indices) {
        if (v >= vertices.size()) {
            return unchanged;
        }
        const Vec3 p = vertices[v].position;
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return unchanged;
        }
    }
    if (indices.empty()) {
        return unchanged;
    }
    // A huge mesh does not leave its room behind.
    constexpr std::size_t kKeep = std::size_t{1} << 18;
    if (vertices.size() > kKeep || indices.size() > 3 * kKeep) {
        return Simplifier{}.run(vertices, indices, params);
    }
    thread_local Simplifier simplifier;
    return simplifier.run(vertices, indices, params);
}

} // namespace oe::render

#include "oe/sim/road_graph.hpp"

#include "oe/sim/nav_grid.hpp"
#include "oe/sim/vec.hpp"
#include "street_height.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace oe::sim {
namespace {

struct Segment {
    std::uint32_t street = 0;
    std::uint32_t a = 0, b = 0; // nodes at its ends
    float half_width = 0;
    bool water = false;
    std::vector<std::pair<float, std::uint32_t>> splits; // (t, node) inside the segment
};

// Closest point of segment ab to p on the ground: parameter t and squared distance.
std::pair<float, float> project(Vec3 p, Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float len = dx * dx + dy * dy;
    float t = len > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / len : 0;
    t = std::clamp(t, 0.0f, 1.0f);
    const float ex = a.x + t * dx - p.x, ey = a.y + t * dy - p.y;
    return {t, ex * ex + ey * ey};
}

// Where segments ab and cd cross on the ground, ends included: (t on ab, u on cd).
// `ea` and `ec` are how far past the ends (as a fraction of each segment) still counts.
std::optional<std::pair<float, float>> crossing(Vec3 a, Vec3 b, Vec3 c, Vec3 d, float ea, float ec) {
    const float rx = b.x - a.x, ry = b.y - a.y, sx = d.x - c.x, sy = d.y - c.y;
    const float den = rx * sy - ry * sx;
    if (std::abs(den) < 1e-6f) {
        return std::nullopt;
    }
    const float qx = c.x - a.x, qy = c.y - a.y;
    const float t = (qx * sy - qy * sx) / den, u = (qx * ry - qy * rx) / den;
    if (t < -ea || t > 1 + ea || u < -ec || u > 1 + ec) {
        return std::nullopt;
    }
    return std::pair{std::clamp(t, 0.0f, 1.0f), std::clamp(u, 0.0f, 1.0f)};
}

// Distance (world units) within which a crossing counts as at a segment's end point.
constexpr float kEndSnap = 1.0f;

} // namespace

RoadGraph RoadGraph::build(const model::Map& map, const Options& options) {
    RoadGraph g;
    std::vector<Segment> segs;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> ends; // per street: first and last node
    std::vector<std::pair<std::uint32_t, std::uint32_t>> street_segments; // per street: first segment, count

    std::vector<std::uint32_t> rules; // per street
    std::uint32_t street = 0;
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::Street) {
            continue;
        }
        const std::uint32_t index = street++;
        rules.push_back(kNone);
        if (e.road) {
            rules.back() = static_cast<std::uint32_t>(g.rules_.size());
            g.rules_.push_back(*e.road);
        }
        if (e.points.size() < 2) {
            ends.emplace_back(kNone, kNone);
            street_segments.emplace_back(static_cast<std::uint32_t>(segs.size()), 0);
            continue;
        }
        bool water = false;
        if (options.grid && !options.grid->empty()) {
            std::size_t wet = 0;
            for (const auto& p : e.points) {
                const auto cell = options.grid->cell_at(p.x, p.y);
                wet += cell && options.grid->water_cell(*cell);
            }
            water = wet * 2 > e.points.size();
        }
        const auto first_node = static_cast<std::uint32_t>(g.nodes_.size());
        const float offset = options.grid && !water
                                 ? detail::street_height_offset(map.terrain, *options.grid, e.points)
                                 : 0;
        for (Vec3 p : e.points) {
            p.z -= offset;
            g.nodes_.push_back(p);
        }
        const auto first_seg = static_cast<std::uint32_t>(segs.size());
        for (std::size_t i = 0; i + 1 < e.points.size(); ++i) {
            Segment s;
            s.street = index;
            s.a = first_node + static_cast<std::uint32_t>(i);
            s.b = s.a + 1;
            s.half_width = street_half_width(i < e.widths.size() ? e.widths[i] : 0);
            s.water = water;
            segs.push_back(std::move(s));
        }
        ends.emplace_back(first_node, static_cast<std::uint32_t>(g.nodes_.size() - 1));
        street_segments.emplace_back(first_seg, static_cast<std::uint32_t>(segs.size()) - first_seg);
    }
    g.streets_ = street;

    // Crossings: where two segments of different streets (or of one street that
    // crosses itself) meet at the same height, they share a node: a new node inside
    // both, or an end point of one that splits the other. Segments that meet at end
    // points only are linked by a zero-length edge.
    std::vector<RoadEdge> links;
    std::vector<bool> connected(g.nodes_.size(), false); // end points that met another street here
    auto has_split = [](const Segment& s, std::uint32_t node) {
        return std::any_of(s.splits.begin(), s.splits.end(), [&](const auto& x) { return x.second == node; });
    };
    auto has_link = [&](std::uint32_t a, std::uint32_t b) {
        return std::any_of(links.begin(), links.end(), [&](const RoadEdge& l) {
            return (l.a == a && l.b == b) || (l.a == b && l.b == a);
        });
    };
    for (std::size_t i = 0; i < segs.size(); ++i) {
        const Vec3 a = g.nodes_[segs[i].a], b = g.nodes_[segs[i].b];
        const float len_i = distance_xy(a, b);
        if (len_i <= 0) {
            continue;
        }
        for (std::size_t j = i + 1; j < segs.size(); ++j) {
            const std::uint32_t ia = segs[i].a, ib = segs[i].b, ja = segs[j].a, jb = segs[j].b;
            if (segs[j].water != segs[i].water || ja == ib || jb == ia || ja == ia || jb == ib) {
                continue; // neighbours along one street
            }
            const Vec3 c = g.nodes_[ja], d = g.nodes_[jb];
            if (std::max(c.x, d.x) < std::min(a.x, b.x) - kEndSnap ||
                std::min(c.x, d.x) > std::max(a.x, b.x) + kEndSnap ||
                std::max(c.y, d.y) < std::min(a.y, b.y) - kEndSnap ||
                std::min(c.y, d.y) > std::max(a.y, b.y) + kEndSnap) {
                continue;
            }
            const float len_j = distance_xy(c, d);
            if (len_j <= 0) {
                continue;
            }
            const auto x = crossing(a, b, c, d, kEndSnap / len_i, kEndSnap / len_j);
            if (!x) {
                continue;
            }
            const Vec3 p = lerp(a, b, x->first), q = lerp(c, d, x->second);
            if (std::abs(p.z - q.z) > options.level_tolerance) {
                continue; // one passes over the other
            }
            const std::uint32_t at_i = x->first * len_i <= kEndSnap ? ia
                                       : (1 - x->first) * len_i <= kEndSnap ? ib
                                                                            : kNone;
            const std::uint32_t at_j = x->second * len_j <= kEndSnap ? ja
                                       : (1 - x->second) * len_j <= kEndSnap ? jb
                                                                             : kNone;
            if (at_i != kNone) {
                connected[at_i] = true;
            }
            if (at_j != kNone) {
                connected[at_j] = true;
            }
            if (at_i == kNone && at_j == kNone) {
                const auto node = static_cast<std::uint32_t>(g.nodes_.size());
                g.nodes_.push_back({p.x, p.y, (p.z + q.z) * 0.5f});
                segs[i].splits.emplace_back(x->first, node);
                segs[j].splits.emplace_back(x->second, node);
            } else if (at_j == kNone) {
                if (has_split(segs[j], at_i)) {
                    continue; // found from the neighbouring segment already
                }
                segs[j].splits.emplace_back(x->second, at_i);
            } else if (at_i == kNone) {
                if (has_split(segs[i], at_j)) {
                    continue;
                }
                segs[i].splits.emplace_back(x->first, at_j);
            } else {
                if (has_link(at_i, at_j)) {
                    continue;
                }
                RoadEdge link;
                link.a = at_i;
                link.b = at_j;
                link.length = distance_xy(g.nodes_[at_i], g.nodes_[at_j]);
                link.half_width = std::min(segs[i].half_width, segs[j].half_width);
                link.street = segs[i].street;
                link.water = segs[i].water;
                links.push_back(link);
            }
            ++g.crossings_;
        }
    }

    // Street ends that touch another street: joined by a short edge to the nearest
    // point of it (a node there, or a new node splitting its segment). Ends already
    // linked by a crossing are left alone.
    for (std::uint32_t s = 0; s < ends.size(); ++s) {
        for (const std::uint32_t end : {ends[s].first, ends[s].second}) {
            if (end == kNone || connected[end]) {
                continue;
            }
            const Vec3 p = g.nodes_[end];
            float end_half_width = 1e30f;
            for (const auto& seg : segs) {
                if (seg.street == s && (seg.a == end || seg.b == end) && seg.half_width > 0) {
                    end_half_width = seg.half_width;
                }
            }
            float best = 1e30f, best_t = 0;
            std::size_t best_seg = segs.size();
            for (std::size_t k = 0; k < segs.size(); ++k) {
                const auto& seg = segs[k];
                if (seg.street == s) {
                    continue;
                }
                const auto [t, d2] = project(p, g.nodes_[seg.a], g.nodes_[seg.b]);
                const float reach = std::max(options.join_distance, seg.half_width);
                if (d2 > reach * reach || d2 >= best) {
                    continue;
                }
                const Vec3 q = lerp(g.nodes_[seg.a], g.nodes_[seg.b], t);
                if (std::abs(q.z - p.z) > options.level_tolerance) {
                    continue;
                }
                best = d2;
                best_t = t;
                best_seg = k;
            }
            if (best_seg == segs.size()) {
                continue; // a dead end
            }
            auto& seg = segs[best_seg];
            const Vec3 a = g.nodes_[seg.a], b = g.nodes_[seg.b];
            const float seg_len = distance_xy(a, b);
            std::uint32_t target;
            if (best_t * seg_len <= options.join_distance) {
                target = seg.a;
            } else if ((1 - best_t) * seg_len <= options.join_distance) {
                target = seg.b;
            } else {
                target = static_cast<std::uint32_t>(g.nodes_.size());
                g.nodes_.push_back(lerp(a, b, best_t));
                seg.splits.emplace_back(best_t, target);
            }
            RoadEdge link;
            link.a = end;
            link.b = target;
            link.length = distance_xy(p, g.nodes_[target]);
            // As wide as the street that ends here: with a motorway's width its lane lay hundreds of
            // units beside the slip road that this link carries on.
            link.half_width = std::min(seg.half_width, end_half_width);
            link.street = s;
            link.water = seg.water;
            links.push_back(link);
            ++g.joins_;
        }
    }

    // Edges: each segment cut at its splits, then the links.
    for (auto& seg : segs) {
        std::sort(seg.splits.begin(), seg.splits.end());
        std::uint32_t prev = seg.a;
        auto add = [&](std::uint32_t next) {
            if (next == prev) {
                return;
            }
            RoadEdge e;
            e.a = prev;
            e.b = next;
            e.length = distance_xy(g.nodes_[prev], g.nodes_[next]);
            e.half_width = seg.half_width;
            e.street = seg.street;
            e.water = seg.water;
            e.rules = rules[seg.street];
            g.edges_.push_back(e);
            prev = next;
        };
        for (const auto& [t, node] : seg.splits) {
            add(node);
        }
        add(seg.b);
    }
    for (const auto& l : links) {
        if (l.a != l.b) {
            g.edges_.push_back(l);
        }
    }

    // Adjacency (CSR).
    g.first_.assign(g.nodes_.size() + 1, 0);
    for (const auto& e : g.edges_) {
        ++g.first_[e.a + 1];
        ++g.first_[e.b + 1];
    }
    for (std::size_t i = 1; i < g.first_.size(); ++i) {
        g.first_[i] += g.first_[i - 1];
    }
    g.adjacent_.assign(g.edges_.size() * 2, 0);
    std::vector<std::uint32_t> fill(g.first_.begin(), g.first_.end() - 1);
    for (std::uint32_t i = 0; i < g.edges_.size(); ++i) {
        g.adjacent_[fill[g.edges_[i].a]++] = i;
        g.adjacent_[fill[g.edges_[i].b]++] = i;
    }
    g.index_edges();
    return g;
}

void RoadGraph::index_edges() {
    if (edges_.empty()) {
        return;
    }
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (const auto& n : nodes_) {
        x0 = std::min(x0, n.x);
        y0 = std::min(y0, n.y);
        x1 = std::max(x1, n.x);
        y1 = std::max(y1, n.y);
    }
    bucket_origin_ = {x0 - 1, y0 - 1};
    buckets_x_ = static_cast<std::uint32_t>((x1 - x0 + 2) / bucket_size_) + 1;
    buckets_y_ = static_cast<std::uint32_t>((y1 - y0 + 2) / bucket_size_) + 1;
    auto range = [&](const RoadEdge& e, std::uint32_t& c0, std::uint32_t& c1, std::uint32_t& r0, std::uint32_t& r1) {
        const Vec3 a = nodes_[e.a], b = nodes_[e.b];
        auto col = [&](float x) {
            return std::min(buckets_x_ - 1, static_cast<std::uint32_t>(std::max(0.0f, (x - bucket_origin_.x) / bucket_size_)));
        };
        auto row = [&](float y) {
            return std::min(buckets_y_ - 1, static_cast<std::uint32_t>(std::max(0.0f, (y - bucket_origin_.y) / bucket_size_)));
        };
        c0 = col(std::min(a.x, b.x));
        c1 = col(std::max(a.x, b.x));
        r0 = row(std::min(a.y, b.y));
        r1 = row(std::max(a.y, b.y));
    };
    bucket_first_.assign(std::size_t{buckets_x_} * buckets_y_ + 1, 0);
    for (const auto& e : edges_) {
        std::uint32_t c0, c1, r0, r1;
        range(e, c0, c1, r0, r1);
        for (auto r = r0; r <= r1; ++r) {
            for (auto c = c0; c <= c1; ++c) {
                ++bucket_first_[r * buckets_x_ + c + 1];
            }
        }
    }
    for (std::size_t i = 1; i < bucket_first_.size(); ++i) {
        bucket_first_[i] += bucket_first_[i - 1];
    }
    bucket_edges_.assign(bucket_first_.back(), 0);
    std::vector<std::uint32_t> fill(bucket_first_.begin(), bucket_first_.end() - 1);
    for (std::uint32_t i = 0; i < edges_.size(); ++i) {
        std::uint32_t c0, c1, r0, r1;
        range(edges_[i], c0, c1, r0, r1);
        for (auto r = r0; r <= r1; ++r) {
            for (auto c = c0; c <= c1; ++c) {
                bucket_edges_[fill[r * buckets_x_ + c]++] = i;
            }
        }
    }
}

std::size_t RoadGraph::components() const {
    std::vector<std::uint32_t> parent(nodes_.size());
    std::iota(parent.begin(), parent.end(), 0u);
    auto find = [&](std::uint32_t x) {
        while (parent[x] != x) {
            x = parent[x] = parent[parent[x]];
        }
        return x;
    };
    std::vector<bool> used(nodes_.size(), false);
    for (const auto& e : edges_) {
        if (e.water) {
            continue;
        }
        used[e.a] = used[e.b] = true;
        parent[find(e.a)] = find(e.b);
    }
    std::size_t n = 0;
    for (std::uint32_t i = 0; i < nodes_.size(); ++i) {
        n += used[i] && find(i) == i;
    }
    return n;
}

std::optional<RoadGraph::Place> RoadGraph::nearest(Vec3 p, bool water, float max_distance, float heading,
                                                   bool by_level) const {
    // A street over or under p counts this much farther, so one on p's level wins.
    constexpr float kOtherLevel = 1500;
    if (edges_.empty()) {
        return std::nullopt;
    }
    const auto pc = static_cast<std::int64_t>(std::floor((p.x - bucket_origin_.x) / bucket_size_));
    const auto pr = static_cast<std::int64_t>(std::floor((p.y - bucket_origin_.y) / bucket_size_));
    const auto rings = static_cast<std::int64_t>(std::ceil(max_distance / bucket_size_)) + 1;
    std::optional<Place> best;
    float best_d2 = max_distance * max_distance;
    for (std::int64_t ring = 0; ring <= rings; ++ring) {
        // Cells of this ring are at least (ring - 1) buckets away.
        const float near = static_cast<float>(std::max<std::int64_t>(0, ring - 1)) * bucket_size_;
        if (best && near * near > best_d2) {
            break;
        }
        for (std::int64_t r = pr - ring; r <= pr + ring; ++r) {
            for (std::int64_t c = pc - ring; c <= pc + ring; ++c) {
                if (std::max(std::abs(r - pr), std::abs(c - pc)) != ring || r < 0 || c < 0 ||
                    r >= static_cast<std::int64_t>(buckets_y_) || c >= static_cast<std::int64_t>(buckets_x_)) {
                    continue;
                }
                const auto bucket = static_cast<std::size_t>(r) * buckets_x_ + static_cast<std::size_t>(c);
                for (auto i = bucket_first_[bucket]; i < bucket_first_[bucket + 1]; ++i) {
                    const auto& e = edges_[bucket_edges_[i]];
                    if (e.water != water) {
                        continue;
                    }
                    const auto [t, d2] = project(p, nodes_[e.a], nodes_[e.b]);
                    float score = d2; // squared, with the penalty of crossing the heading
                    if (std::isfinite(heading) && d2 < best_d2) {
                        const Vec3 a = nodes_[e.a], b = nodes_[e.b];
                        const float len = distance_xy(a, b);
                        const float along =
                            len > 0 ? std::abs(((b.x - a.x) * std::cos(heading) + (b.y - a.y) * std::sin(heading)) / len)
                                    : 1.0f;
                        const float d = std::sqrt(d2) + 80 * (1 - along);
                        score = d * d;
                    }
                    if (by_level && d2 < best_d2) {
                        const float z = nodes_[e.a].z + (nodes_[e.b].z - nodes_[e.a].z) * t;
                        if (std::abs(z - p.z) > kUnderBridge) {
                            const float d = std::sqrt(score) + kOtherLevel;
                            score = d * d;
                        }
                    }
                    if (score < best_d2) {
                        best_d2 = score;
                        best = Place{bucket_edges_[i], t, lerp(nodes_[e.a], nodes_[e.b], t), std::sqrt(d2)};
                    }
                }
            }
        }
    }
    return best;
}

LegLanes RoadGraph::lanes(const RoadEdge& e, bool forward) const {
    LegLanes out;
    if (e.rules >= rules_.size()) return out;
    const model::MapRoadRules& r = rules_[e.rules];
    const auto lane = [](float at) { return at >= model::MapRoadRules::kNoLane ? LegLanes::kNone : at; };
    out.known = true;
    out.left_hand = r.left_hand;
    out.divided = r.divided;
    out.usual = forward ? r.forward_lane : r.backward_lane;
    out.passing = lane(forward ? r.forward_pass : r.backward_pass);
    out.priority = lane(forward ? r.forward_priority : r.backward_priority);
    out.limit = r.limit;
    return out;
}

bool RoadGraph::find_route(const Place& from, const Place& to, RouteScratch& s, std::vector<RoutePoint>& out,
                           float start_heading,
                           std::vector<std::uint32_t>* expanded,
                           const std::vector<std::uint32_t>* closed, std::uint32_t not_out,
                          std::uint32_t not_in, float against, const std::vector<std::uint8_t>* shut,
                          std::uint8_t who) const {
    out.clear();
    if (from.edge >= edges_.size() || to.edge >= edges_.size()) {
        return false;
    }
    const RoadEdge& fe = edges_[from.edge];
    const RoadEdge& te = edges_[to.edge];
    // What a length of the edge costs, driven from its node a (forward) or b.
    const auto cost_of = [&](const RoadEdge& e, bool forward) {
        if (e.rules >= rules_.size()) return 1.0f;
        const model::MapRoadRules& r = rules_[e.rules];
        return (forward ? r.forward : r.backward) || (!r.forward && !r.backward) ? 1.0f : std::max(against, 1.0f);
    };
    float straight = 1e30f; // along the one edge both are on
    if (from.edge == to.edge && not_out == kNone && not_in == kNone) {
        const float factor = cost_of(fe, to.t >= from.t);
        if (factor <= 1) {
            out.push_back({from.point, fe.half_width, lanes(fe, to.t >= from.t)});
            out.push_back({to.point, fe.half_width, {}});
            return true;
        }
        straight = fe.length * std::abs(to.t - from.t) * factor; // against a one-way street: or round the block
    }
    const std::size_t n = nodes_.size();
    if (s.stamp.size() != n) {
        s.cost.assign(n, 0);
        s.parent.assign(n, kNone);
        s.stamp.assign(n, 0);
        s.generation = 0;
    }
    if (++s.generation == 0) {
        std::fill(s.stamp.begin(), s.stamp.end(), 0);
        s.generation = 1;
    }
    const std::uint32_t gen = s.generation;
    auto heap_less = [](const auto& a, const auto& b) { return a.first > b.first; };
    auto h = [&](std::uint32_t node) { return distance_xy(nodes_[node], to.point); };
    s.open.clear();
    auto relax = [&](std::uint32_t node, float cost, std::uint32_t parent) {
        if (s.stamp[node] == gen && s.cost[node] <= cost) {
            return;
        }
        s.stamp[node] = gen;
        s.cost[node] = cost;
        s.parent[node] = parent;
        s.open.emplace_back(cost + h(node), node);
        std::push_heap(s.open.begin(), s.open.end(), heap_less);
    };
    // Leaving through the end behind the vehicle means turning round first.
    // A turn preference must not buy a trip around the block for a nearby target.
    const float turn_cost = std::min(kUTurnCost, 0.5f * distance_xy(from.point, to.point));
    auto behind = [&](std::uint32_t node) {
        if (!std::isfinite(start_heading)) {
            return 0.0f;
        }
        const Vec3 d = nodes_[node] - from.point;
        const bool back = d.x * std::cos(start_heading) + d.y * std::sin(start_heading) < 0;
        return back && distance_xy(nodes_[node], from.point) > 1 ? turn_cost : 0.0f;
    };
    if (fe.a != not_out) relax(fe.a, fe.length * from.t * cost_of(fe, false) + behind(fe.a), kNone);
    if (fe.b != not_out) relax(fe.b, fe.length * (1 - from.t) * cost_of(fe, true) + behind(fe.b), kNone);
    // The goal is reached through either end of its edge; the best total wins.
    float best = straight;
    std::uint32_t best_end = kNone;
    while (!s.open.empty()) {
        std::pop_heap(s.open.begin(), s.open.end(), heap_less);
        const auto [estimate, node] = s.open.back();
        s.open.pop_back();
        if (estimate >= best) {
            break;
        }
        if (estimate > s.cost[node] + h(node)) { // pushed as cost + h: equal unless the cost dropped since
            continue; // stale
        }
        if (expanded) {
            expanded->push_back(node);
        }
        if ((node == te.a || node == te.b) && node != not_in) {
            const float total = s.cost[node] + te.length * (node == te.a ? to.t : 1 - to.t) * cost_of(te, node == te.a);
            if (total < best) {
                best = total;
                best_end = node;
            }
        }
        for (auto i = first_[node]; i < first_[node + 1]; ++i) {
            const RoadEdge& e = edges_[adjacent_[i]];
            // Both ends are already seeded. Driving back across the start would
            // merely evade the turn cost by making a U-turn at the next node.
            if (adjacent_[i] == from.edge || e.water != fe.water || (shut && ((*shut)[adjacent_[i]] & who)) ||
                (closed && std::find(closed->begin(), closed->end(), adjacent_[i]) != closed->end())) {
                continue;
            }
            const std::uint32_t next = e.a == node ? e.b : e.a;
            relax(next, s.cost[node] + e.length * cost_of(e, e.a == node), node);
        }
    }
    if (best_end == kNone) {
        if (straight >= 1e30f) return false;
        out.push_back({from.point, fe.half_width, lanes(fe, to.t >= from.t)});
        out.push_back({to.point, fe.half_width, {}});
        return true;
    }
    s.nodes.clear();
    for (std::uint32_t node = best_end; node != kNone; node = s.parent[node]) {
        s.nodes.push_back(node);
    }
    std::reverse(s.nodes.begin(), s.nodes.end());
    // Widths: the width of the edge leaving each point.
    auto leg_between = [&](std::uint32_t a, std::uint32_t b) -> std::pair<float, LegLanes> {
        for (auto i = first_[a]; i < first_[a + 1]; ++i) {
            const RoadEdge& e = edges_[adjacent_[i]];
            if ((e.a == a && e.b == b) || (e.a == b && e.b == a)) {
                return {e.half_width, lanes(e, e.a == a)};
            }
        }
        return {fe.half_width, {}};
    };
    out.push_back({from.point, fe.half_width, lanes(fe, s.nodes.front() == fe.b)});
    for (std::size_t i = 0; i < s.nodes.size(); ++i) {
        const auto [width, on] = i + 1 < s.nodes.size() ? leg_between(s.nodes[i], s.nodes[i + 1])
                                                        : std::pair{te.half_width, lanes(te, best_end == te.a)};
        out.push_back({nodes_[s.nodes[i]], width, on});
    }
    out.push_back({to.point, te.half_width, {}});
    return true;
}

} // namespace oe::sim

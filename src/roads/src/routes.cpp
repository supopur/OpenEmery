#include "oe/roads/routes.hpp"

#include <algorithm>
#include <functional>
#include <queue>

namespace oe::roads {
namespace {

constexpr float kLaneChange = 30 * kMetre; // driven while changing to the next lane
constexpr float kChangeCost = 4;           // seconds

float speed_units(float kmh) { return kmh * model::kRoadUnitsPerKmh; }

struct Found {
    std::vector<float> cost;
    std::vector<std::uint32_t> before;
    std::vector<bool> beside; // came by a lane change
};

using Next = std::function<void(std::uint32_t, const std::function<void(std::uint32_t, float, bool)>&)>;

Found search(std::size_t size, const std::vector<std::uint32_t>& starts, const Next& next) {
    Found f{std::vector<float>(size, 1e30f), std::vector<std::uint32_t>(size, kNone), std::vector<bool>(size, false)};
    using Item = std::pair<float, std::uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
    for (const std::uint32_t s : starts) {
        f.cost[s] = 0;
        open.emplace(0.0f, s);
    }
    while (!open.empty()) {
        const auto [cost, at] = open.top();
        open.pop();
        if (cost > f.cost[at]) {
            continue;
        }
        next(at, [&, from = at, base = cost](std::uint32_t to, float more, bool beside) {
            if (base + more < f.cost[to]) {
                f.cost[to] = base + more;
                f.before[to] = from;
                f.beside[to] = beside;
                open.emplace(base + more, to);
            }
        });
    }
    return f;
}

} // namespace

bool may_drive(const model::RoadNetwork& roads, const LaneRun& lane, bool bus) {
    if (lane.kind != LaneKind::Car && !(bus && lane.kind == LaneKind::Bus)) {
        return false;
    }
    if (!lane.segment) {
        return true;
    }
    const model::RoadSegment* s = roads.segment(lane.segment);
    return s && !closed_to_traffic(*s, lane.direction);
}

std::vector<Route> routes_from(const model::RoadNetwork& roads, const Layout& layout, std::uint32_t junction,
                               bool bus) {
    std::vector<std::uint32_t> entries;
    for (std::uint32_t i = 0; i < layout.lanes.size(); ++i) {
        const LaneRun& l = layout.lanes[i];
        if (l.segment && l.from_junction == junction && may_drive(roads, l, bus)) {
            entries.push_back(i);
        }
    }
    std::vector<Route> out;
    if (entries.empty()) {
        return out;
    }
    const auto next = [&](std::uint32_t at, const auto& go) {
        const LaneRun& l = layout.lanes[at];
        const float time = l.line.length() / speed_units(std::max(5.0f, l.speed));
        for (const std::uint32_t n : l.next) {
            if (may_drive(roads, layout.lanes[n], bus)) {
                // A bus likes its own lane.
                const bool own = bus && layout.lanes[n].kind == LaneKind::Bus;
                go(n, time * (bus && l.segment && l.kind != LaneKind::Bus ? 1.3f : 1.0f) + (own ? 0 : 0.01f), false);
            }
        }
        if (l.segment && l.line.length() > kLaneChange * 1.5f) {
            for (const std::uint32_t n : {l.left, l.right}) {
                if (n != kNone && may_drive(roads, layout.lanes[n], bus)) {
                    go(n, kChangeCost, true);
                }
            }
        }
    };
    std::vector<Found> found;
    for (const std::uint32_t e : entries) {
        found.push_back(search(layout.lanes.size(), {e}, next));
    }
    std::size_t turn = 0;
    for (std::uint32_t goal = 0; goal < layout.junctions.size(); ++goal) {
        if (goal == junction || !roads.nodes[goal].gate.on) {
            continue;
        }
        // The next lane in turn whose way is about as good as the best.
        const auto best_exit = [&](const Found& f) {
            std::uint32_t best = kNone;
            for (std::uint32_t i = 0; i < layout.lanes.size(); ++i) {
                const LaneRun& l = layout.lanes[i];
                if (l.segment && l.to_junction == goal && f.cost[i] < 1e29f && (best == kNone || f.cost[i] < f.cost[best])) {
                    best = i;
                }
            }
            return best;
        };
        float best = 1e30f;
        std::vector<std::uint32_t> exits;
        for (const Found& f : found) {
            exits.push_back(best_exit(f));
            if (exits.back() != kNone) {
                best = std::min(best, f.cost[exits.back()]);
            }
        }
        if (best > 1e29f) {
            continue;
        }
        std::size_t pick = turn++ % found.size();
        for (std::size_t i = 0; i < found.size(); ++i) {
            const std::size_t k = (pick + i) % found.size();
            if (exits[k] != kNone && found[k].cost[exits[k]] <= best + kChangeCost * 0.5f) {
                pick = k;
                break;
            }
        }
        const Found& f = found[pick];
        if (exits[pick] == kNone) {
            continue;
        }
        std::vector<std::uint32_t> chain;
        for (std::uint32_t at = exits[pick]; at != kNone; at = f.before[at]) {
            chain.push_back(at);
        }
        std::reverse(chain.begin(), chain.end());
        Route r;
        r.from = layout.junctions[junction].node;
        r.to = layout.junctions[goal].node;
        // How many changes each segment sees: they share its length.
        for (std::size_t i = 0; i < chain.size();) {
            std::size_t end = i + 1;
            while (end < chain.size() && f.beside[chain[end]]) {
                ++end;
            }
            const auto parts = static_cast<float>(end - i);
            for (std::size_t k = i; k < end; ++k) {
                const float whole = layout.lanes[chain[k]].line.length();
                const auto n = static_cast<float>(k - i);
                r.legs.push_back({chain[k], whole * n / parts, whole * (n + 1) / parts});
            }
            i = end;
        }
        for (std::size_t i = 0; i < r.legs.size(); ++i) {
            const RouteLeg& leg = r.legs[i];
            const LaneRun& l = layout.lanes[leg.lane];
            const bool changes = i + 1 < r.legs.size() && leg.to < l.line.length() - 0.5f;
            const bool came = i > 0 && leg.from > 0.5f;
            const float from = leg.from + (came ? kLaneChange / 2 : 0), to = leg.to - (changes ? kLaneChange / 2 : 0);
            const auto z = [&](Vec2 p) {
                float best_far = 1e30f, height = 0;
                for (std::size_t k = 0; k + 1 < l.points.size(); ++k) {
                    const Vec2 a = flat(l.points[k]), d = flat(l.points[k + 1]) - a;
                    const float t = std::clamp(dot(p - a, d) / std::max(1e-3f, dot(d, d)), 0.0f, 1.0f);
                    if (const float far = distance(p, a + d * t); far < best_far) {
                        best_far = far;
                        height = std::lerp(l.points[k].z, l.points[k + 1].z, t);
                    }
                }
                return height;
            };
            const model::RoadSegment* s = roads.segment(l.segment);
            std::vector<float> at{from};
            for (std::size_t k = l.line.index(from) + 1; k < l.line.points().size() && l.line.at(k) < to - 1; ++k) {
                if (l.line.at(k) > at.back() + 1) {
                    at.push_back(l.line.at(k));
                }
            }
            // A point where a sign changes something.
            if (s) {
                for (const auto& sign : s->signs) {
                    if (sign.direction != l.direction) {
                        continue;
                    }
                    const SegmentShape& shape = *layout.shape(l.segment);
                    const Vec2 p = shape.line.point(sign.at * shape.line.length());
                    if (const float on = l.line.nearest(p).s; on > from + 1 && on < to - 1) {
                        at.push_back(on);
                    }
                }
                std::sort(at.begin(), at.end());
            }
            at.push_back(to);
            for (std::size_t k = 0; k < at.size(); ++k) {
                const Vec2 p = l.line.point(at[k]);
                if (!r.points.empty() && distance(flat(r.points.back()), p) < 1) {
                    continue; // where two lanes meet
                }
                const float middle = k + 1 < at.size() ? (at[k] + at[k + 1]) / 2 : at[k] - 1;
                float speed = l.speed, pass = 0;
                if (s) {
                    const SegmentShape& shape = *layout.shape(l.segment);
                    const float t = shape.line.nearest(l.line.point(middle)).s / std::max(1.0f, shape.line.length());
                    speed = speed_at(*s, l.direction, t);
                    pass = overtaking_at(*s, l.direction, t) ? l.pass : 0;
                }
                // The leg that ends here belongs to the lane before; the one that begins here is ours.
                r.points.push_back({p.x, p.y, z(p)});
                r.limits.push_back(speed_units(speed));
                r.passes.push_back(k + 1 < at.size() ? pass : 0); // not into a junction or a lane change
            }
        }
        if (r.points.size() >= 2) {
            r.limits.pop_back();
            r.passes.pop_back();
            out.push_back(std::move(r));
        }
    }
    return out;
}

std::vector<WalkRoute> walks_from(const model::RoadNetwork& roads, const Layout& layout, std::uint32_t junction) {
    std::vector<WalkRoute> out;
    const std::uint32_t start = junction < layout.walk_gates.size() ? layout.walk_gates[junction] : kNone;
    if (start == kNone) {
        return out;
    }
    std::vector<std::vector<std::uint32_t>> at(layout.walk_nodes.size());
    for (std::uint32_t i = 0; i < layout.walkways.size(); ++i) {
        at[layout.walkways[i].a].push_back(i);
        at[layout.walkways[i].b].push_back(i);
    }
    const Found f = search(layout.walk_nodes.size(), {start}, [&](std::uint32_t n, const auto& go) {
        for (const std::uint32_t w : at[n]) {
            const Walkway& way = layout.walkways[w];
            // Nobody crosses a road for nothing.
            go(way.a == n ? way.b : way.a, way.length + (way.kind == Walkway::Kind::Crossing ? 20 * kMetre : 0), false);
        }
    });
    for (std::uint32_t goal = 0; goal < layout.junctions.size(); ++goal) {
        const std::uint32_t end = layout.walk_gates[goal];
        if (goal == junction || !roads.nodes[goal].gate.on || end == kNone || f.cost[end] > 1e29f) {
            continue;
        }
        WalkRoute r;
        r.from = layout.junctions[junction].node;
        r.to = layout.junctions[goal].node;
        std::vector<std::uint32_t> chain;
        for (std::uint32_t n = end; n != kNone; n = f.before[n]) {
            chain.push_back(n);
        }
        std::reverse(chain.begin(), chain.end());
        for (std::size_t i = 0; i + 1 < chain.size(); ++i) {
            const Walkway* way = nullptr;
            for (const std::uint32_t w : at[chain[i]]) {
                const Walkway& c = layout.walkways[w];
                if ((c.a == chain[i] ? c.b : c.a) == chain[i + 1] && (!way || c.length < way->length)) {
                    way = &c;
                }
            }
            if (!way) {
                continue;
            }
            const auto put = [&](Vec3 p) {
                if (r.points.empty() || distance(flat(r.points.back()), flat(p)) > 1) {
                    r.points.push_back(p);
                }
            };
            if (way->a == chain[i]) {
                std::for_each(way->points.begin(), way->points.end(), put);
            } else {
                std::for_each(way->points.rbegin(), way->points.rend(), put);
            }
        }
        if (r.points.size() >= 2) {
            out.push_back(std::move(r));
        }
    }
    return out;
}

} // namespace oe::roads

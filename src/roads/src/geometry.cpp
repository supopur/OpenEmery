#include "oe/roads/geometry.hpp"

#include <algorithm>
#include <cstdint>
#include <numeric>

namespace oe::roads {

Vec2 Curve::at(float t) const {
    const float u = 1 - t;
    return p0 * (u * u * u) + p1 * (3 * u * u * t) + p2 * (3 * u * t * t) + p3 * (t * t * t);
}

Vec2 Curve::tangent(float t) const {
    const float u = 1 - t;
    const Vec2 d = (p1 - p0) * (3 * u * u) + (p2 - p1) * (6 * u * t) + (p3 - p2) * (3 * t * t);
    if (roads::length(d) > 1e-3f) {
        return unit(d);
    }
    // A handle of no length: a little further in the curve has a direction.
    const float in = t < 0.5f ? t + 0.01f : t - 0.01f;
    const Vec2 chord = t < 0.5f ? at(in) - at(t) : at(t) - at(in);
    return roads::length(chord) > 1e-4f ? unit(chord) : unit(p3 - p0);
}

std::pair<Curve, Curve> Curve::split(float t) const {
    const Vec2 a = mix(p0, p1, t), b = mix(p1, p2, t), c = mix(p2, p3, t);
    const Vec2 d = mix(a, b, t), e = mix(b, c, t), m = mix(d, e, t);
    return {{p0, a, d, m}, {m, e, c, p3}};
}

Line::Line(std::vector<Vec2> points) {
    points_.reserve(points.size());
    for (const Vec2 p : points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y)) {
            continue;
        }
        if (points_.empty()) {
            points_.push_back(p);
            at_.push_back(0);
        } else if (const float d = distance(points_.back(), p); d > 0.05f) {
            points_.push_back(p);
            at_.push_back(at_.back() + d);
        }
    }
    if (points_.size() > 1) {
        start_ = unit(points_[1] - points_[0]);
        end_ = unit(points_.back() - points_[points_.size() - 2]);
    }
}

Line Line::of(const Curve& curve) {
    std::vector<Vec2> out{curve.p0};
    const auto refine = [&](auto&& self, const Curve& c, int depth) -> void {
        const Vec2 chord = c.p3 - c.p0;
        const float l = roads::length(chord);
        const float off = l > 0.01f
                              ? std::max(std::abs(cross(chord, c.p1 - c.p0)), std::abs(cross(chord, c.p2 - c.p0))) / l
                              : std::max(distance(c.p0, c.p1), distance(c.p0, c.p2));
        // Also by how much it turns: what drives along it turns by that much at once.
        const bool even = l < 10 || dot(c.tangent(0), c.tangent(1)) > 0.9985f; // 3 degrees
        const bool straight = off < 0.5f && even && dot(c.p1 - c.p0, chord) >= -0.01f && dot(c.p3 - c.p2, chord) >= -0.01f;
        if (depth >= 9 || straight) {
            out.push_back(c.p3);
            return;
        }
        const auto [a, b] = c.split(0.5f);
        self(self, a, depth + 1);
        self(self, b, depth + 1);
    };
    refine(refine, curve, 0);
    Line line(std::move(out));
    if (!line.empty()) {
        line.start_ = curve.tangent(0);
        line.end_ = curve.tangent(1);
    }
    return line;
}

std::size_t Line::index(float s) const {
    if (points_.size() < 2) {
        return 0;
    }
    const auto after = std::upper_bound(at_.begin(), at_.end(), s);
    const auto i = static_cast<std::size_t>(std::max<std::ptrdiff_t>(1, after - at_.begin())) - 1;
    return std::min(i, points_.size() - 2);
}

Vec2 Line::point(float s) const {
    if (points_.empty()) {
        return {};
    }
    if (points_.size() == 1) {
        return points_[0];
    }
    const std::size_t i = index(s);
    const float l = at_[i + 1] - at_[i];
    return mix(points_[i], points_[i + 1], std::clamp((s - at_[i]) / l, 0.0f, 1.0f));
}

Vec2 Line::direction(float s) const {
    if (points_.size() < 2) {
        return {1, 0};
    }
    // Turning evenly between the middles of the parts, so that what stands across the line does not jump.
    const std::size_t i = index(s);
    const Vec2 here = unit(points_[i + 1] - points_[i]);
    const float l = at_[i + 1] - at_[i], t = std::clamp((s - at_[i]) / l, 0.0f, 1.0f);
    if (t < 0.5f && i == 0) {
        return unit(mix(start_, here, t * 2));
    }
    if (t >= 0.5f && i + 2 == points_.size()) {
        return unit(mix(here, end_, t * 2 - 1));
    }
    if (t < 0.5f) {
        const Vec2 before = unit(points_[i] - points_[i - 1]);
        if (dot(before, here) > 0.7f) {
            return unit(mix(unit(before + here), here, t * 2));
        }
    } else {
        const Vec2 after = unit(points_[i + 2] - points_[i + 1]);
        if (dot(after, here) > 0.7f) {
            return unit(mix(here, unit(after + here), t * 2 - 1));
        }
    }
    return here;
}

Line Line::part(float s0, float s1, float offset) const {
    return tapered(s0, s1, offset, offset);
}

Line Line::tapered(float s0, float s1, float from, float to) const {
    s0 = std::clamp(s0, 0.0f, length());
    s1 = std::clamp(s1, s0, length());
    if (points_.size() < 2) {
        return {};
    }
    std::vector<Vec2> out;
    const auto put = [&](float s) {
        const float t = s1 > s0 ? (s - s0) / (s1 - s0) : 0;
        out.push_back(beside(s, from + (to - from) * t));
    };
    put(s0);
    for (std::size_t i = index(s0) + 1; i + 1 < points_.size() && at_[i] < s1; ++i) {
        if (at_[i] <= s0) {
            continue;
        }
        const Vec2 in = unit(points_[i] - points_[i - 1]), on = unit(points_[i + 1] - points_[i]);
        const float t = (at_[i] - s0) / std::max(1e-3f, s1 - s0), offset = from + (to - from) * t;
        const Vec2 n = right_of(unit(in + on));
        out.push_back(points_[i] + n * (offset / std::max(0.5f, dot(n, right_of(in)))));
    }
    put(s1);
    // On the inside of a bend tighter than the offset the line would run backwards.
    std::vector<Vec2> clean{out.front()};
    for (std::size_t i = 1; i < out.size(); ++i) {
        const float s = s0 + (s1 - s0) * static_cast<float>(i) / static_cast<float>(out.size() - 1);
        const Vec2 way = i + 1 == out.size() ? direction(s1) : direction(s);
        if (i + 1 < out.size() && dot(out[i] - clean.back(), way) < 0 && dot(out[i + 1] - clean.back(), way) < 0) {
            continue;
        }
        clean.push_back(out[i]);
    }
    return Line(std::move(clean));
}

Line Line::reversed() const {
    Line line(std::vector<Vec2>(points_.rbegin(), points_.rend()));
    line.start_ = end_ * -1.0f;
    line.end_ = start_ * -1.0f;
    return line;
}

Line::Nearest Line::nearest(Vec2 p) const {
    Nearest best;
    for (std::size_t i = 0; i + 1 < points_.size(); ++i) {
        const Vec2 a = points_[i], d = points_[i + 1] - a;
        const float l2 = dot(d, d);
        const float t = l2 > 0 ? std::clamp(dot(p - a, d) / l2, 0.0f, 1.0f) : 0;
        const Vec2 q = a + d * t;
        if (const float far = distance(p, q); far < best.distance) {
            best = {at_[i] + t * (at_[i + 1] - at_[i]), far, cross(p - a, d) >= 0 ? far : -far};
        }
    }
    return best;
}

std::vector<Crossing> crossings(const Line& a, const Line& b) {
    std::vector<Crossing> out;
    const auto &p = a.points(), &q = b.points();
    for (std::size_t i = 0; i + 1 < p.size(); ++i) {
        const Vec2 r = p[i + 1] - p[i];
        for (std::size_t j = 0; j + 1 < q.size(); ++j) {
            const Vec2 s = q[j + 1] - q[j];
            const float den = cross(r, s);
            if (std::abs(den) < 1e-6f) {
                continue;
            }
            const float t = cross(q[j] - p[i], s) / den, u = cross(q[j] - p[i], r) / den;
            if (t < 0 || t > 1 || u < 0 || u > 1) {
                continue;
            }
            const Crossing c{a.at(i) + t * roads::length(r), b.at(j) + u * roads::length(s), p[i] + r * t};
            if (out.empty() || distance(out.back().point, c.point) > 1) { // not twice at a corner
                out.push_back(c);
            }
        }
    }
    return out;
}

float clearance(const Line& a, const Line& b, float step) {
    float best = 1e30f;
    if (a.empty() || b.empty()) {
        return best;
    }
    if (!crossings(a, b).empty()) {
        return 0;
    }
    const int n = std::clamp(static_cast<int>(a.length() / step), 1, 256);
    for (int i = 0; i <= n; ++i) {
        best = std::min(best, b.nearest(a.point(a.length() * static_cast<float>(i) / static_cast<float>(n))).distance);
    }
    return best;
}

bool meet(Vec2 a, Vec2 da, Vec2 b, Vec2 db, float& along_a, float& along_b) {
    const float den = cross(da, db);
    if (std::abs(den) < 1e-4f) {
        return false;
    }
    along_a = cross(b - a, db) / den;
    along_b = cross(b - a, da) / den;
    return true;
}

std::vector<std::uint32_t> triangulate(std::span<const Vec2> outline) {
    std::vector<std::uint32_t> out, left;
    const std::size_t n = outline.size();
    if (n < 3) {
        return out;
    }
    float area = 0;
    for (std::size_t i = 0; i < n; ++i) {
        area += cross(outline[i], outline[(i + 1) % n]);
    }
    left.resize(n);
    std::iota(left.begin(), left.end(), 0u);
    if (area < 0) {
        std::reverse(left.begin(), left.end());
    }
    const auto inside = [](Vec2 p, Vec2 a, Vec2 b, Vec2 c) {
        return cross(b - a, p - a) > 1e-4f && cross(c - b, p - b) > 1e-4f && cross(a - c, p - c) > 1e-4f;
    };
    while (left.size() > 3) {
        // The best shaped ear, so that a rounded corner does not end as a fan of needles.
        std::size_t best = left.size();
        float best_score = -1;
        for (std::size_t i = 0; i < left.size(); ++i) {
            const Vec2 a = outline[left[(i + left.size() - 1) % left.size()]], b = outline[left[i]],
                       c = outline[left[(i + 1) % left.size()]];
            const float twice = cross(b - a, c - b);
            if (twice < 0) {
                continue;
            }
            const float longest = std::max({distance(a, b), distance(b, c), distance(c, a), 1e-3f});
            const float score = twice / (longest * longest);
            if (score <= best_score) {
                continue;
            }
            bool ear = true;
            for (const std::uint32_t k : left) {
                const Vec2 p = outline[k];
                if (p != a && p != b && p != c && inside(p, a, b, c)) {
                    ear = false;
                    break;
                }
            }
            if (ear) {
                best = i;
                best_score = score;
            }
        }
        if (best == left.size()) {
            break; // it crosses itself: what is left stays open
        }
        out.insert(out.end(), {left[(best + left.size() - 1) % left.size()], left[best], left[(best + 1) % left.size()]});
        left.erase(left.begin() + static_cast<std::ptrdiff_t>(best));
    }
    if (left.size() == 3) {
        out.insert(out.end(), {left[0], left[1], left[2]});
    }
    return out;
}

} // namespace oe::roads

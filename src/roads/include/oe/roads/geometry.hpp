#pragma once
// Lines and curves on the ground, for roads. World units; offsets are positive to the right of the way
// a line runs.

#include "oe/core/math.hpp"

#include <cmath>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace oe::roads {

inline Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
inline float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
inline float cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
inline float length(Vec2 a) { return std::hypot(a.x, a.y); }
inline float distance(Vec2 a, Vec2 b) { return length(b - a); }
inline Vec2 unit(Vec2 a) {
    const float l = length(a);
    return l > 1e-6f ? a * (1 / l) : Vec2{1, 0};
}
inline Vec2 right_of(Vec2 direction) { return {direction.y, -direction.x}; }
inline Vec2 mix(Vec2 a, Vec2 b, float t) { return a + (b - a) * t; }
inline Vec2 flat(Vec3 p) { return {p.x, p.y}; }

struct Curve {
    Vec2 p0, p1, p2, p3;

    Vec2 at(float t) const;
    Vec2 tangent(float t) const; // a unit vector, also at ends without a handle
    std::pair<Curve, Curve> split(float t) const;
    Curve reversed() const { return {p3, p2, p1, p0}; }
};

// A polyline that knows its lengths.
class Line {
  public:
    Line() = default;
    explicit Line(std::vector<Vec2> points);
    static Line of(const Curve& curve); // within 3 cm of the curve

    const std::vector<Vec2>& points() const { return points_; }
    float length() const { return at_.empty() ? 0 : at_.back(); }
    bool empty() const { return points_.size() < 2; }
    Vec2 point(float s) const;
    Vec2 direction(float s) const;
    Vec2 beside(float s, float offset) const { return point(s) + right_of(direction(s)) * offset; }
    // The part from s0 to s1 (s0 < s1), moved sideways. Corners are mitred, tight ones cut.
    Line part(float s0, float s1, float offset = 0) const;
    // The same line with an offset that goes from `from` to `to`.
    Line tapered(float s0, float s1, float from, float to) const;
    Line reversed() const;
    struct Nearest {
        float s = 0, distance = 1e30f, side = 0; // side: positive to the right
    };
    Nearest nearest(Vec2 p) const;
    // Where the line is at the length s: the part's index and how far in it.
    std::size_t index(float s) const;
    float at(std::size_t i) const { return at_[i]; }

  private:
    std::vector<Vec2> points_;
    std::vector<float> at_;
    // The ways at both ends, exact: the first and last part of a curve's polyline are a few degrees off,
    // which would open a wedge between two surfaces that meet there.
    Vec2 start_{1, 0}, end_{1, 0};
};

struct Crossing {
    float s = 0, u = 0; // lengths along the two lines
    Vec2 point;
};
std::vector<Crossing> crossings(const Line& a, const Line& b);
// The smallest distance between two lines, from samples `step` apart.
float clearance(const Line& a, const Line& b, float step);

// Where the lines through a (along da) and b (along db) meet, as the ways along each.
bool meet(Vec2 a, Vec2 da, Vec2 b, Vec2 db, float& along_a, float& along_b);
// Triangles (indices into `outline`) of a simple polygon, either way round.
std::vector<std::uint32_t> triangulate(std::span<const Vec2> outline);

using Ground = std::function<float(float x, float y)>;

} // namespace oe::roads

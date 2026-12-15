// The map's virtual objects as areas objects can touch (legacy
// GameObject::IsCollidingWithVirtualObject; docs/sim.md, "Virtual objects").
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace oe::sim {

namespace {

bool same_name(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               const auto fold = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
               return fold(x) == fold(y);
           });
}

bool inside(std::span<const Vec3> poly, float x, float y) {
    bool in = false;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const Vec3 a = poly[i], b = poly[j];
        if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x) {
            in = !in;
        }
    }
    return in;
}

float side(Vec3 a, Vec3 b, Vec3 p) { return (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x); }

bool cross(Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    return side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0;
}

float distance_sq(Vec3 p, Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy;
    const float t = len > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len, 0.0f, 1.0f) : 0.0f;
    const float ex = a.x + t * dx - p.x, ey = a.y + t * dy - p.y;
    return ex * ex + ey * ey;
}

// A rectangle on the ground against a polygon.
bool touches(std::span<const Vec3> poly, const std::array<Vec3, 4>& box) {
    for (const Vec3& p : box) {
        if (inside(poly, p.x, p.y)) {
            return true;
        }
    }
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if (inside(box, poly[i].x, poly[i].y)) {
            return true;
        }
        for (std::size_t k = 0, l = box.size() - 1; k < box.size(); l = k++) {
            if (cross(poly[j], poly[i], box[l], box[k])) {
                return true;
            }
        }
    }
    return false;
}

// A circle on the ground against a polygon.
bool touches(std::span<const Vec3> poly, Vec3 centre, float radius) {
    if (inside(poly, centre.x, centre.y)) {
        return true;
    }
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        if (distance_sq(centre, poly[j], poly[i]) <= radius * radius) {
            return true;
        }
    }
    return false;
}

} // namespace

bool Simulation::has_virtual_object(std::string_view name) const {
    return std::any_of(virtual_areas_.begin(), virtual_areas_.end(),
                       [&](const VirtualArea& a) { return same_name(a.name, name); });
}

bool Simulation::colliding_with_virtual_object(ObjectId id, std::string_view name) const {
    const std::uint32_t s = world_.slot(id);
    if (s == World::kNoSlot || (world_.flags(s) & kHidden) != 0) {
        return false;
    }
    const Vec3 at = world_.position(s);
    const Mover* m = world_.mover(id);
    std::array<Vec3, 4> box{};
    const bool rect = m && m->params.length > 0 && m->params.width > 0;
    if (rect) {
        const float fx = std::cos(m->heading) * m->params.length * 0.5f;
        const float fy = std::sin(m->heading) * m->params.length * 0.5f;
        const float rx = std::sin(m->heading) * m->params.width * 0.5f;
        const float ry = -std::cos(m->heading) * m->params.width * 0.5f;
        box = {Vec3{at.x + fx + rx, at.y + fy + ry, at.z}, Vec3{at.x + fx - rx, at.y + fy - ry, at.z},
               Vec3{at.x - fx - rx, at.y - fy - ry, at.z}, Vec3{at.x - fx + rx, at.y - fy + ry, at.z}};
    }
    for (const VirtualArea& a : virtual_areas_) {
        if (same_name(a.name, name) &&
            (rect ? touches(a.polygon, box) : touches(a.polygon, at, world_.radius_xy(s)))) {
            return true;
        }
    }
    return false;
}

} // namespace oe::sim

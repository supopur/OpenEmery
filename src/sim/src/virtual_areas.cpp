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

std::uint64_t name_hash(std::string_view name) { // FNV-1a over what same_name compares
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (char c : name) {
        h = (h ^ static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c)) * 0x100000001b3ull;
    }
    return h;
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

std::string_view Simulation::spawn_point_name(std::size_t index) const {
    return index < spawn_points_.size() ? std::string_view(spawn_points_[index].name) : std::string_view{};
}

Vec3 Simulation::spawn_point_position(std::size_t index) const {
    return index < spawn_points_.size() ? spawn_points_[index].position : Vec3{};
}

bool Simulation::has_virtual_object(std::string_view name) const {
    const auto [first, last] = virtual_area_names_.equal_range(name_hash(name));
    return std::any_of(first, last,
                       [&](const auto& entry) { return is_virtual_object_named(entry.second, name); });
}

std::string_view Simulation::virtual_object_name(std::size_t index) const {
    return index < virtual_areas_.size() ? std::string_view(virtual_areas_[index].name) : std::string_view{};
}

Vec3 Simulation::virtual_object_position(std::size_t index) const {
    if (index >= virtual_areas_.size()) {
        return {};
    }
    const std::vector<Vec3>& poly = virtual_areas_[index].polygon;
    // Area-weighted centre, around the first point to keep the products small.
    if (poly.empty()) return {};
    const Vec3 o = poly.front();
    double area = 0, x = 0, y = 0, z = 0;
    for (std::size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const double ax = poly[j].x - o.x, ay = poly[j].y - o.y, bx = poly[i].x - o.x, by = poly[i].y - o.y;
        const double cross = ax * by - bx * ay;
        area += cross;
        x += (ax + bx) * cross;
        y += (ay + by) * cross;
        z += poly[i].z;
    }
    const float height = static_cast<float>(z / static_cast<double>(poly.size()));
    if (std::abs(area) < 1) { // a line or a point: the mean of the corners
        Vec3 sum;
        for (const Vec3& p : poly) {
            sum = sum + (p - o);
        }
        const Vec3 mean = o + sum * (1.0f / static_cast<float>(poly.size()));
        return {mean.x, mean.y, height};
    }
    return {o.x + static_cast<float>(x / (3 * area)), o.y + static_cast<float>(y / (3 * area)), height};
}

float Simulation::virtual_object_radius(std::size_t index) const {
    if (!virtual_object_alive(index)) return 0.0f;
    const std::vector<Vec3>& poly = virtual_areas_[index].polygon;
    if (poly.empty()) return 0.0f;
    const Vec3 centre = virtual_object_position(index);
    float max_sq = 0.0f;
    for (const Vec3& p : poly) {
        const float dx = p.x - centre.x, dy = p.y - centre.y, dz = p.z - centre.z;
        max_sq = std::max(max_sq, dx * dx + dy * dy + dz * dz);
    }
    return std::sqrt(max_sq);
}

float Simulation::virtual_object_radius_xy(std::size_t index) const {
    if (!virtual_object_alive(index)) return 0.0f;
    const std::vector<Vec3>& poly = virtual_areas_[index].polygon;
    if (poly.empty()) return 0.0f;
    const Vec3 centre = virtual_object_position(index);
    float max_sq = 0.0f;
    for (const Vec3& p : poly) {
        const float dx = p.x - centre.x, dy = p.y - centre.y;
        max_sq = std::max(max_sq, dx * dx + dy * dy);
    }
    return std::sqrt(max_sq);
}

bool Simulation::colliding_with_virtual_object(ObjectId id, std::string_view name) const {
    const std::uint32_t s = world_.slot(id);
    if (s == World::kNoSlot || (world_.flags(s) & kHidden) != 0) {
        return false;
    }
    const auto [first, last] = virtual_area_names_.equal_range(name_hash(name));
    return std::any_of(first, last, [&](const auto& entry) {
        return is_virtual_object_named(entry.second, name) && touches_area(s, entry.second);
    });
}

void Simulation::add_virtual_area(std::string name, std::vector<Vec3> polygon, std::string terrain) {
    VirtualArea area{std::move(name), std::move(polygon), std::move(terrain)};
    if (!area.polygon.empty()) {
        area.low = area.high = area.polygon.front();
        for (const Vec3& p : area.polygon) {
            area.low = {std::min(area.low.x, p.x), std::min(area.low.y, p.y), 0};
            area.high = {std::max(area.high.x, p.x), std::max(area.high.y, p.y), 0};
        }
    }
    virtual_area_names_.emplace(name_hash(area.name), static_cast<std::uint32_t>(virtual_areas_.size()));
    virtual_areas_.push_back(std::move(area));
}

bool Simulation::is_virtual_object_named(std::size_t index, std::string_view name) const {
    return virtual_object_alive(index) && same_name(virtual_areas_[index].name, name);
}

bool Simulation::virtual_object_alive(std::size_t index) const {
    return index < virtual_areas_.size() && !virtual_areas_[index].removed;
}

std::string_view Simulation::virtual_object_terrain(std::size_t index) const {
    return index < virtual_areas_.size() ? std::string_view(virtual_areas_[index].terrain) : std::string_view{};
}

bool Simulation::spawn_point_alive(std::size_t index) const {
    return index < spawn_points_.size() && !spawn_points_[index].removed;
}

void Simulation::remove_virtual_area(std::uint32_t index) {
    VirtualArea& area = virtual_areas_[index];
    const auto [first, last] = virtual_area_names_.equal_range(name_hash(area.name));
    for (auto it = first; it != last; ++it) {
        if (it->second == index) {
            virtual_area_names_.erase(it);
            break;
        }
    }
    area = {};
    area.made = area.removed = true;
}

bool Simulation::touches_area(std::uint32_t slot, std::size_t index) const {
    const VirtualArea& area = virtual_areas_[index];
    const Vec3 at = world_.position(slot);
    float reach = world_.radius_xy(slot);
    if (const Mover* m = world_.mover(world_.id(slot)); m && m->params.length > 0 && m->params.width > 0) {
        reach = (m->params.length + m->params.width) * 0.5f; // no corner of its box is farther
    }
    if (at.x + reach < area.low.x || at.x - reach > area.high.x || at.y + reach < area.low.y ||
        at.y - reach > area.high.y) {
        return false;
    }
    return touches_polygon(slot, area.polygon);
}

bool Simulation::is_in_virtual_object(std::size_t index, Vec3 point) const {
    return index < virtual_areas_.size() && point_in_area(virtual_areas_[index].polygon, point);
}

bool Simulation::point_in_area(const std::vector<Vec3>& polygon, Vec3 point) {
    return polygon.size() >= 3 && inside(polygon, point.x, point.y);
}

bool Simulation::overlaps_trigger(std::uint32_t slot, const MapTrigger& trigger) const {
    if (trigger.bounds && trigger.bounds->max.z > trigger.bounds->min.z) {
        const float z = world_.position(slot).z;
        const float radius = world_.radius(slot);
        if (z + radius <= trigger.bounds->min.z || z - radius >= trigger.bounds->max.z) return false;
    }
    // An actor must put a corner inside or cross an edge. A box surrounding
    // the whole trigger and a box that merely rests on its edge both miss.
    const auto& polygon = trigger.polygon;
    if (polygon.size() < 3) return false;
    const Vec3 at = world_.position(slot);
    float x = world_.radius_xy(slot), y = x;
    if (const Mover* m = world_.mover(world_.id(slot)); m && m->params.length > 0 && m->params.width > 0) {
        const float c = std::abs(std::cos(m->heading)), s = std::abs(std::sin(m->heading));
        x = (c * m->params.length + s * m->params.width) * 0.5f;
        y = (s * m->params.length + c * m->params.width) * 0.5f;
    }
    const std::array<Vec3, 4> box{{{at.x - x, at.y - y, 0}, {at.x + x, at.y - y, 0},
                                   {at.x + x, at.y + y, 0}, {at.x - x, at.y + y, 0}}};
    for (std::size_t k = 0, l = box.size() - 1; k < box.size(); l = k++) {
        const Vec3 point = box[k];
        bool boundary = false;
        for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
            if (cross(polygon[j], polygon[i], box[l], point)) return true;
            if (distance_sq(point, polygon[j], polygon[i]) == 0) boundary = true;
        }
        if (!boundary && inside(polygon, point.x, point.y)) return true;
    }
    return false;
}

bool Simulation::touches_polygon(std::uint32_t slot, const std::vector<Vec3>& polygon) const {
    if (polygon.size() < 3) {
        return false;
    }
    const Vec3 at = world_.position(slot);
    const Mover* m = world_.mover(world_.id(slot));
    if (m && m->params.length > 0 && m->params.width > 0) {
        const float fx = std::cos(m->heading) * m->params.length * 0.5f;
        const float fy = std::sin(m->heading) * m->params.length * 0.5f;
        const float rx = std::sin(m->heading) * m->params.width * 0.5f;
        const float ry = -std::cos(m->heading) * m->params.width * 0.5f;
        const std::array<Vec3, 4> box{
            Vec3{at.x + fx + rx, at.y + fy + ry, at.z}, Vec3{at.x + fx - rx, at.y + fy - ry, at.z},
            Vec3{at.x - fx - rx, at.y - fy - ry, at.z}, Vec3{at.x - fx + rx, at.y - fy + ry, at.z}};
        return touches(polygon, box);
    }
    return touches(polygon, at, world_.radius_xy(slot));
}

} // namespace oe::sim

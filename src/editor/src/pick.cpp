#include "oe/editor/pick.hpp"

#include "oe/editor/landscape.hpp"
#include "oe/render/math.hpp"
#include "oe/render/terrain.hpp"

#include <algorithm>
#include <cmath>

namespace oe::editor {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;
using render::cross;
using render::dot;
using render::transform_direction;
using render::transform_point;

constexpr float kNear = 1.0f; // lines are cut there; nearer than this nothing is seen

// The inverse of an affine matrix (rotation, scale and translation); none if it is flat.
std::optional<Mat4> inverse_affine(const Mat4& a) {
    const auto& m = a.m;
    const float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                      m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                      m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!std::isfinite(det) || std::abs(det) < 1e-20f) {
        return std::nullopt;
    }
    Mat4 out;
    auto& r = out.m;
    r[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) / det;
    r[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det;
    r[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    r[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) / det;
    r[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det;
    r[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    r[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) / det;
    r[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det;
    r[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    for (int i = 0; i < 3; ++i) {
        r[i][3] = -(r[i][0] * m[0][3] + r[i][1] * m[1][3] + r[i][2] * m[2][3]);
    }
    return out;
}

Aabb world_box(const Aabb& local, const Mat4& world) {
    Aabb out{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < 8; ++i) {
        const Vec3 p =
            transform_point(world, {(i & 1) ? local.max.x : local.min.x, (i & 2) ? local.max.y : local.min.y,
                                    (i & 4) ? local.max.z : local.min.z});
        out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y), std::min(out.min.z, p.z)};
        out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y), std::max(out.max.z, p.z)};
    }
    return out;
}

// Where the ray enters the box, if it does before `limit`. Flat boxes count.
std::optional<float> ray_box(Vec3 o, Vec3 d, const Aabb& box, float limit) {
    float enter = 0, leave = limit;
    const float origin[3] = {o.x, o.y, o.z}, dir[3] = {d.x, d.y, d.z};
    const float low[3] = {box.min.x - 0.01f, box.min.y - 0.01f, box.min.z - 0.01f};
    const float high[3] = {box.max.x + 0.01f, box.max.y + 0.01f, box.max.z + 0.01f};
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dir[i]) < 1e-12f) {
            if (origin[i] < low[i] || origin[i] > high[i]) {
                return std::nullopt;
            }
            continue;
        }
        float a = (low[i] - origin[i]) / dir[i], b = (high[i] - origin[i]) / dir[i];
        if (a > b) {
            std::swap(a, b);
        }
        enter = std::max(enter, a);
        leave = std::min(leave, b);
    }
    return enter <= leave ? std::optional<float>(enter) : std::nullopt;
}

// Möller and Trumbore, both sides of the triangle. In double: map coordinates are large.
std::optional<float> ray_triangle(Vec3 o, Vec3 d, Vec3 a, Vec3 b, Vec3 c) {
    const double e1x = static_cast<double>(b.x) - a.x, e1y = static_cast<double>(b.y) - a.y,
                 e1z = static_cast<double>(b.z) - a.z;
    const double e2x = static_cast<double>(c.x) - a.x, e2y = static_cast<double>(c.y) - a.y,
                 e2z = static_cast<double>(c.z) - a.z;
    const double px = d.y * e2z - d.z * e2y, py = d.z * e2x - d.x * e2z, pz = d.x * e2y - d.y * e2x;
    const double det = e1x * px + e1y * py + e1z * pz;
    if (std::abs(det) < 1e-12) {
        return std::nullopt;
    }
    const double tx = static_cast<double>(o.x) - a.x, ty = static_cast<double>(o.y) - a.y,
                 tz = static_cast<double>(o.z) - a.z;
    const double u = (tx * px + ty * py + tz * pz) / det;
    const double qx = ty * e1z - tz * e1y, qy = tz * e1x - tx * e1z, qz = tx * e1y - ty * e1x;
    const double v = (d.x * qx + d.y * qy + d.z * qz) / det;
    const double t = (e2x * qx + e2y * qy + e2z * qz) / det;
    constexpr double kEdge = 1e-5;
    if (u < -kEdge || v < -kEdge || u + v > 1 + kEdge || t <= 0) {
        return std::nullopt;
    }
    return static_cast<float>(t);
}

Vec3 to_camera(const PickView& view, Vec3 world) {
    return transform_point(view.view, world);
}

Vec2 to_screen(const PickView& view, Vec3 camera) { // camera.z < 0: in front
    const float x = camera.x * view.projection.m[0][0] / -camera.z;
    const float y = camera.y * view.projection.m[1][1] / -camera.z;
    return {(x + 1) / 2 * view.size.x, (1 - y) / 2 * view.size.y};
}

float distance_to(Vec2 p, Vec2 a, Vec2 b) {
    const float x = b.x - a.x, y = b.y - a.y;
    const float length = x * x + y * y;
    const float t = length > 0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / length, 0.0f, 1.0f) : 0;
    const float dx = a.x + x * t - p.x, dy = a.y + y * t - p.y;
    return std::sqrt(dx * dx + dy * dy);
}

bool inside(Vec2 p, const std::vector<std::pair<Vec2, Vec2>>& edges) {
    bool in = false;
    for (const auto& [a, b] : edges) {
        if ((a.y > p.y) != (b.y > p.y) && p.x < a.x + (p.y - a.y) / (b.y - a.y) * (b.x - a.x)) {
            in = !in;
        }
    }
    return in;
}

void add_once(std::vector<PickShapes::Hit>& hits, const PickShapes::Hit& hit) {
    if (std::none_of(hits.begin(), hits.end(), [&](const auto& h) { return h.id == hit.id; })) {
        hits.push_back(hit);
    }
}

} // namespace

Ray view_ray(const PickView& view, Vec2 at) {
    const float x = (at.x / std::max(1.0f, view.size.x) * 2 - 1) / view.projection.m[0][0];
    const float y = (1 - at.y / std::max(1.0f, view.size.y) * 2) / view.projection.m[1][1];
    const Mat4 camera = render::inverse_rigid(view.view);
    return {transform_point(camera, {0, 0, 0}), render::normalize(transform_direction(camera, {x, y, -1}))};
}

std::optional<Vec2> project(const PickView& view, Vec3 world) {
    const Vec3 p = to_camera(view, world);
    if (-p.z <= kNear) {
        return std::nullopt;
    }
    return to_screen(view, p);
}

void screen_segments(const PickView& view, const std::vector<Vec3>& points, bool closed,
                     std::vector<std::pair<Vec2, Vec2>>& out) {
    out.clear();
    const std::size_t n = points.size();
    if (n == 1) {
        const Vec3 p = to_camera(view, points[0]);
        if (-p.z > kNear) {
            out.emplace_back(to_screen(view, p), to_screen(view, p));
        }
        return;
    }
    for (std::size_t i = 0; n > 1 && i < (closed ? n : n - 1); ++i) {
        Vec3 a = to_camera(view, points[i]), b = to_camera(view, points[(i + 1) % n]);
        if (-a.z <= kNear && -b.z <= kNear) {
            continue;
        }
        if (-a.z <= kNear || -b.z <= kNear) {
            const float t = (-kNear - a.z) / (b.z - a.z);
            const Vec3 cut{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, -kNear};
            (-a.z <= kNear ? a : b) = cut;
        }
        out.emplace_back(to_screen(view, a), to_screen(view, b));
    }
}

void PickShapes::add_mesh(ElementId id, const render::RenderMesh& mesh, const Mat4& world) {
    if (mesh.indices.size() < 3) {
        return;
    }
    if (const auto local = inverse_affine(world)) {
        insert({id, &mesh, world, *local, world_box(mesh.bounds, world)});
    }
}

void PickShapes::add_box(ElementId id, const Aabb& box) {
    insert({id, nullptr, {}, {}, box});
}

void PickShapes::insert(Placed placed) {
    std::uint32_t at;
    if (free_.empty()) {
        at = static_cast<std::uint32_t>(placed_.size());
        placed_.push_back(placed);
    } else {
        at = free_.back();
        free_.pop_back();
        placed_[at] = placed;
    }
    by_id_.emplace(placed.id.value, at);
}

void PickShapes::reserve(std::size_t count) {
    placed_.reserve(count);
    by_id_.reserve(count);
}

void PickShapes::remove(ElementId id) {
    const auto [begin, end] = by_id_.equal_range(id.value);
    for (auto at = begin; at != end; ++at) {
        placed_[at->second].gone = true;
        placed_[at->second].mesh = nullptr;
        free_.push_back(at->second);
    }
    by_id_.erase(id.value);
}

void PickShapes::remove_lines(ElementId id) {
    std::erase_if(lines_, [&](const Line& l) { return l.id == id; });
}

void PickShapes::add_line(ElementId id, std::vector<Vec3> points, bool closed) {
    if (!points.empty()) {
        lines_.push_back({id, std::move(points), closed, false});
    }
}

void PickShapes::add_area(ElementId id, std::vector<Vec3> points) {
    if (points.size() > 2) {
        lines_.push_back({id, std::move(points), true, true});
    }
}

void PickShapes::clear() {
    placed_.clear();
    by_id_.clear();
    free_.clear();
    lines_.clear();
}

bool PickShapes::has(ElementId id) const {
    return by_id_.contains(id.value) ||
           std::any_of(lines_.begin(), lines_.end(), [&](const auto& l) { return l.id == id; });
}

std::vector<PickShapes::Hit> PickShapes::pick_ray(const Ray& ray, const std::function<bool(ElementId)>& shown,
                                                  bool meshes_only) const {
    std::vector<Hit> found;
    for (const Placed& s : placed_) {
        if (s.gone || (meshes_only && !s.mesh) || (shown && !shown(s.id))) {
            continue;
        }
        const auto enter = ray_box(ray.origin, ray.direction, s.box, 1e30f);
        if (!enter) {
            continue;
        }
        if (!s.mesh) {
            found.push_back({s.id, *enter});
            continue;
        }
        // In the mesh's own space; the ray's parameter stays the distance in the world.
        const Vec3 o = transform_point(s.local, ray.origin);
        const Vec3 d = transform_direction(s.local, ray.direction);
        float best = 1e30f;
        const auto& mesh = *s.mesh;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const std::uint32_t a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
            if (a >= mesh.vertices.size() || b >= mesh.vertices.size() || c >= mesh.vertices.size()) {
                continue;
            }
            const auto t = ray_triangle(o, d, mesh.vertices[a].position, mesh.vertices[b].position,
                                        mesh.vertices[c].position);
            if (t && *t < best) {
                best = *t;
            }
        }
        if (best < 1e30f) {
            found.push_back({s.id, best});
        }
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const Hit& a, const Hit& b) { return a.distance < b.distance; });
    std::vector<Hit> out;
    for (const Hit& hit : found) {
        add_once(out, hit); // an element of several parts
    }
    return out;
}

std::optional<Vec3> ray_terrain(const model::Heightfield& terrain, const Ray& ray) {
    if (terrain.spacing <= 0) {
        return std::nullopt;
    }
    // Only the part of the ray over the map.
    float from = 0, reach = 1e7f;
    const auto clip = [&](float origin, float direction, float low, std::uint32_t samples) {
        const float high = low + static_cast<float>(samples) * terrain.spacing;
        if (std::abs(direction) < 1e-6f) {
            return;
        }
        const float a = (low - origin) / direction, b = (high - origin) / direction;
        from = std::max(from, std::min(a, b) - terrain.spacing);
        reach = std::min(reach, std::max(a, b) + terrain.spacing);
    };
    clip(ray.origin.x, ray.direction.x, terrain.origin.x, terrain.width);
    clip(ray.origin.y, ray.direction.y, terrain.origin.y, terrain.height);
    if (ray.direction.z < -1e-3f) { // no ground is lower or higher than a map can hold
        reach = std::min(reach, (ray.origin.z - kMinHeight + 64) / -ray.direction.z);
        from = std::max(from, (ray.origin.z - kMaxHeight - 64) / -ray.direction.z);
    } else if (ray.direction.z > 1e-3f) {
        reach = std::min(reach, (kMaxHeight + 64 - ray.origin.z) / ray.direction.z);
    }
    if (!(reach > from) || reach - from > 1e6f) {
        reach = std::min(reach, from + 1e6f);
    }
    const auto above = [&](float t) -> std::optional<float> {
        const Vec3 p = ray.origin + ray.direction * t;
        const auto ground = render::terrain_height(terrain, p.x, p.y);
        return ground ? std::optional<float>(p.z - *ground) : std::nullopt;
    };
    const float step = terrain.spacing / 2;
    std::optional<float> last = above(from);
    for (float t = from + step; t <= reach + step; t += step) {
        const std::optional<float> now = above(t);
        if (now && *now <= 0 && last && *last > 0) {
            float low = t - step, high = t;
            for (int i = 0; i < 16; ++i) {
                const float middle = (low + high) / 2;
                (above(middle).value_or(1) > 0 ? low : high) = middle;
            }
            return ray.origin + ray.direction * high;
        }
        last = now;
    }
    return std::nullopt;
}

std::vector<PickShapes::Hit> PickShapes::pick(const PickView& view, Vec2 at, float reach,
                                              const std::function<bool(ElementId)>& shown) const {
    std::vector<Hit> near_lines, areas;
    std::vector<std::pair<Vec2, Vec2>> segments;
    for (const Line& line : lines_) {
        if (shown && !shown(line.id)) {
            continue;
        }
        screen_segments(view, line.points, line.closed, segments);
        float best = 1e30f;
        for (const auto& [a, b] : segments) {
            best = std::min(best, distance_to(at, a, b));
        }
        if (best <= reach) {
            near_lines.push_back({line.id, best});
        } else if (line.area && inside(at, segments)) {
            areas.push_back({line.id, best});
        }
    }
    const auto nearer = [](const Hit& a, const Hit& b) { return a.distance < b.distance; };
    std::stable_sort(near_lines.begin(), near_lines.end(), nearer);
    std::stable_sort(areas.begin(), areas.end(), nearer);
    std::vector<Hit> out;
    for (const Hit& hit : near_lines) {
        add_once(out, hit);
    }
    for (const Hit& hit : pick_ray(view_ray(view, at), shown)) {
        add_once(out, hit);
    }
    for (const Hit& hit : areas) {
        add_once(out, hit);
    }
    return out;
}

std::optional<PickShapes::Target> PickShapes::target(ElementId id) const {
    std::optional<Target> best;
    float best_area = -1;
    const auto [begin, end] = by_id_.equal_range(id.value);
    for (auto entry = begin; entry != end; ++entry) {
        const Placed& s = placed_[entry->second];
        if (!s.mesh) {
            return Target{{(s.box.min.x + s.box.max.x) / 2, (s.box.min.y + s.box.max.y) / 2,
                           (s.box.min.z + s.box.max.z) / 2},
                          {0, 0, 1}};
        }
        const auto& mesh = *s.mesh;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const std::uint32_t ia = mesh.indices[i], ib = mesh.indices[i + 1], ic = mesh.indices[i + 2];
            if (ia >= mesh.vertices.size() || ib >= mesh.vertices.size() || ic >= mesh.vertices.size()) {
                continue;
            }
            const Vec3 a = transform_point(s.world, mesh.vertices[ia].position);
            const Vec3 b = transform_point(s.world, mesh.vertices[ib].position);
            const Vec3 c = transform_point(s.world, mesh.vertices[ic].position);
            const Vec3 n = cross(b - a, c - a);
            const float area = dot(n, n);
            if (area > best_area) {
                best_area = area;
                best = Target{(a + b + c) * (1.0f / 3), area > 0 ? render::normalize(n) : Vec3{0, 0, 1}};
            }
        }
    }
    if (best) {
        return best;
    }
    for (const Line& line : lines_) {
        if (line.id == id) {
            return Target{line.points[0], {0, 0, 1}, true};
        }
    }
    return std::nullopt;
}

} // namespace oe::editor

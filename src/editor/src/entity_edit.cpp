#include "oe/editor/entity_edit.hpp"

#include "oe/editor/map_document.hpp"
#include "oe/editor/transform.hpp"
#include "oe/render/terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

namespace oe::editor {
namespace {

using model::MapEntity;
using model::MapEntityKind;
using K = MapEntityKind;

constexpr float kUnit = kUnitsPerMetre;

const EntityKindInfo kKinds[] = {
    {K::Trigger, "Trigger", "Triggers", EntityShape::Polygon, "F3",
     "A polygon with a height that scripts react to when objects, vehicles or persons enter it.", 3},
    {K::VirtualObject, "Virtual object", "Virtual objects", EntityShape::Polygon, "F5",
     "A polygon with a height and a terrain type (deep water, shallow water, blocked...) that decides "
     "which units may enter it and how fast.",
     3},
    {K::Liquid, "Liquid", "Liquids", EntityShape::Polygon, "F4", "A body of water: a polygon with a water material.",
     3},
    {K::Sound, "Ambient sound", "Ambient sounds", EntityShape::Polygon, "Shift+F5",
     "A polygon whose sound plays in the background while the camera is over it.", 3},
    {K::DetailPolygon, "Detail polygon", "Detail polygons", EntityShape::Polygon, "Shift+F4",
     "A texture laid over the terrain inside an outline (paths, mud, markings).", 3},
    {K::StoppingPoint, "Stopping point", "Stopping points", EntityShape::Polygon, "Shift+F8",
     "Where buses, taxis and cars halt; people who use them get in and out here.", 3},
    {K::Path, "Path", "Paths", EntityShape::Line, "F7", "A route for civilians and civilian cars.", 2},
    {K::Street, "Street", "Streets", EntityShape::Line, "Shift+F7",
     "A road for the route finder of the emergency vehicles (car streets or water streets).", 2},
    {K::SpawnPoint, "Spawn point", "Spawn points", EntityShape::Point, "F9",
     "Puts people or vehicles on a path at fixed intervals.", 1},
    {K::WaitingPoint, "Waiting point", "Waiting points", EntityShape::Point, "Shift+F3",
     "Where walkers on a path stop for a while; also a landing stage for boats.", 1},
    {K::FireObject, "Burning object", "Burning objects", EntityShape::Point, "F6",
     "A fire source placed freely on the map, with a radius it radiates and burns in.", 1},
    {K::Decal, "Decal", "Decals", EntityShape::Point, "",
     "A texture laid flat on the terrain (street marks, manhole covers).", 1},
    {K::Volume, "Bridge point", "Bridge points", EntityShape::Point, "",
     "Where the bridge-laying vehicle may lay a bridge (likely what the map's volume records are).", 1},
};

const std::vector<Vec3> kNoPoints;

float get_f(const MapEntity& e, const char* key, float fallback) {
    const auto v = e.extra.get_float(key);
    return v ? *v : fallback;
}

void put_f(MapEntity& e, const char* key, float v) {
    e.extra.set(key, v);
}

std::int32_t get_i(const MapEntity& e, const char* key, std::int32_t fallback) {
    const auto v = e.extra.get_int(key);
    return v ? *v : fallback;
}

void put_i(MapEntity& e, const char* key, std::int32_t v) {
    e.extra.set(key, v);
}

Vec3 middle(const std::vector<Vec3>& points) {
    Vec3 sum{};
    for (const Vec3& p : points) {
        sum = {sum.x + p.x, sum.y + p.y, sum.z + p.z};
    }
    const float n = static_cast<float>(std::max<std::size_t>(1, points.size()));
    return {sum.x / n, sum.y / n, sum.z / n};
}

// --- Geometry ---------------------------------------------------------------------------------

float cross2(Vec3 o, Vec3 a, Vec3 b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

float signed_area(const std::vector<Vec3>& p) {
    double sum = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const Vec3 &a = p[i], &b = p[(i + 1) % p.size()];
        sum += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
    }
    return static_cast<float>(sum / 2);
}

bool in_triangle(Vec3 p, Vec3 a, Vec3 b, Vec3 c) {
    const float d1 = cross2(p, a, b), d2 = cross2(p, b, c), d3 = cross2(p, c, a);
    const bool negative = d1 < 0 || d2 < 0 || d3 < 0, positive = d1 > 0 || d2 > 0 || d3 > 0;
    return !(negative && positive);
}

// Ear clipping: indexes of triangles, counter-clockwise. A degenerate outline still gives something.
std::vector<std::array<std::uint32_t, 3>> triangulate(const std::vector<Vec3>& p) {
    std::vector<std::array<std::uint32_t, 3>> out;
    if (p.size() < 3) {
        return out;
    }
    std::vector<std::uint32_t> ring(p.size());
    for (std::uint32_t i = 0; i < ring.size(); ++i) {
        ring[i] = i;
    }
    if (signed_area(p) < 0) {
        std::reverse(ring.begin(), ring.end());
    }
    while (ring.size() > 3) {
        bool clipped = false;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const std::uint32_t a = ring[(i + ring.size() - 1) % ring.size()], b = ring[i],
                                c = ring[(i + 1) % ring.size()];
            if (cross2(p[a], p[b], p[c]) <= 0) {
                continue; // a reflex corner or a straight one
            }
            bool empty = true;
            for (const std::uint32_t o : ring) {
                if (o != a && o != b && o != c && in_triangle(p[o], p[a], p[b], p[c])) {
                    empty = false;
                    break;
                }
            }
            if (empty) {
                out.push_back({a, b, c});
                ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
                clipped = true;
                break;
            }
        }
        if (!clipped) { // crossed or degenerate: cut the first corner so that it ends
            out.push_back({ring[ring.size() - 1], ring[0], ring[1]});
            ring.erase(ring.begin());
        }
    }
    out.push_back({ring[0], ring[1], ring[2]});
    return out;
}

bool segments_cross(Vec3 a, Vec3 b, Vec3 c, Vec3 d) {
    const float d1 = cross2(a, b, c), d2 = cross2(a, b, d), d3 = cross2(c, d, a), d4 = cross2(c, d, b);
    return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0)) && d1 != 0 && d2 != 0 && d3 != 0 && d4 != 0;
}

} // namespace

// --- Kinds -----------------------------------------------------------------------------------

std::span<const EntityKindInfo> entity_kinds() {
    return kKinds;
}

const EntityKindInfo* entity_info(MapEntityKind kind) {
    for (const EntityKindInfo& k : kKinds) {
        if (k.kind == kind) {
            return &k;
        }
    }
    return nullptr;
}

const EntityKindInfo* entity_info(MapLayer layer) {
    switch (layer) {
    case MapLayer::Streets: return entity_info(K::Street);
    case MapLayer::Paths: return entity_info(K::Path);
    case MapLayer::Triggers: return entity_info(K::Trigger);
    case MapLayer::VirtualObjects: return entity_info(K::VirtualObject);
    case MapLayer::SpawnPoints: return entity_info(K::SpawnPoint);
    case MapLayer::WaitingPoints: return entity_info(K::WaitingPoint);
    case MapLayer::StoppingPoints: return entity_info(K::StoppingPoint);
    case MapLayer::FireObjects: return entity_info(K::FireObject);
    case MapLayer::Sounds: return entity_info(K::Sound);
    case MapLayer::Liquids: return entity_info(K::Liquid);
    case MapLayer::Volumes: return entity_info(K::Volume);
    case MapLayer::DetailPolygons: return entity_info(K::DetailPolygon);
    case MapLayer::Decals: return entity_info(K::Decal);
    default: return nullptr;
    }
}

bool has_area(MapEntityKind kind) {
    switch (kind) {
    case K::Liquid:
    case K::VirtualObject:
    case K::Trigger:
    case K::DetailPolygon:
    case K::Sound:
    case K::StoppingPoint:
        return true;
    default:
        return false;
    }
}

std::vector<Vec3>& entity_points(MapEntity& e) {
    if (has_area(e.kind)) {
        if (!e.area) {
            e.area.emplace();
        }
        return e.area->points;
    }
    return e.points;
}

const std::vector<Vec3>& entity_points(const MapEntity& e) {
    if (has_area(e.kind)) {
        return e.area ? e.area->points : kNoPoints;
    }
    return e.points;
}

Vec3 entity_place(const MapEntity& e) {
    if (e.waiting) {
        return e.waiting->centre;
    }
    const std::vector<Vec3>& p = entity_points(e);
    const auto* info = entity_info(e.kind);
    if (info && info->shape == EntityShape::Point) {
        return p.empty() ? Vec3{} : p[0];
    }
    return middle(p);
}

void set_entity_place(MapEntity& e, Vec3 at) {
    const auto* info = entity_info(e.kind);
    if (info && info->shape == EntityShape::Point) {
        e.points.assign(1, at);
        if (e.waiting) {
            e.waiting->centre = at;
        }
        return;
    }
    const Vec3 from = middle(entity_points(e));
    for (Vec3& p : entity_points(e)) {
        p = {p.x + at.x - from.x, p.y + at.y - from.y, p.z + at.z - from.z};
    }
}

void translate_entity(MapEntity& e, Vec3 by) {
    for (Vec3& p : entity_points(e)) {
        p = {p.x + by.x, p.y + by.y, p.z + by.z};
    }
    if (e.waiting) {
        e.waiting->centre = {e.waiting->centre.x + by.x, e.waiting->centre.y + by.y, e.waiting->centre.z + by.z};
    }
}

// --- Points ----------------------------------------------------------------------------------

float ground_z(const model::Heightfield& terrain, float x, float y, float fallback) {
    if (terrain.width < 2 || terrain.height < 2) {
        return fallback;
    }
    const auto h = render::terrain_height(terrain, x, y);
    return h ? *h : fallback;
}

void snap_to_terrain(std::vector<Vec3>& points, const model::Heightfield& terrain, float above) {
    for (Vec3& p : points) {
        p.z = ground_z(terrain, p.x, p.y, p.z - above) + above;
    }
}

Aabb box_of(const std::vector<Vec3>& points) {
    if (points.empty()) {
        return {};
    }
    Aabb b{points[0], points[0]};
    for (const Vec3& p : points) {
        b.min = {std::min(b.min.x, p.x), std::min(b.min.y, p.y), std::min(b.min.z, p.z)};
        b.max = {std::max(b.max.x, p.x), std::max(b.max.y, p.y), std::max(b.max.z, p.z)};
    }
    return b;
}

bool insert_point(MapEntity& e, std::size_t index, Vec3 at) {
    std::vector<Vec3>& p = entity_points(e);
    if (index > p.size()) {
        return false;
    }
    p.insert(p.begin() + static_cast<std::ptrdiff_t>(index), at);
    if (e.kind == K::Street) { // a width for every point: the new one has its neighbour's
        const float w = e.widths.empty() ? 100.0f : e.widths[std::min(index > 0 ? index - 1 : 0, e.widths.size() - 1)];
        e.widths.resize(p.size() - 1, w); // the count before this point
        e.widths.insert(e.widths.begin() + static_cast<std::ptrdiff_t>(index), w);
    }
    return true;
}

std::optional<EdgeHit> nearest_edge(const std::vector<Vec3>& points, bool closed, Vec3 at) {
    if (points.size() < 2) {
        return std::nullopt;
    }
    std::optional<EdgeHit> best;
    const std::size_t edges = closed ? points.size() : points.size() - 1;
    for (std::size_t i = 0; i < edges; ++i) {
        const Vec3 &a = points[i], &b = points[(i + 1) % points.size()];
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float len2 = dx * dx + dy * dy;
        float t = len2 > 0 ? ((at.x - a.x) * dx + (at.y - a.y) * dy) / len2 : 0;
        t = std::clamp(t, 0.0f, 1.0f);
        const Vec3 q{a.x + dx * t, a.y + dy * t, a.z + (b.z - a.z) * t};
        const float d = std::hypot(at.x - q.x, at.y - q.y);
        if (!best || d < best->distance) {
            best = EdgeHit{i, q, d};
        }
    }
    return best;
}

std::size_t remove_points(MapEntity& e, std::vector<std::size_t> indexes) {
    std::vector<Vec3>& p = entity_points(e);
    std::sort(indexes.begin(), indexes.end());
    indexes.erase(std::unique(indexes.begin(), indexes.end()), indexes.end());
    const auto* info = entity_info(e.kind);
    const std::size_t least = info ? info->min_points : 1;
    std::size_t removed = 0;
    for (auto it = indexes.rbegin(); it != indexes.rend(); ++it) {
        if (*it >= p.size() || p.size() <= least) {
            continue;
        }
        p.erase(p.begin() + static_cast<std::ptrdiff_t>(*it));
        if (e.kind == K::Street && *it < e.widths.size() && e.widths.size() > 1) {
            e.widths.erase(e.widths.begin() + static_cast<std::ptrdiff_t>(*it));
        }
        ++removed;
    }
    return removed;
}

void move_points(MapEntity& e, std::span<const std::size_t> indexes, Vec3 by) {
    std::vector<Vec3>& p = entity_points(e);
    for (const std::size_t i : indexes) {
        if (i < p.size()) {
            p[i] = {p[i].x + by.x, p[i].y + by.y, p[i].z + by.z};
        }
    }
}

void reverse_points(MapEntity& e) {
    std::vector<Vec3>& p = entity_points(e);
    std::reverse(p.begin(), p.end());
    if (e.kind == K::Street && e.widths.size() == p.size()) {
        std::reverse(e.widths.begin(), e.widths.end());
    }
}

bool self_intersects(const std::vector<Vec3>& c) {
    const std::size_t n = c.size();
    if (n < 4) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 2; j < n; ++j) {
            if (i == 0 && j == n - 1) {
                continue; // next to each other round the ring
            }
            if (segments_cross(c[i], c[(i + 1) % n], c[j], c[(j + 1) % n])) {
                return true;
            }
        }
    }
    return false;
}

bool inside_polygon(const std::vector<Vec3>& c, float x, float y) {
    bool inside = false;
    for (std::size_t i = 0, j = c.size() - 1; i < c.size(); j = i++) {
        if ((c[i].y > y) != (c[j].y > y) &&
            x < (c[j].x - c[i].x) * (y - c[i].y) / (c[j].y - c[i].y) + c[i].x) {
            inside = !inside;
        }
    }
    return inside;
}

model::Mesh polygon_surface(const std::vector<Vec3>& corners, const model::Heightfield& terrain, float cell,
                            float repeat) {
    model::Mesh mesh;
    mesh.materials.emplace_back();
    if (corners.size() < 3) {
        return mesh;
    }
    const float limit = std::max(cell, 1.0f);
    struct Tri {
        Vec3 a, b, c;
        int depth = 0;
    };
    std::vector<Tri> work;
    for (const auto& t : triangulate(corners)) {
        work.push_back({corners[t[0]], corners[t[1]], corners[t[2]], 0});
    }
    const auto mid = [&](Vec3 a, Vec3 b) { return Vec3{(a.x + b.x) / 2, (a.y + b.y) / 2, (a.z + b.z) / 2}; };
    const auto longest = [](const Tri& t) {
        return std::max({std::hypot(t.b.x - t.a.x, t.b.y - t.a.y), std::hypot(t.c.x - t.b.x, t.c.y - t.b.y),
                         std::hypot(t.a.x - t.c.x, t.a.y - t.c.y)});
    };
    const float scale = repeat / (10 * kUnit); // the texture repeats `repeat` times over 10 m
    const auto vertex = [&](Vec3 p) {
        p.z = ground_z(terrain, p.x, p.y, p.z);
        mesh.vertices.push_back({p, {0, 0, 1}, {p.x * scale, p.y * scale}});
        mesh.vertex_colors.push_back(0xFFFFFFFFu);
    };
    while (!work.empty()) {
        const Tri t = work.back();
        work.pop_back();
        if (t.depth < 6 && longest(t) > limit) {
            const Vec3 ab = mid(t.a, t.b), bc = mid(t.b, t.c), ca = mid(t.c, t.a);
            work.push_back({t.a, ab, ca, t.depth + 1});
            work.push_back({ab, t.b, bc, t.depth + 1});
            work.push_back({ca, bc, t.c, t.depth + 1});
            work.push_back({ab, bc, ca, t.depth + 1});
            continue;
        }
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        vertex(t.a);
        vertex(t.b);
        vertex(t.c);
        mesh.triangles.push_back({{base, base + 1, base + 2}, 0});
    }
    std::vector<Vec3> all;
    all.reserve(mesh.vertices.size());
    for (const auto& v : mesh.vertices) {
        all.push_back(v.position);
    }
    mesh.bounds = box_of(all);
    mesh.sphere_center = {(mesh.bounds.min.x + mesh.bounds.max.x) / 2, (mesh.bounds.min.y + mesh.bounds.max.y) / 2,
                          (mesh.bounds.min.z + mesh.bounds.max.z) / 2};
    mesh.sphere_radius = std::hypot(mesh.bounds.max.x - mesh.sphere_center.x, mesh.bounds.max.y - mesh.sphere_center.y,
                                    mesh.bounds.max.z - mesh.sphere_center.z);
    return mesh;
}

// --- New and finished elements -----------------------------------------------------------------

MapEntity new_entity(MapEntityKind kind, std::vector<Vec3> points, std::uint32_t map_id,
                     const model::Heightfield& terrain) {
    (void)terrain;
    MapEntity e;
    e.kind = kind;
    e.id = map_id;
    const EntityKindInfo* info = entity_info(kind);
    e.name = std::string(info ? info->name : "Element") + " " + std::to_string(map_id);
    if (info && info->shape == EntityShape::Point && points.size() > 1) {
        points.resize(1);
    }
    entity_points(e) = std::move(points);
    switch (kind) {
    case K::Trigger:
        put_f(e, "height", 5 * kUnit);
        put_i(e, "flags", 0x30); // what most maps have; the meaning is not known
        break;
    case K::VirtualObject:
        put_f(e, "height", 5 * kUnit);
        break;
    default:
        break;
    }
    finish_entity(e, terrain);
    return e;
}

void finish_entity(MapEntity& e, const model::Heightfield& terrain) {
    (void)terrain;
    if (has_area(e.kind) && e.area) {
        const std::vector<Vec3>& corners = e.area->points;
        Aabb box = box_of(corners);
        if (e.kind == K::Trigger || e.kind == K::VirtualObject) {
            box.max.z += get_f(e, "height", 0);
        }
        e.area->bounds = box;
        e.bounds = box;
    }
}

std::string entity_problem(const MapEntity& e) {
    const EntityKindInfo* info = entity_info(e.kind);
    const std::vector<Vec3>& p = entity_points(e);
    if (info && p.size() < info->min_points) {
        return std::string("needs at least ") + std::to_string(info->min_points) + " points";
    }
    for (const Vec3& v : p) {
        if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) {
            return "a point is not a number";
        }
    }
    if (info && info->shape == EntityShape::Polygon && self_intersects(p)) {
        return "the outline crosses itself";
    }
    if (e.kind == K::VirtualObject && e.reference.empty()) {
        return "no terrain type, so it does nothing";
    }
    return {};
}

// --- Fields ----------------------------------------------------------------------------------

namespace {

EntityField text_field(const char* id, const char* label, const char* tip,
                       std::function<std::string(const MapEntity&)> get,
                       std::function<void(MapEntity&, const std::string&)> set) {
    EntityField f{id, label, tip, FieldType::Text};
    f.text = std::move(get);
    f.set_text = std::move(set);
    return f;
}

EntityField number_field(const char* id, const char* label, const char* tip, FieldType type, double min,
                         double max, std::function<double(const MapEntity&)> get,
                         std::function<void(MapEntity&, double)> set) {
    EntityField f{id, label, tip, type};
    f.min = min;
    f.max = max;
    f.number = std::move(get);
    f.set_number = std::move(set);
    return f;
}

EntityField name_field() {
    return text_field(
        "name", "Name", "What scripts and the outliner call it.", [](const MapEntity& e) { return e.name; },
        [](MapEntity& e, const std::string& v) { e.name = v; });
}

EntityField reference_field(const char* id, const char* label, const char* tip) {
    return text_field(
        id, label, tip, [](const MapEntity& e) { return e.reference; },
        [](MapEntity& e, const std::string& v) { e.reference = v; });
}

// A height in the file's units, shown in metres.
EntityField height_field() {
    return number_field(
        "height", "Height", "How high it reaches above its lowest corner, in metres.", FieldType::Number, 0, 500,
        [](const MapEntity& e) { return static_cast<double>(get_f(e, "height", 0)) / kUnit; },
        [](MapEntity& e, double v) { put_f(e, "height", static_cast<float>(v * kUnit)); });
}

std::vector<EntityField> make_fields(MapEntityKind kind) {
    std::vector<EntityField> out;
    out.push_back(name_field());
    switch (kind) {
    case K::Trigger:
        out.push_back(reference_field("target", "Target", "Only what has this name sets it off; empty for any."));
        out.push_back(height_field());
        out.push_back(number_field(
            "flags", "Flags", "Which kinds of things set it off (a bit set). Its bits are not decoded yet: maps have 48 or 12.",
            FieldType::Count, 0, 65535, [](const MapEntity& e) { return static_cast<double>(get_i(e, "flags", 0)); },
            [](MapEntity& e, double v) { put_i(e, "flags", static_cast<std::int32_t>(v)); }));
        break;
    case K::VirtualObject:
        out.push_back(reference_field("terrain", "Terrain type",
                                      "The terrain type from Specs/terrain.xml (Deep Water, Shallow Water...): decides "
                                      "which units may enter and how fast."));
        out.push_back(height_field());
        break;
    default:
        break;
    }
    return out;
}

} // namespace

const std::vector<EntityField>& entity_fields(MapEntityKind kind) {
    static const std::array<std::vector<EntityField>, 13> all = [] {
        std::array<std::vector<EntityField>, 13> a;
        for (std::size_t i = 0; i < a.size(); ++i) {
            a[i] = make_fields(static_cast<MapEntityKind>(i));
        }
        return a;
    }();
    return all[static_cast<std::size_t>(kind)];
}

const EntityField* find_field(MapEntityKind kind, std::string_view id) {
    for (const EntityField& f : entity_fields(kind)) {
        if (id == f.id) {
            return &f;
        }
    }
    return nullptr;
}

bool set_field(MapEntity& e, const EntityField& field, const std::string& value) {
    if (field.type == FieldType::Text) {
        if (field.set_text) {
            field.set_text(e, value);
        }
        return true;
    }
    std::istringstream in(value);
    in.imbue(std::locale::classic());
    double v = 0;
    if (!(in >> v) || !std::isfinite(v)) {
        return false;
    }
    std::string rest;
    if (in >> rest) {
        return false;
    }
    v = std::clamp(v, field.min, field.max);
    if (field.type == FieldType::Count || field.type == FieldType::Choice) {
        v = std::round(v);
    }
    if (field.set_number) {
        field.set_number(e, v);
    }
    return true;
}

} // namespace oe::editor

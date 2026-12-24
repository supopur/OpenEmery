#include "oe/editor/entity_edit.hpp"

#include "oe/core/bytes.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/editor/transform.hpp"
#include "oe/render/terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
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
    {K::Volume, "Bridge point", "Bridge points", EntityShape::Line, "",
     "Where the bridge-laying vehicle may lay a bridge: click one bank, then the other.", 2, 2},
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

// A number kept as a float or a whole number.
double get_num(const MapEntity& e, const char* key) {
    if (const auto f = e.extra.get_float(key)) {
        return static_cast<double>(*f);
    }
    return static_cast<double>(get_i(e, key, 0));
}

Vec3 middle(const std::vector<Vec3>& points) {
    Vec3 sum{};
    for (const Vec3& p : points) {
        sum = {sum.x + p.x, sum.y + p.y, sum.z + p.z};
    }
    const float n = static_cast<float>(std::max<std::size_t>(1, points.size()));
    return {sum.x / n, sum.y / n, sum.z / n};
}


// --- The bytes of a waiting point and a bridge point ---------------------------------------------

constexpr std::size_t kWaitingBytes = 77; // docs/formats/e4m.md, "WaitingPoints"
constexpr std::size_t kVolumeBytes = 118;

Bytes decode_hex(const std::string& hex) {
    Bytes out;
    const auto nibble = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nibble(hex[i]), lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return {};
        }
        out.push_back(static_cast<std::uint8_t>(hi * 16 + lo));
    }
    return out;
}

std::string encode_hex(const Bytes& bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    for (const std::uint8_t b : bytes) {
        s += kDigits[b >> 4];
        s += kDigits[b & 15];
    }
    return s;
}

void put_f32(Bytes& b, std::size_t at, float v) {
    std::memcpy(b.data() + at, &v, 4);
}

void put_u32(Bytes& b, std::size_t at, std::uint32_t v) {
    std::memcpy(b.data() + at, &v, 4);
}

void put_box(Bytes& b, Vec3 min, Vec3 max) {
    const float f[6] = {min.x, min.y, min.z, max.x, max.y, max.z};
    for (std::size_t i = 0; i < 6; ++i) {
        put_f32(b, i * 4, f[i]);
    }
}

// Keeps the 77 bytes of a waiting point in step with its typed view. A record that has them is
// patched where the typed fields live; a new one is made whole.
void write_waiting_bytes(MapEntity& e) {
    const model::MapWaitingPoint& w = *e.waiting;
    Bytes b = decode_hex(e.extra.get_string("data").value_or(""));
    const bool fresh = b.size() != kWaitingBytes;
    if (fresh) {
        b.assign(kWaitingBytes, 0);
        put_box(b, {w.centre.x - w.radius, w.centre.y - w.radius, w.centre.z},
                {w.centre.x + w.radius, w.centre.y + w.radius, w.centre.z + 100});
        put_u32(b, 24, 0x104);
    }
    put_f32(b, 28, w.direction.x);
    put_f32(b, 32, w.direction.y);
    put_f32(b, 36, w.direction.z);
    put_f32(b, 40, w.centre.x);
    put_f32(b, 44, w.centre.y);
    put_f32(b, 48, w.centre.z);
    put_f32(b, 52, w.radius);
    b[57] = w.type;
    e.extra.set("data", encode_hex(b));
}

// Sets floats of a record kept as hex in the extra values (made `size` bytes of zeros if absent or
// of another size, then `init` fills a new one).
void patch_floats(MapEntity& e, const char* key, std::size_t size, std::initializer_list<std::pair<std::size_t, float>> values,
                  const std::function<void(Bytes&)>& init = nullptr) {
    Bytes b = decode_hex(e.extra.get_string(key).value_or(""));
    if (b.size() != size) {
        b.assign(size, 0);
        if (init) {
            init(b);
        }
    }
    for (const auto& [at, v] : values) {
        put_f32(b, at, v);
    }
    e.extra.set(key, encode_hex(b));
}

float float_of(const MapEntity& e, const char* key, std::size_t at, float fallback) {
    const Bytes b = decode_hex(e.extra.get_string(key).value_or(""));
    if (b.size() < at + 4) {
        return fallback;
    }
    float v;
    std::memcpy(&v, b.data() + at, 4);
    return std::isfinite(v) ? v : fallback;
}

float get_float_at(const Bytes& b, std::size_t at) {
    float v;
    std::memcpy(&v, b.data() + at, 4);
    return std::isfinite(v) ? v : 0.0f;
}

// Where the known fields of a bridge point's 118 bytes are (docs/formats/e4m.md): half extents (along
// the bridge, across it, up), the centre, the rotation row by row (its first column runs along the
// bridge) and the world box. The 24 bytes before and the 10 after are kept as they are.
constexpr std::size_t kVolumeHalfExtents = 24, kVolumeCentre = 36, kVolumeRotation = 48, kVolumeBox = 84;
constexpr float kVolumeHalfWidth = 82, kVolumeHalfHeight = 100; // what the original's records hold
constexpr float kNewBridgeLength = 8 * kUnit;                   // of a bridge point placed with one click

// Makes `points` the two banks (level, as the record holds one height) and writes them into the
// bytes; `widths` is half the deck's width, as the map reader gives it. A record that already says
// so is left alone, with its tilt and box.
Aabb write_volume_bytes(MapEntity& e) {
    std::vector<Vec3>& p = e.points;
    if (p.size() > 2) {
        p = {p.front(), p.back()};
    }
    if (p.size() == 1) {
        const Vec3 at = p[0];
        p = {{at.x - kNewBridgeLength / 2, at.y, at.z}, {at.x + kNewBridgeLength / 2, at.y, at.z}};
    }
    const float z = (p[0].z + p[1].z) / 2;
    p[0].z = p[1].z = z;
    const Vec3 centre{(p[0].x + p[1].x) / 2, (p[0].y + p[1].y) / 2, z};
    const float dx = p[1].x - p[0].x, dy = p[1].y - p[0].y;
    const float length = std::hypot(dx, dy);
    const float half = length / 2;
    const float c = length > 0 ? dx / length : 1, s = length > 0 ? dy / length : 0;

    Bytes b = decode_hex(e.extra.get_string("data").value_or(""));
    if (b.size() != kVolumeBytes) {
        b.assign(kVolumeBytes, 0);
    }
    const auto at = [&b](std::size_t offset) { return get_float_at(b, offset); };
    constexpr float kSame = 0.01f;
    const bool unchanged =
        std::abs(at(kVolumeHalfExtents) - half) < kSame && std::abs(at(kVolumeCentre) - centre.x) < kSame &&
        std::abs(at(kVolumeCentre + 4) - centre.y) < kSame && std::abs(at(kVolumeCentre + 8) - z) < kSame &&
        std::abs(at(kVolumeRotation) - c) < 1e-4f && std::abs(at(kVolumeRotation + 12) - s) < 1e-4f;
    if (!unchanged) {
        const float width = at(kVolumeHalfExtents + 4) > 0 ? at(kVolumeHalfExtents + 4)
                            : !e.widths.empty() && e.widths.front() > 0 ? e.widths.front()
                                                                        : kVolumeHalfWidth;
        const float height = at(kVolumeHalfExtents + 8) > 0 ? at(kVolumeHalfExtents + 8) : kVolumeHalfHeight;
        put_f32(b, kVolumeHalfExtents, half);
        put_f32(b, kVolumeHalfExtents + 4, width);
        put_f32(b, kVolumeHalfExtents + 8, height);
        put_f32(b, kVolumeCentre, centre.x);
        put_f32(b, kVolumeCentre + 4, centre.y);
        put_f32(b, kVolumeCentre + 8, centre.z);
        const float rotation[9] = {c, -s, 0, s, c, 0, 0, 0, 1};
        for (std::size_t i = 0; i < 9; ++i) {
            put_f32(b, kVolumeRotation + i * 4, rotation[i]);
        }
        const float x = std::abs(c) * half + std::abs(s) * width;
        const float y = std::abs(s) * half + std::abs(c) * width;
        const float box[6] = {centre.x - x, centre.y - y, centre.z - height,
                              centre.x + x, centre.y + y, centre.z + height};
        for (std::size_t i = 0; i < 6; ++i) {
            put_f32(b, kVolumeBox + i * 4, box[i]);
        }
        e.extra.set("data", encode_hex(b));
    }
    e.widths = {at(kVolumeHalfExtents + 4)};
    return {{at(kVolumeBox), at(kVolumeBox + 4), at(kVolumeBox + 8)},
            {at(kVolumeBox + 12), at(kVolumeBox + 16), at(kVolumeBox + 20)}};
}

// "path.e4p=2; other.e4p": what a spawn point makes, with weights (1 if none is given).
std::string spawns_text(const std::vector<model::MapSpawnChoice>& spawns) {
    std::string out;
    for (const model::MapSpawnChoice& c : spawns) {
        if (!out.empty()) {
            out += "; ";
        }
        std::ostringstream weight;
        weight.imbue(std::locale::classic());
        weight << c.weight;
        out += c.prototype + "=" + weight.str();
    }
    return out;
}

std::vector<model::MapSpawnChoice> parse_spawns(const std::string& text) {
    std::vector<model::MapSpawnChoice> out;
    const auto trim = [](std::string s) {
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        while (!s.empty() && space(s.back())) {
            s.pop_back();
        }
        std::size_t at = 0;
        while (at < s.size() && space(s[at])) {
            ++at;
        }
        return s.substr(at);
    };
    for (std::size_t start = 0; start <= text.size();) {
        const std::size_t end = std::min(text.find_first_of(";\n", start), text.size());
        const std::string item = trim(text.substr(start, end - start));
        start = end + 1;
        if (item.empty()) {
            continue;
        }
        model::MapSpawnChoice c;
        const std::size_t eq = item.rfind('=');
        c.weight = 1;
        c.prototype = item;
        if (eq != std::string::npos) {
            std::istringstream in(item.substr(eq + 1));
            in.imbue(std::locale::classic());
            float w = 0;
            if (in >> w && std::isfinite(w) && w >= 0) {
                c.weight = w;
                c.prototype = trim(item.substr(0, eq));
            }
        }
        out.push_back(std::move(c));
    }
    return out;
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
    const auto* info = entity_info(e.kind);
    if (index > p.size() || (info && info->max_points != 0 && p.size() >= info->max_points)) {
        return false;
    }
    p.insert(p.begin() + static_cast<std::ptrdiff_t>(index), at);
    if (e.kind == K::Path && !e.widths.empty()) {
        // Split the old leg, including the closing leg when inserting at a loop's start.
        const auto source = index == 0 && e.path_mode == 2 ? e.widths.size() - 1
                            : index == 0 ? 0 : std::min(index - 1, e.widths.size() - 1);
        const float width = e.widths[source];
        const auto at_width = static_cast<std::ptrdiff_t>(std::min(index, e.widths.size()));
        e.widths.insert(e.widths.begin() + at_width, width);
    }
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
        if (e.kind == K::Path && !e.widths.empty()) {
            const auto leg = std::min(*it, e.widths.size() - 1);
            e.widths.erase(e.widths.begin() + static_cast<std::ptrdiff_t>(leg));
        }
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
    if (e.kind == K::Path && !e.widths.empty()) {
        // The last-to-first leg is still the closing leg.
        std::reverse(e.widths.begin(), e.widths.end() - (e.path_mode == 2 ? 1 : 0));
    }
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

static void fit_bounds(model::Mesh& mesh) {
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
    const float scale = repeat / 2048;
    const auto vertex = [&](Vec3 p) {
        p.z = ground_z(terrain, p.x, p.y, p.z);
        mesh.vertices.push_back({p, {0, 0, 1}, {p.x * scale, p.y * scale}});
        const auto edge = nearest_edge(corners, true, p);
        mesh.vertex_colors.push_back(edge && edge->distance < 0.5f ? 0x00FFFFFFu : 0xFFFFFFFFu);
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
    fit_bounds(mesh);
    return mesh;
}

// --- Decals and detail polygons -----------------------------------------------------------------

namespace {

constexpr float kDegreesPerRadian = 57.29577951f;

float decal_angle(const MapEntity& e) { // radians, in the first float of the placement block
    return float_of(e, "placement", 0, 0);
}

// The quad of an editor-made decal, laid on the ground round its position. The vertices are offsets
// from the position, like the original's, and lie 3 units above the ground (docs/formats/e4m.md).
void make_decal_mesh(MapEntity& e, const model::Heightfield& terrain) {
    const Vec3 at = e.points.empty() ? Vec3{} : e.points[0];
    const float w = std::max(1.0f, static_cast<float>(get_num(e, "oe_width"))),
                h = std::max(1.0f, static_cast<float>(get_num(e, "oe_height")));
    const float angle = decal_angle(e), c = std::cos(angle), s = std::sin(angle);
    std::vector<Vec3> corners;
    constexpr float kCorner[4][2] = {{-0.5f, -0.5f}, {0.5f, -0.5f}, {0.5f, 0.5f}, {-0.5f, 0.5f}};
    for (const auto& k : kCorner) {
        corners.push_back({at.x + (k[0] * w * c - k[1] * h * s), at.y + (k[0] * w * s + k[1] * h * c), at.z});
    }
    model::Mesh mesh = polygon_surface(corners, terrain, 64, 1);
    mesh.vertex_colors.clear();
    mesh.materials[0].texture = e.mesh && !e.mesh->materials.empty() ? e.mesh->materials[0].texture : std::string();
    for (model::MeshVertex& v : mesh.vertices) {
        const float dx = v.position.x - at.x, dy = v.position.y - at.y;
        v.uv = {(dx * c + dy * s) / w + 0.5f, 0.5f - (-dx * s + dy * c) / h};
        v.position = {dx, dy, v.position.z + 3 - at.z};
    }
    fit_bounds(mesh);
    e.mesh = std::move(mesh);
}

// The corners' box and the placement block of a decal follow its position.
void place_decal(MapEntity& e, const model::Heightfield& terrain) {
    if (e.points.empty()) {
        e.points = {Vec3{}};
    }
    e.points.resize(1);
    const Vec3 at = e.points[0];
    if (e.extra.find("oe_width")) {
        make_decal_mesh(e, terrain);
    }
    patch_floats(e, "placement", 24, {{12, at.x}, {16, at.y}, {20, at.z}}, [](Bytes& b) {
        put_f32(b, 4, 64); // what the original has in its second and third float (unknown)
        put_f32(b, 8, 256);
    });
    if (e.mesh) {
        e.bounds = Aabb{{e.mesh->bounds.min.x + at.x, e.mesh->bounds.min.y + at.y, e.mesh->bounds.min.z + at.z},
                        {e.mesh->bounds.max.x + at.x, e.mesh->bounds.max.y + at.y, e.mesh->bounds.max.z + at.z}};
    }
}

// A detail polygon's repeat of its texture: the last float of the 20 bytes after its outline.
constexpr std::size_t kDetailRepeatAt = 16;

void make_detail_mesh(MapEntity& e, const model::Heightfield& terrain) {
    const std::string texture = e.mesh && !e.mesh->materials.empty() ? e.mesh->materials[0].texture : std::string();
    e.mesh = polygon_surface(e.area ? e.area->points : std::vector<Vec3>{}, terrain, 64, 1);
    e.mesh->materials[0].texture = texture;
}

} // namespace

// --- New and finished elements -----------------------------------------------------------------

MapEntity new_entity(MapEntityKind kind, std::vector<Vec3> points, std::uint32_t map_id,
                     const model::Heightfield& terrain) {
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
    case K::Path:
        e.path_mode = 0; // forward
        break;
    case K::Street:
        e.widths.assign(std::max<std::size_t>(1, e.points.size()), 2 * kUnit);
        break;
    case K::SpawnPoint:
        e.spawn = {1, 30, 5, 6, 1}; // vehicles every 30 s, 5 at most, speed 6, on from the start
        break;
    case K::WaitingPoint: {
        model::MapWaitingPoint w;
        w.direction = {0, 1, 0};
        w.centre = e.points.empty() ? Vec3{} : e.points[0];
        w.radius = 3 * kUnit;
        e.waiting = w;
        break;
    }
    case K::Volume:
        e.name = "bridge_install " + std::to_string(map_id); // the engine finds bridge points by this name
        put_i(e, "sub_ver", 0x102);
        break;
    case K::Liquid: {
        // Flat at the mean height of what was clicked; the effect of a lake.
        float level = 0;
        for (const Vec3& v : e.area->points) {
            level += v.z / static_cast<float>(std::max<std::size_t>(1, e.area->points.size()));
        }
        for (Vec3& v : e.area->points) {
            v.z = level;
        }
        e.reference = "Liquid0";
        break;
    }
    case K::DetailPolygon:
        // The 20 bytes after the outline, as the original writes them (docs/formats/e4m.md): 150, 1.0,
        // a flag byte, three zeros, u32 1 and the texture repeat.
        patch_floats(e, "b20", 20, {{0, 150.0f}, {4, 1.0f}, {16, 4.0f}}, [](Bytes& b) { put_u32(b, 12, 1); });
        break;
    case K::Decal:
        put_f(e, "oe_width", 4 * kUnit);
        put_f(e, "oe_height", 4 * kUnit);
        break;
    case K::FireObject:
        patch_floats(e, "b48", 48, {{40, 120.0f}, {44, 400.0f}}, [](Bytes& b) { put_u32(b, 24, 0x104); });
        break;
    default:
        break;
    }
    finish_entity(e, terrain);
    return e;
}

void finish_entity(MapEntity& e, const model::Heightfield& terrain, const MapEntity* before) {
    if (has_area(e.kind) && e.area) {
        const std::vector<Vec3>& corners = e.area->points;
        Aabb box = box_of(corners);
        if (e.kind == K::Trigger || e.kind == K::VirtualObject) {
            box.max.z += get_f(e, "height", 0);
        }
        e.area->bounds = box;
        e.bounds = box;
    }
    switch (e.kind) {
    case K::Path:
        if (!e.widths.empty() && !e.points.empty()) {
            const auto count = e.path_mode == 2 ? e.points.size() : e.points.size() - 1;
            e.widths.resize(count, e.widths.back());
        }
        break;
    case K::Street: // a width for every point, one if there are none
        e.widths.resize(std::max<std::size_t>(1, e.points.size()), e.widths.empty() ? 2 * kUnit : e.widths.back());
        break;
    case K::SpawnPoint:
        if (e.points.size() > 1) {
            e.points.resize(1);
        }
        break;
    case K::WaitingPoint:
        if (!e.waiting) {
            e.waiting = model::MapWaitingPoint{{0, 1, 0}, e.points.empty() ? Vec3{} : e.points[0], 3 * kUnit, 0};
        }
        if (e.points.empty()) {
            e.points = {e.waiting->centre};
        }
        e.waiting->centre = e.points[0]; // the point is where the centre is
        e.waiting->radius = std::max(e.waiting->radius, 0.0f);
        e.bounds = Aabb{{e.waiting->centre.x - e.waiting->radius, e.waiting->centre.y - e.waiting->radius, e.waiting->centre.z},
                        {e.waiting->centre.x + e.waiting->radius, e.waiting->centre.y + e.waiting->radius, e.waiting->centre.z + 100}};
        write_waiting_bytes(e);
        break;
    case K::Volume:
        if (!e.points.empty()) { // none: a record the reader could not place, kept as it is
            e.bounds = write_volume_bytes(e);
        }
        break;
    case K::FireObject: {
        if (e.points.empty()) {
            e.points = {Vec3{}};
        }
        e.points.resize(1);
        const Vec3 at = e.points[0];
        const float outer = std::max(float_of(e, "b48", 44, 400), float_of(e, "b48", 40, 120));
        patch_floats(e, "b48", 48, {{0, at.x - outer}, {4, at.y - outer}, {8, at.z}, {12, at.x + outer},
                                    {16, at.y + outer}, {20, at.z + outer}, {28, at.x}, {32, at.y}, {36, at.z}},
                     [](Bytes& b) { put_u32(b, 24, 0x104); });
        e.bounds = Aabb{{at.x - outer, at.y - outer, at.z}, {at.x + outer, at.y + outer, at.z + outer}};
        break;
    }
    case K::Decal:
        place_decal(e, terrain);
        break;
    case K::DetailPolygon:
        if (e.area && (!e.mesh || !before || !before->area || before->area->points != e.area->points)) {
            make_detail_mesh(e, terrain);
        }
        break;
    default:
        break;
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
    if (e.kind == K::Liquid && e.reference.empty()) {
        return "no effect, so it is not drawn";
    }
    if (e.kind == K::Sound && e.reference.empty()) {
        return "no sound file, so it is silent";
    }
    if ((e.kind == K::DetailPolygon || e.kind == K::Decal) &&
        (!e.mesh || e.mesh->materials.empty() || e.mesh->materials[0].texture.empty())) {
        return "no texture, so it is not drawn";
    }
    return {};
}

// --- Fields ----------------------------------------------------------------------------------

namespace {

EntityField text_field(const char* id, const char* label, const char* tip,
                       std::function<std::string(const MapEntity&)> get,
                       std::function<void(MapEntity&, const std::string&)> set) {
    EntityField f{id, label, tip, FieldType::Text, 0, 0, {}, {}, {}, {}, {}};
    f.text = std::move(get);
    f.set_text = std::move(set);
    return f;
}

EntityField number_field(const char* id, const char* label, const char* tip, FieldType type, double min,
                         double max, std::function<double(const MapEntity&)> get,
                         std::function<void(MapEntity&, double)> set) {
    EntityField f{id, label, tip, type, 0, 0, {}, {}, {}, {}, {}};
    f.min = min;
    f.max = max;
    f.number = std::move(get);
    f.set_number = std::move(set);
    return f;
}

EntityField choice_field(const char* id, const char* label, const char* tip, std::vector<std::string> choices,
                         std::function<double(const MapEntity&)> get, std::function<void(MapEntity&, double)> set) {
    EntityField f = number_field(id, label, tip, FieldType::Choice, 0, static_cast<double>(choices.size()) - 1, std::move(get),
                                 std::move(set));
    f.choices = std::move(choices);
    return f;
}

// A number kept in the element's extra values under a key of ours.
EntityField extra_number_field(const char* id, const char* label, const char* tip, const char* key, double min,
                               double max, FieldType type = FieldType::Number) {
    return number_field(
        id, label, tip, type, min, max, [key](const MapEntity& e) { return get_num(e, key); },
        [key, type](MapEntity& e, double v) {
            if (type == FieldType::Count) {
                put_i(e, key, static_cast<std::int32_t>(v));
            } else {
                put_f(e, key, static_cast<float>(v));
            }
        });
}

EntityField flag_field(const char* id, const char* label, const char* tip, const char* key) {
    return number_field(
        id, label, tip, FieldType::Flag, 0, 1, [key](const MapEntity& e) { return get_num(e, key); },
        [key](MapEntity& e, double v) { put_i(e, key, v != 0 ? 1 : 0); });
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
    case K::Path:
        out.push_back(choice_field("mode", "Followed", "How it is walked or driven. Forward and backward once, and the "
                                   "object is deleted at the end; loop and ping-pong forever.",
                                   {"Forward", "Backward", "Loop", "Ping-pong"},
                                   [](const MapEntity& e) { return static_cast<double>(std::min<std::uint32_t>(e.path_mode, 3)); },
                                   [](MapEntity& e, double v) { e.path_mode = static_cast<std::uint32_t>(v); }));
        break;
    case K::Street:
        out.push_back(number_field(
            "width", "Width", "The lane width the route finder uses, in metres (the stored value; the engine takes "
            "twice it as the half width, docs/formats/e4m.md).",
            FieldType::Number, 0.1, 20,
            [](const MapEntity& e) { return e.widths.empty() ? 0.0 : static_cast<double>(e.widths.front()) / kUnit; },
            [](MapEntity& e, double v) { std::fill(e.widths.begin(), e.widths.end(), static_cast<float>(v * kUnit)); }));
        out.push_back(flag_field("water", "Water street", "For boats instead of cars. Saved by the editor; the original's byte is "
                                 "not decoded yet.",
                                 "oe_water"));
        break;
    case K::SpawnPoint:
        out.push_back(reference_field("path", "Path", "The path what it spawns follows."));
        out.push_back(choice_field("kind", "Spawns", "People or vehicles.", {"Persons", "Vehicles"},
                                   [](const MapEntity& e) { return e.spawn.kind == 1 ? 1.0 : 0.0; },
                                   [](MapEntity& e, double v) { e.spawn.kind = static_cast<std::uint32_t>(v); }));
        out.push_back(number_field("interval", "Interval", "Seconds between spawns.", FieldType::Number, 0, 100000,
                                   [](const MapEntity& e) { return static_cast<double>(e.spawn.interval); },
                                   [](MapEntity& e, double v) { e.spawn.interval = static_cast<float>(v); }));
        out.push_back(extra_number_field("variance", "Variance", "Random seconds added to the interval. Saved by the editor; "
                                         "the original's bytes are not decoded yet.", "oe_variance", 0, 100000));
        out.push_back(number_field("speed", "Speed", "Speed of what spawns (6 for cars, 1.7 to 2 for persons).", FieldType::Number,
                                   0, 100, [](const MapEntity& e) { return static_cast<double>(e.spawn.speed); },
                                   [](MapEntity& e, double v) { e.spawn.speed = static_cast<float>(v); }));
        out.push_back(number_field("limit", "Most alive", "Perhaps the most of its objects alive at once (not confirmed; 5 in most maps).", FieldType::Count,
                                   0, 1000, [](const MapEntity& e) { return static_cast<double>(e.spawn.limit); },
                                   [](MapEntity& e, double v) { e.spawn.limit = static_cast<float>(v); }));
        {
            EntityField on = number_field("active", "Enabled at start", "Spawns from the start; off waits for a script.",
                                          FieldType::Flag, 0, 1, [](const MapEntity& e) { return e.spawn.active ? 1.0 : 0.0; },
                                          [](MapEntity& e, double v) { e.spawn.active = static_cast<std::uint8_t>(v != 0 ? 1 : 0); });
            out.push_back(std::move(on));
        }
        out.push_back(flag_field("on_path", "On the path", "Spawn on the path instead of at the point. Saved by the editor; "
                                 "the original's byte is not decoded yet.", "oe_on_path"));
        out.push_back(text_field("escape", "Escape path", "Where what it spawns runs to when scared. Saved by the editor.",
                                 [](const MapEntity& e) { return e.extra.get_string("oe_escape").value_or(""); },
                                 [](MapEntity& e, const std::string& v) { e.extra.set("oe_escape", v); }));
        out.push_back(extra_number_field("behaviour", "Behaviour", "The civilians' behaviour type. Saved by the editor; the "
                                         "original's values are not known.", "oe_behaviour", 0, 255, FieldType::Count));
        out.push_back(text_field("choices", "What it makes", "Prototypes with a weight each: path.e4p=2; other.e4p=1",
                                 [](const MapEntity& e) { return spawns_text(e.spawns); },
                                 [](MapEntity& e, const std::string& v) { e.spawns = parse_spawns(v); }));
        break;
    case K::WaitingPoint:
        out.push_back(choice_field("type", "Type", "Civil wait, or where the boat trailer or the fire boat lands.",
                                   {"Civil wait", "Boat trailer landing", "Fire boat landing"},
                                   [](const MapEntity& e) {
                                       const int t = e.waiting ? e.waiting->type : 0;
                                       return t == 6 ? 1.0 : t == 7 ? 2.0 : 0.0;
                                   },
                                   [](MapEntity& e, double v) {
                                       if (e.waiting) {
                                           e.waiting->type = static_cast<std::uint8_t>(v == 1 ? 6 : v == 2 ? 7 : 0);
                                       }
                                   }));
        out.push_back(number_field("radius", "Size", "The zone's radius in metres (about 6 for a landing stage).", FieldType::Number,
                                   0, 100, [](const MapEntity& e) { return e.waiting ? e.waiting->radius / kUnit : 0.0; },
                                   [](MapEntity& e, double v) {
                                       if (e.waiting) {
                                           e.waiting->radius = static_cast<float>(v * kUnit);
                                       }
                                   }));
        out.push_back(number_field("look", "Looks to", "The way it faces, degrees from east, counter-clockwise (towards the water for a landing stage).",
                                   FieldType::Number, -180, 180,
                                   [](const MapEntity& e) {
                                       return e.waiting ? std::atan2(e.waiting->direction.y, e.waiting->direction.x) * 180.0 / std::numbers::pi : 0.0;
                                   },
                                   [](MapEntity& e, double v) {
                                       if (e.waiting) {
                                           const double r = v * std::numbers::pi / 180.0;
                                           e.waiting->direction = {static_cast<float>(std::cos(r)), static_cast<float>(std::sin(r)),
                                                                   e.waiting->direction.z};
                                       }
                                   }));
        out.push_back(extra_number_field("probability", "Probability", "Percent: how likely a walker stops. Saved by the editor; "
                                         "the original's bytes are not decoded yet.", "oe_probability", 0, 100));
        out.push_back(extra_number_field("duration", "Wait", "Seconds a walker waits. Saved by the editor.", "oe_duration", 0, 3600));
        out.push_back(extra_number_field("variance", "Variance", "Random seconds added to the wait. Saved by the editor.",
                                         "oe_variance", 0, 3600));
        break;
    case K::StoppingPoint:
        out.push_back(reference_field("target", "Target", "What stops here (a bus line or a name)."));
        out.push_back(choice_field("stop_type", "Type", "Bus stop or taxi stand. Saved by the editor; the original's byte is "
                                   "not decoded yet.", {"Bus stop", "Taxi stand"},
                                   [](const MapEntity& e) { return static_cast<double>(get_i(e, "oe_type", 0)); },
                                   [](MapEntity& e, double v) { put_i(e, "oe_type", static_cast<std::int32_t>(v)); }));
        break;
    case K::Liquid:
        out.push_back(reference_field("effect", "Effect",
                                      "The water's look: Liquid0 to Liquid8 for lakes and sea, River0, River2 and River4 for "
                                      "flowing water (the effects of shader.vsf)."));
        out.push_back(number_field(
            "level", "Level", "Sets every point to this height above the sea, in metres. Streams may slope: move "
            "the points one by one then.", FieldType::Number, -2000, 2000,
            [](const MapEntity& e) {
                if (!e.area || e.area->points.empty()) {
                    return 0.0;
                }
                double sum = 0;
                for (const Vec3& v : e.area->points) {
                    sum += v.z;
                }
                return sum / static_cast<double>(e.area->points.size()) / kUnit;
            },
            [](MapEntity& e, double v) {
                if (e.area) {
                    for (Vec3& p : e.area->points) {
                        p.z = static_cast<float>(v * kUnit);
                    }
                }
            }));
        break;
    case K::Sound:
        out.push_back(reference_field("sound", "Sound", "The file of the background sound, such as Wind01.wav; it loops "
                                      "while the camera is inside."));
        break;
    case K::DetailPolygon:
        out.push_back(text_field(
            "texture", "Texture", "A file in Textures/Detailpoly of the game or the mod, such as dp_asphalt_2.dds.",
            [](const MapEntity& e) { return e.mesh && !e.mesh->materials.empty() ? e.mesh->materials[0].texture : std::string(); },
            [](MapEntity& e, const std::string& v) {
                if (!e.mesh) {
                    e.mesh.emplace();
                }
                if (e.mesh->materials.empty()) {
                    e.mesh->materials.emplace_back();
                }
                e.mesh->materials[0].texture = v;
            }));
        out.push_back(number_field(
            "repeat", "Repeat", "How many times the texture repeats over 2048 units (about 41 m). Typical: 4 to 12.",
            FieldType::Number, 0.1, 100, [](const MapEntity& e) { return static_cast<double>(float_of(e, "b20", kDetailRepeatAt, 1)); },
            [](MapEntity& e, double v) { patch_floats(e, "b20", 20, {{kDetailRepeatAt, static_cast<float>(v)}}); }));
        break;
    case K::Decal:
        out.push_back(text_field(
            "texture", "Texture", "A .dds of Textures/Decals, written as in the original: mod:/Textures/Decals/...",
            [](const MapEntity& e) { return e.mesh && !e.mesh->materials.empty() ? e.mesh->materials[0].texture : std::string(); },
            [](MapEntity& e, const std::string& v) {
                if (!e.mesh) {
                    e.mesh.emplace();
                }
                if (e.mesh->materials.empty()) {
                    e.mesh->materials.emplace_back();
                }
                e.mesh->materials[0].texture = v;
            }));
        for (const bool wide : {true, false}) {
            const char* key = wide ? "oe_width" : "oe_height";
            out.push_back(number_field(
                wide ? "width" : "length", wide ? "Width" : "Length",
                "The size on the ground in metres. Setting it lays a new flat surface over the terrain, which "
                "replaces the original's triangles.",
                FieldType::Number, 0.1, 200,
                [key, wide](const MapEntity& e) {
                    if (e.extra.find(key)) {
                        return get_num(e, key) / kUnit;
                    }
                    if (!e.mesh) {
                        return 0.0;
                    }
                    return static_cast<double>(wide ? e.mesh->bounds.max.x - e.mesh->bounds.min.x
                                                    : e.mesh->bounds.max.y - e.mesh->bounds.min.y) / kUnit;
                },
                [key](MapEntity& e, double v) {
                    if (!e.extra.find("oe_width") && e.mesh) { // the first change: from the size it has now
                        put_f(e, "oe_width", e.mesh->bounds.max.x - e.mesh->bounds.min.x);
                        put_f(e, "oe_height", e.mesh->bounds.max.y - e.mesh->bounds.min.y);
                    }
                    put_f(e, key, static_cast<float>(v * kUnit));
                }));
        }
        out.push_back(number_field(
            "angle", "Angle", "Turns it, in degrees. Needs the size set once to take effect on a decal of the original.",
            FieldType::Number, -360, 360,
            [](const MapEntity& e) { return static_cast<double>(decal_angle(e) * kDegreesPerRadian); },
            [](MapEntity& e, double v) {
                if (!e.extra.find("oe_width") && e.mesh) {
                    put_f(e, "oe_width", e.mesh->bounds.max.x - e.mesh->bounds.min.x);
                    put_f(e, "oe_height", e.mesh->bounds.max.y - e.mesh->bounds.min.y);
                }
                patch_floats(e, "placement", 24, {{0, static_cast<float>(v / kDegreesPerRadian)}});
            }));
        break;
    case K::FireObject:
        out.push_back(reference_field("material", "Material", "The fire material, such as kazonka8 or burningobject03a "
                                      "(Data/Specs/firematerials)."));
        out.push_back(number_field(
            "inner", "Flame radius", "How wide the fire is, in metres.", FieldType::Number, 0, 100,
            [](const MapEntity& e) { return static_cast<double>(float_of(e, "b48", 40, 0)) / kUnit; },
            [](MapEntity& e, double v) {
                patch_floats(e, "b48", 48, {{40, static_cast<float>(v * kUnit)}});
                const float outer = float_of(e, "b48", 44, 0);
                if (outer < v * kUnit) {
                    patch_floats(e, "b48", 48, {{44, static_cast<float>(v * kUnit)}});
                }
            }));
        out.push_back(number_field(
            "outer", "Spread radius", "How far it spreads to what burns near it, in metres.", FieldType::Number, 0, 200,
            [](const MapEntity& e) { return static_cast<double>(float_of(e, "b48", 44, 0)) / kUnit; },
            [](MapEntity& e, double v) {
                patch_floats(e, "b48", 48, {{44, static_cast<float>(v * kUnit)}});
                if (float_of(e, "b48", 40, 0) > v * kUnit) {
                    patch_floats(e, "b48", 48, {{40, static_cast<float>(v * kUnit)}});
                }
            }));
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

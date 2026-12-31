#include "oe/render/overlays.hpp"

#include "oe/codec/native/toml.hpp"
#include "oe/model/map.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace oe::render {

Result<GroundMaterial> read_ground_material(std::string_view text) {
    if (text.size() > 16384) return make_error("material exceeds 16 KiB");
    const auto table = codec::native::parse_toml(text);
    if (!table) return table.error();
    GroundMaterial out;
    out.albedo = table->get_string("albedo");
    if (out.albedo.empty()) return make_error("missing albedo path");
    for (const auto& [key, value] : table->entries) {
        if (key == "albedo") continue;
        if (key == "conform") {
            const auto* flag = std::get_if<bool>(&value.data);
            if (!flag) return make_error("conform must be a boolean");
            out.conform = *flag;
            continue;
        }
        double number;
        if (const auto* d = std::get_if<double>(&value.data)) {
            number = *d;
        } else if (const auto* i = std::get_if<std::int64_t>(&value.data)) {
            number = static_cast<double>(*i);
        } else {
            return make_error("expected a number for " + key);
        }
        if (!std::isfinite(number)) return make_error("non-finite " + key);
        // A period below a world unit leaves no precision in the UVs across a map.
        if (key == "period" && number >= 1 && number <= 1e6) {
            out.period = static_cast<float>(number);
        } else if (key == "degrees") {
            out.degrees = static_cast<float>(std::remainder(number, 360.0));
        } else if (key == "opacity" && number >= 0 && number <= 1) {
            out.opacity = static_cast<float>(number);
        } else if (key == "relief" && number >= 0 && number <= 16) {
            out.relief = static_cast<float>(number);
        } else {
            return make_error("unknown or invalid material property " + key);
        }
    }
    return out;
}

namespace {

// Intersect in XY with the two triangles used by build_terrain (z is interpolated). A triangle
// clipped by a convex triangle has at most six corners.
struct Polygon {
    std::array<Vertex, 6> points{};
    std::size_t count = 0;

    template <class Distance> void clip(Distance distance) {
        if (!count) return;
        Polygon out;
        Vertex a = points[count - 1];
        float da = distance(a.position);
        for (std::size_t i = 0; i < count; ++i) {
            const Vertex& b = points[i];
            const float db = distance(b.position);
            if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
                const float t = da / (da - db);
                const auto mix = [t](float l, float r) { return std::lerp(l, r, t); };
                const auto alpha = mix(static_cast<float>(a.color >> 24), static_cast<float>(b.color >> 24));
                if (out.count == out.points.size()) {
                    count = 0;
                    return;
                }
                out.points[out.count++] = {
                    {mix(a.position.x, b.position.x), mix(a.position.y, b.position.y),
                     mix(a.position.z, b.position.z)},
                    {mix(a.normal.x, b.normal.x), mix(a.normal.y, b.normal.y), mix(a.normal.z, b.normal.z)},
                    {mix(a.uv.x, b.uv.x), mix(a.uv.y, b.uv.y)},
                    (static_cast<std::uint32_t>(std::lround(alpha)) << 24) | 0x00ffffffu};
            }
            if (db >= 0) {
                if (out.count == out.points.size()) {
                    count = 0;
                    return;
                }
                out.points[out.count++] = b;
            }
            a = b;
            da = db;
        }
        *this = out;
    }
};

// The most terrain cells one source triangle is cut into (64 x 64).
constexpr long kMaxDrapeCells = 4096;

enum class Drape {
    Done,   // the pieces are in the batch
    Moved,  // flat ground below: the triangle was only moved in height
    Failed, // left as it was
};

// Cuts `triangle` along the terrain's triangles and lays the pieces on them, each vertex keeping the
// height it was authored above the ground. Off the map the terrain goes on flat from its edge.
Drape drape(std::array<Vertex, 3>& triangle, const model::Heightfield& field, RenderMesh& batch) {
    if (field.width < 2 || field.height < 2 || !(field.spacing > 0) ||
        field.heights.size() != std::size_t{field.width} * field.height) return Drape::Failed;
    const auto& a = triangle[0].position;
    const auto& b = triangle[1].position;
    const auto& c = triangle[2].position;
    const float s = field.spacing;
    const float l = std::floor((std::min({a.x, b.x, c.x}) - field.origin.x) / s);
    const float r = std::ceil((std::max({a.x, b.x, c.x}) - field.origin.x) / s);
    const float lo = std::floor((std::min({a.y, b.y, c.y}) - field.origin.y) / s);
    const float hi = std::ceil((std::max({a.y, b.y, c.y}) - field.origin.y) / s);
    constexpr float kFar = 1e6f; // cells: keeps the integer arithmetic below exact
    if (!(l > -kFar && lo > -kFar && r < kFar && hi < kFar && r > l && hi > lo &&
          (r - l) * (hi - lo) <= static_cast<float>(kMaxDrapeCells))) return Drape::Failed;
    const auto left = static_cast<long>(l), right = static_cast<long>(r);
    const auto bottom = static_cast<long>(lo), top = static_cast<long>(hi);
    const auto height = [&](long x, long y) {
        const auto cx = static_cast<std::size_t>(std::clamp(x, 0L, static_cast<long>(field.width) - 1));
        const auto cy = static_cast<std::size_t>(std::clamp(y, 0L, static_cast<long>(field.height) - 1));
        return field.heights[cy * field.width + cx];
    };
    // The terrain's height under a point, on the same triangles as below.
    const auto ground = [&](Vec3 p) {
        const float gx = (p.x - field.origin.x) / s, gy = (p.y - field.origin.y) / s;
        const auto x = static_cast<long>(std::floor(gx)), y = static_cast<long>(std::floor(gy));
        const float fx = gx - static_cast<float>(x), fy = gy - static_cast<float>(y);
        const float z0 = height(x, y), z1 = height(x + 1, y + 1);
        if (fx >= fy) {
            const float z = height(x + 1, y);
            return z0 + (z - z0) * fx + (z1 - z) * fy;
        }
        const float z = height(x, y + 1);
        return z0 + (z1 - z) * fx + (z - z0) * fy;
    };
    // From here on z is the lift above the ground; clipping interpolates it.
    for (auto& vertex : triangle) {
        vertex.position.z = std::max(vertex.position.z - ground(vertex.position), 0.0f);
    }
    // Flat expanses need a height adjustment only. Reuse the unsplit triangle.
    const float base = height(left, bottom);
    bool flat = true;
    for (auto y = bottom; flat && y <= top; ++y) {
        for (auto x = left; x <= right; ++x) {
            if (height(x, y) != base) {
                flat = false;
                break;
            }
        }
    }
    if (flat) {
        for (auto& vertex : triangle) vertex.position.z += base;
        return Drape::Moved;
    }
    const auto start = batch.indices.size();
    for (auto y = bottom; y < top; ++y) {
        for (auto x = left; x < right; ++x) {
            const float x0 = field.origin.x + s * static_cast<float>(x);
            const float y0 = field.origin.y + s * static_cast<float>(y);
            const float z0 = height(x, y), z1 = height(x + 1, y + 1);
            for (const bool lower : {false, true}) {
                Polygon poly{{triangle[0], triangle[1], triangle[2]}, 3};
                poly.clip([&](Vec3 p) { return lower ? x0 + s - p.x : p.x - x0; });
                poly.clip([&](Vec3 p) { return lower ? p.y - y0 : y0 + s - p.y; });
                poly.clip([&](Vec3 p) {
                    const float diagonal = (p.x - x0) - (p.y - y0);
                    return lower ? diagonal : -diagonal;
                });
                if (poly.count < 3) continue;
                const float z = lower ? height(x + 1, y) : height(x, y + 1);
                const float dx = lower ? z - z0 : z1 - z;
                const float dy = lower ? z1 - z : z - z0;
                const float inv = 1 / std::sqrt(dx * dx + dy * dy + s * s);
                const Vec3 normal{-dx * inv, -dy * inv, s * inv};
                const auto first = static_cast<std::uint32_t>(batch.vertices.size());
                for (std::size_t i = 0; i < poly.count; ++i) {
                    Vertex v = poly.points[i];
                    v.position.z += z0 + (dx * (v.position.x - x0) + dy * (v.position.y - y0)) / s;
                    v.normal = normal;
                    batch.vertices.push_back(v);
                }
                for (std::uint32_t i = 2; i < poly.count; ++i) {
                    batch.indices.insert(batch.indices.end(), {first, first + i - 1, first + i});
                }
            }
        }
    }
    if (batch.indices.size() != start) return Drape::Done;
    for (auto& vertex : triangle) vertex.position.z += ground(vertex.position); // a sliver: as authored
    return Drape::Moved;
}

} // namespace

void OverlayBatcher::add(const model::Mesh& mesh, Vec3 offset, std::uint32_t texture, std::uint8_t layer,
                         float uv_scale, const GroundMaterial* replacement,
                         const model::Heightfield* terrain) {
    const bool project = replacement && replacement->period > 0;
    const float radians = project ? replacement->degrees * std::numbers::pi_v<float> / 180.0f : 0;
    const float along = project ? 1 / replacement->period : 0;
    const float across = project && replacement->period_v > 0 ? 1 / replacement->period_v : along;
    const float c = std::cos(radians), s = std::sin(radians);
    const auto nv = static_cast<std::uint32_t>(mesh.vertices.size());
    bool any = false;
    for (const auto& t : mesh.triangles) {
        if (t.vertices[0] >= nv || t.vertices[1] >= nv || t.vertices[2] >= nv) {
            continue;
        }
        Vec3 p[3];
        bool finite = true;
        for (int k = 0; k < 3; ++k) {
            const Vec3& v = mesh.vertices[t.vertices[k]].position;
            p[k] = {v.x + offset.x, v.y + offset.y, v.z + offset.z};
            finite = finite && std::isfinite(p[k].x) && std::isfinite(p[k].y) && std::isfinite(p[k].z);
        }
        if (!finite) {
            continue;
        }
        // The cell of the triangle's centre: a triangle lives in exactly one batch.
        const float cx = (p[0].x + p[1].x + p[2].x) / 3, cy = (p[0].y + p[1].y + p[2].y) / 3;
        std::array<Vertex, 3> triangle;
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t i = t.vertices[k];
            const auto& src = mesh.vertices[i];
            Vertex v;
            v.position = p[k];
            v.normal = src.normal;
            if (!std::isfinite(v.normal.x) || !std::isfinite(v.normal.y) || !std::isfinite(v.normal.z) ||
                (v.normal.x == 0 && v.normal.y == 0 && v.normal.z == 0)) {
                v.normal = {0, 0, 1};
            }
            v.uv = {src.uv.x * uv_scale, src.uv.y * uv_scale};
            if (i < mesh.vertex_colors.size()) {
                const std::uint32_t argb = mesh.vertex_colors[i];
                v.color = (argb & 0xff00ff00u) | (argb >> 16 & 0xffu) | (argb & 0xffu) << 16; // swap R and B
            }
            if (replacement) {
                if (project) {
                    v.uv = {(p[k].x * c + p[k].y * s) * along, (p[k].x * s - p[k].y * c) * across};
                }
                // The old grayscale multiplier's tint must not recolor the new base color.
                const float alpha = static_cast<float>(v.color >> 24) * replacement->opacity;
                v.color = (static_cast<std::uint32_t>(std::lround(alpha)) << 24) | 0x00ffffffu;
            }
            triangle[static_cast<std::size_t>(k)] = v;
        }
        if (project) {
            // World-space UVs are large numbers far from the origin. The texture repeats, so drop the
            // whole repeats of the triangle's first corner and keep the precision for the rest.
            const Vec2 repeats{std::floor(triangle[0].uv.x), std::floor(triangle[0].uv.y)};
            for (auto& v : triangle) v.uv = {v.uv.x - repeats.x, v.uv.y - repeats.y};
        }
        const bool solid = replacement && replacement->solid &&
                           std::all_of(triangle.begin(), triangle.end(), [](const Vertex& v) { return v.color >> 24 == 255; });
        const Key key{layer, texture, !solid, static_cast<std::int32_t>(std::floor(cx / cell_size_)),
                      static_cast<std::int32_t>(std::floor(cy / cell_size_))};
        RenderMesh& batch = batches_[key];
        const auto start = batch.indices.size();
        auto draped = Drape::Failed;
        if (terrain && replacement && replacement->conform) {
            draped = drape(triangle, *terrain, batch);
            unconformed_ += draped == Drape::Failed ? 1u : 0u;
        }
        if (draped != Drape::Done) {
            for (const auto& v : triangle) {
                batch.indices.push_back(static_cast<std::uint32_t>(batch.vertices.size()));
                batch.vertices.push_back(v);
            }
        }
        triangles_ += (batch.indices.size() - start) / 3;
        any = true;
    }
    pieces_ += any ? 1 : 0;
}

std::vector<RenderMesh> OverlayBatcher::build() const {
    std::vector<RenderMesh> out;
    out.reserve(batches_.size());
    for (const auto& [key, batch] : batches_) {
        RenderMesh m = batch;
        m.ground = true;
        m.materials.resize(1);
        m.materials[0].texture = std::get<1>(key);
        m.materials[0].alpha = AlphaMode::Blend;
        m.materials[0].layer = std::get<0>(key);
        m.materials[0].maps.solid = !std::get<2>(key);
        m.submeshes = {{0, static_cast<std::uint32_t>(m.indices.size()), 0}};
        m.bounds = compute_bounds(m.vertices);
        out.push_back(std::move(m));
    }
    return out;
}

} // namespace oe::render

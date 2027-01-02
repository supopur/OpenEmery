#include "oe/render/lights.hpp"

#include "oe/render/beacons.hpp"
#include "oe/render/math.hpp"
#include "oe/render/water.hpp"

#include <algorithm>
#include <bit>
#include <atomic>
#include <cmath>
#include <deque>
#include <numbers>
#include <unordered_map>

namespace oe::render {
namespace {

constexpr float kTau = 2 * std::numbers::pi_v<float>;

float quantized_rate(float hz) {
    return std::round(hz * 1024.0f) / 1024.0f;
}

float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

// Which way a lamp looks: out of the nearest side of the model's box, from the distance to it.
// Lamps high up (roof bars, beacons) and those well inside show all round.
void facing(const Vec3& p, const Aabb& box, float out[3], float& weight) {
    out[0] = out[1] = out[2] = 0;
    weight = 0;
    const float hx = (box.max.x - box.min.x) * 0.5f, hy = (box.max.y - box.min.y) * 0.5f;
    const float height = box.max.z - box.min.z;
    if (hx <= 1 || hy <= 1 || height <= 1 || (p.z - box.min.z) / height > 0.75f) {
        return;
    }
    const float nx = (p.x - (box.min.x + box.max.x) * 0.5f) / hx;
    const float ny = (p.y - (box.min.y + box.max.y) * 0.5f) / hy;
    if (std::abs(nx) >= std::abs(ny)) {
        out[0] = nx < 0 ? -1.0f : 1.0f;
        weight = smooth(0.6f, 0.85f, std::abs(nx));
    } else {
        out[1] = ny < 0 ? -1.0f : 1.0f;
        weight = smooth(0.6f, 0.85f, std::abs(ny));
    }
}

// Bilinear with the edges kept, averaging when shrinking (power-of-two sources mostly).
model::Image resize(const model::Image& src, std::uint32_t size) {
    model::Image out{size, size, std::vector<std::uint8_t>(std::size_t{size} * size * 4)};
    const float sx = static_cast<float>(src.width) / static_cast<float>(size);
    const float sy = static_cast<float>(src.height) / static_cast<float>(size);
    const auto taps_x = static_cast<std::uint32_t>(std::max(1.0f, std::ceil(sx)));
    const auto taps_y = static_cast<std::uint32_t>(std::max(1.0f, std::ceil(sy)));
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            float sum[4] = {};
            for (std::uint32_t j = 0; j < taps_y; ++j) {
                for (std::uint32_t i = 0; i < taps_x; ++i) {
                    const float u = (static_cast<float>(x) +
                                     (static_cast<float>(i) + 0.5f) / static_cast<float>(taps_x)) *
                                        sx -
                                    0.5f;
                    const float v = (static_cast<float>(y) +
                                     (static_cast<float>(j) + 0.5f) / static_cast<float>(taps_y)) *
                                        sy -
                                    0.5f;
                    const float cu = std::clamp(u, 0.0f, static_cast<float>(src.width - 1));
                    const float cv = std::clamp(v, 0.0f, static_cast<float>(src.height - 1));
                    const auto x0 = static_cast<std::uint32_t>(cu), y0 = static_cast<std::uint32_t>(cv);
                    const std::uint32_t x1 = std::min(x0 + 1, src.width - 1),
                                        y1 = std::min(y0 + 1, src.height - 1);
                    const float fx = cu - static_cast<float>(x0), fy = cv - static_cast<float>(y0);
                    for (std::size_t c = 0; c < 4; ++c) {
                        const auto at = [&](std::uint32_t px, std::uint32_t py) {
                            return static_cast<float>(src.rgba[(std::size_t{py} * src.width + px) * 4 + c]);
                        };
                        sum[c] += (at(x0, y0) * (1 - fx) + at(x1, y0) * fx) * (1 - fy) +
                                  (at(x0, y1) * (1 - fx) + at(x1, y1) * fx) * fy;
                    }
                }
            }
            const float n = static_cast<float>(taps_x * taps_y);
            for (std::size_t c = 0; c < 4; ++c) {
                out.rgba[(std::size_t{y} * size + x) * 4 + c] = static_cast<std::uint8_t>(sum[c] / n + 0.5f);
            }
        }
    }
    return out;
}

LightVertexGpu vertex(const Vec3& p, std::uint32_t light, const model::Color8& c, float u, float v,
                      std::uint32_t layer) {
    LightVertexGpu out;
    out.position[0] = p.x;
    out.position[1] = p.y;
    out.position[2] = p.z;
    out.light = light;
    out.color[0] = c.r;
    out.color[1] = c.g;
    out.color[2] = c.b;
    out.color[3] = c.a;
    out.uv[0] = u;
    out.uv[1] = v;
    out.layer = layer;
    return out;
}

// A lens can face any direction. Project onto the plane with the largest signed area,
// keeping the original indices for the 3D positions and UVs. Keep the usual fan (and
// the diagonal of textured quads) when none of its triangles folds back over the outline.
template <class Emit>
void polygon_triangles(std::span<const Vec3> points, std::vector<Vec3>& projected, Emit emit) {
    if (points.size() == 3) {
        emit(0);
        emit(1);
        emit(2);
        return;
    }
    Vec3 normal{};
    for (std::size_t k = 1; k + 1 < points.size(); ++k) {
        normal = normal + cross(points[k] - points[0], points[k + 1] - points[0]);
    }
    const float x = std::abs(normal.x), y = std::abs(normal.y), z = std::abs(normal.z);
    projected.clear();
    for (const Vec3& p : points) {
        if (z >= x && z >= y) {
            projected.push_back(p);
        } else {
            projected.push_back({x > y ? p.y : p.x, p.z, 0});
        }
    }
    const float area = z >= x && z >= y ? normal.z : x > y ? normal.x : -normal.y;
    for (std::size_t k = 1; k + 1 < points.size(); ++k) {
        const Vec3 a = projected[k] - projected[0], b = projected[k + 1] - projected[0];
        if (cross(a, b).z * area <= 0) {
            for (const auto index : triangulate_polygon(projected)) {
                emit(index);
            }
            return;
        }
    }
    for (std::size_t k = 1; k + 1 < points.size(); ++k) {
        emit(0);
        emit(k);
        emit(k + 1);
    }
}

// Texture coordinates of a polygon: a quad's corners go to the corners of the image, anything
// else is mapped by its extent along its two widest axes (only textured and glow polygons use it).
void polygon_uvs(const std::vector<Vec3>& points, std::vector<Vec2>& out) {
    out.clear();
    if (points.size() == 4) {
        out = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        return;
    }
    Vec3 lo = points[0], hi = points[0];
    for (const Vec3& p : points) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    const Vec3 size{hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
    const float extent[3] = {size.x, size.y, size.z};
    int drop = 0;
    for (int a = 1; a < 3; ++a) {
        drop = extent[a] < extent[drop] ? a : drop;
    }
    const auto component = [](const Vec3& v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; };
    const int u = drop == 0 ? 1 : 0, v = drop == 2 ? 1 : 2;
    for (const Vec3& p : points) {
        out.push_back({extent[u] > 0 ? (component(p, u) - component(lo, u)) / extent[u] : 0.0f,
                       extent[v] > 0 ? (component(p, v) - component(lo, v)) / extent[v] : 0.0f});
    }
}

float linear(std::uint8_t display) {
    return std::pow(static_cast<float>(display) / 255.0f, 2.2f);
}

// The hue of a texture: its mean colour weighted by brightness (display values), largest part 1.
Vec3 hue_of(const model::Image& image) {
    float sum[3] = {};
    for (std::size_t at = 0; at + 3 < image.rgba.size(); at += 4) {
        const float r = image.rgba[at], g = image.rgba[at + 1], b = image.rgba[at + 2];
        const float w = std::max({r, g, b}) * (static_cast<float>(image.rgba[at + 3]) / 255.0f);
        sum[0] += r * w;
        sum[1] += g * w;
        sum[2] += b * w;
    }
    const float top = std::max({sum[0], sum[1], sum[2]});
    if (top <= 0) {
        return {1, 1, 1};
    }
    return {std::pow(sum[0] / top, 2.2f), std::pow(sum[1] / top, 2.2f), std::pow(sum[2] / top, 2.2f)};
}

// How strong the lamps of a group are (linear irradiance a quarter of the range away), their
// colour if the data gives none, and how much they matter when there are too many.
struct GroupLight {
    float strength;
    Vec3 color;
    float weight;
};
GroupLight group_light(model::LightGroup group) {
    using G = model::LightGroup;
    switch (group) {
    case G::Blue:
        return {1.1f, {0.05f, 0.18f, 1.0f}, 1.0f};
    case G::Head:
        return {1.0f, {1.0f, 0.93f, 0.82f}, 0.95f};
    case G::Special:
        return {0.8f, {1.0f, 0.75f, 0.4f}, 0.7f};
    case G::Brake:
        return {0.35f, {1.0f, 0.04f, 0.02f}, 0.3f};
    case G::BlinkerLeft:
    case G::BlinkerRight:
        return {0.45f, {1.0f, 0.4f, 0.02f}, 0.4f};
    case G::TrafficRed:
        return {0.4f, {1.0f, 0.04f, 0.02f}, 0.35f};
    case G::TrafficYellow:
        return {0.4f, {1.0f, 0.55f, 0.02f}, 0.35f};
    case G::TrafficGreen:
        return {0.4f, {0.05f, 1.0f, 0.3f}, 0.35f};
    case G::Standard:
        break;
    }
    return {0.8f, {1.0f, 0.85f, 0.65f}, 0.5f};
}

// Which "random at night" lamps of an object are lit goes by where it stands: FNV-1a over the
// position, the same every frame and on every machine.
std::uint32_t light_seed(const Mat4& world) {
    std::uint32_t seed = 0;
    for (std::size_t r = 0; r < 3; ++r) {
        seed = (seed ^ static_cast<std::uint32_t>(static_cast<std::int32_t>(world.m[r][3]))) * 16777619u;
    }
    return seed;
}

// A surface light before merging: what lights with the same `key` share when they are close.
struct Candidate {
    SurfaceLightGpu light; // color: hue times strength
    std::uint64_t key = 0;
    float weight = 0;        // importance
    bool beam = false;       // points away from its lamp (a radiation quad to one side of it)
    bool placed = true;      // false: the file gives the beam no place of its own
    float near_edge[3] = {}; // of a beam without a place: where its quad starts
    SurfaceNeed need;
    float aim[2] = {}, aim_half = 0;     // of a beam: the middle of its quad and half its size
    int side = 0;                        // 1 the left headlight, -1 the right one
    std::uint32_t shape = 0, beacon = 0; // bits of SurfaceLightGpu::record
};

constexpr float kLampAhead = 12;                            // a surface light stands off its lamp
constexpr std::uint32_t kHeadShape = 3;                     // SurfaceLightGpu::record: head_gain()
constexpr float kHeadConeMin = 0.45f, kHeadConeMax = 0.65f; // half angle of one headlight, radians
constexpr float kHeadPairShare = 0.95f;                     // of the quad's light, each
constexpr float kHeadRangeMin = 20 * kUnitsPerMetre;        // however short the quad
constexpr float kTailLight = 0.26f;
constexpr float kTailHue[3] = {1.0f, 0.04f, 0.02f};

float distance3(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

void merge(Candidate& into, const Candidate& from) {
    const float a = into.weight, b = from.weight, total = std::max(a + b, 1e-6f);
    SurfaceLightGpu& l = into.light;
    const SurfaceLightGpu& o = from.light;
    float brightest = 0;
    for (int c = 0; c < 3; ++c) {
        l.position[c] = (l.position[c] * a + o.position[c] * b) / total;
        // A little brighter than the brighter one, never the sum.
        l.color[c] = std::max(l.color[c], o.color[c]) * 1.15f;
        l.direction[c] = l.direction[c] * a + o.direction[c] * b;
        brightest = std::max(brightest, l.color[c]);
    }
    for (float& c : l.color) {
        c *= std::min(1.0f, 1.6f / std::max(brightest, 1e-6f)); // keeps the hue
    }
    const float length = std::sqrt(l.direction[0] * l.direction[0] + l.direction[1] * l.direction[1] +
                                   l.direction[2] * l.direction[2]);
    // Lamps that point apart, or one of them all round: the merged one is all round.
    if (l.cone_cos < -1.5f || o.cone_cos < -1.5f || length < 0.5f * total) {
        l.cone_cos = -2;
        l.direction[0] = l.direction[1] = 0;
        l.direction[2] = -1;
    } else {
        l.cone_cos = std::min(l.cone_cos, o.cone_cos);
        for (float& d : l.direction) {
            d /= length;
        }
    }
    l.range = std::max(l.range, o.range);
    into.weight = std::max(a, b) + 0.25f * std::min(a, b);
    into.need.mask |= from.need.mask;
    into.need.legacy |= from.need.legacy;
    into.need.emergency = into.need.emergency || from.need.emergency;
}

// The light group of a surface light that comes from a legacy lamp; none for a sidecar's.
std::optional<model::LightGroup> legacy_group(const Candidate& c) {
    if ((c.key >> 56) != 0) {
        return std::nullopt;
    }
    return static_cast<model::LightGroup>(c.key & 15);
}

bool same_lamps(const Candidate& a, const Candidate& b) {
    return a.key == b.key && a.beam == b.beam && a.side == b.side && a.need.mapped == b.need.mapped;
}

// Legacy vehicles have one radiation quad for both headlights: at the vehicle's centre, or on one
// of the two lamps. The other lamps of the group are separate coronas, and so are the tail lights
// and the marker lamps along the sides. The quad becomes a left and a right beam at the lamps
// furthest ahead; markers light nothing and tail lights are a weak red. Beams of other groups go
// to the middle of their lamps.
void place_beams(std::vector<Candidate>& lights, const Aabb& body) {
    std::vector<Candidate> out;
    std::vector<bool> used(lights.size(), false);
    bool tails_done = false;
    for (std::size_t i = 0; i < lights.size(); ++i) {
        if (!lights[i].beam) {
            continue;
        }
        used[i] = true;
        Candidate beam = lights[i];
        const auto group = legacy_group(beam);
        const bool head = group == model::LightGroup::Head;
        const float dx = beam.light.direction[0], dy = beam.light.direction[1];
        const float flat = std::max(std::hypot(dx, dy), 1e-4f);
        float ax = dx / flat, ay = dy / flat;
        if (head) { // straight along the vehicle: from one lamp to the middle of the quad is askew
            const bool along = std::abs(ax) >= std::abs(ay);
            ax = along ? std::copysign(1.0f, ax) : 0.0f;
            ay = along ? 0.0f : std::copysign(1.0f, ay);
            beam.light.direction[0] = ax;
            beam.light.direction[1] = ay;
            beam.light.direction[2] = 0; // level: the low beam's cut-off is a matter of its shape
        }
        // Along the beam, and to its left.
        const auto ahead = [&](const float* p) { return p[0] * ax + p[1] * ay; };
        const auto left = [&](const float* p) { return p[1] * ax - p[0] * ay; };
        std::vector<Vec3> lamps;
        if (beam.placed) {
            lamps.push_back({beam.light.position[0], beam.light.position[1], beam.light.position[2]});
        }
        bool other_side = false; // the other headlamp has a quad of its own
        for (std::size_t j = 0; j < lights.size(); ++j) {
            const Candidate& c = lights[j];
            if (j == i || c.key != beam.key) {
                continue;
            }
            if (c.beam) {
                other_side = other_side || (beam.placed && c.placed &&
                                            left(c.light.position) * left(beam.light.position) < -100);
            } else if (c.placed && ahead(c.light.position) > 0) {
                used[j] = true;
                lamps.push_back({c.light.position[0], c.light.position[1], c.light.position[2]});
            }
        }
        const float front =
            std::max(ax * body.min.x, ax * body.max.x) + std::max(ay * body.min.y, ay * body.max.y);
        const float half =
            0.5f * (std::abs(ax) * (body.max.y - body.min.y) + std::abs(ay) * (body.max.x - body.min.x));
        if (!head) {
            if (!beam.placed) {
                Vec3 at{beam.near_edge[0], beam.near_edge[1], beam.near_edge[2]};
                if (!lamps.empty()) {
                    at = {0, 0, 0};
                    for (const Vec3& p : lamps) {
                        at = at + p * (1.0f / static_cast<float>(lamps.size()));
                    }
                }
                beam.light.position[0] = at.x;
                beam.light.position[1] = at.y;
                beam.light.position[2] = at.z;
            }
            // A little ahead of the lamp, so that it does not glare on its own bumper.
            beam.light.position[0] += dx * kLampAhead;
            beam.light.position[1] += dy * kLampAhead;
            out.push_back(beam);
            continue;
        }
        // The lamps furthest ahead, on each side.
        float first = -1e30f, wide = 0;
        for (const Vec3& p : lamps) {
            first = std::max(first, ahead(&p.x));
        }
        if (first < 0.2f * front) { // none at the front: the bumper. The box may be much too large.
            first = front;
            lamps.clear();
        }
        std::erase_if(lamps, [&](const Vec3& p) { return ahead(&p.x) < first - 0.5f * kUnitsPerMetre; });
        for (const Vec3& p : lamps) {
            wide = std::max(wide, std::abs(left(&p.x)));
        }
        float out_to = wide, height = 0;
        std::uint32_t count = 0;
        for (const Vec3& p : lamps) {
            if (std::abs(left(&p.x)) >= 0.5f * wide) {
                height += p.z;
                ++count;
            }
        }
        height = count > 0 ? height / static_cast<float>(count) : std::min(45.0f, 0.4f * body.max.z);
        bool pair = !other_side;
        if (wide < 8) {               // in the middle, or no lamps at all
            pair = pair && half > 40; // narrower: a motorcycle has one
            out_to = 0.65f * half;
        }
        const float to_x = beam.aim[0] - ax * first, to_y = beam.aim[1] - ay * first;
        const float angle = std::atan2(beam.aim_half, std::max(to_x * ax + to_y * ay, 1.0f));
        beam.light.cone_cos = std::cos(std::clamp(angle, kHeadConeMin, kHeadConeMax));
        beam.shape = kHeadShape;
        beam.light.range = std::max(beam.light.range, kHeadRangeMin);
        const float own = beam.placed ? left(beam.light.position) : 0;
        for (const float side : {1.0f, -1.0f}) {
            if (!pair && side < 0) {
                break;
            }
            const float across = pair ? side * out_to : own;
            Candidate c = beam;
            c.side = pair ? static_cast<int>(side) : (own > 8 ? 1 : own < -8 ? -1 : 0);
            c.light.position[0] = ax * (first + kLampAhead) - ay * across;
            c.light.position[1] = ay * (first + kLampAhead) + ax * across;
            c.light.position[2] = height;
            if (pair) {
                for (float& v : c.light.color) {
                    v *= kHeadPairShare;
                }
            }
            out.push_back(c);
        }
        // What else the switch turns on: tail lights, and markers that light nothing.
        if (ax < 0.5f || tails_done) {
            continue;
        }
        tails_done = true;
        for (std::size_t j = 0; j < lights.size(); ++j) {
            Candidate& c = lights[j];
            if (used[j] || c.beam || c.key != beam.key) {
                continue;
            }
            if (c.placed && ahead(c.light.position) < -0.5f * first) {
                const float level = kTailLight / std::max({c.light.color[0], c.light.color[1], 1e-6f});
                const bool red = c.light.color[0] > 5 * c.light.color[1];
                for (int k = 0; k < 3; ++k) {
                    c.light.color[k] = red ? c.light.color[k] * level : kTailLight * kTailHue[k];
                }
                c.light.position[0] -= ax * kLampAhead;
                c.light.position[1] -= ay * kLampAhead;
            } else {
                used[j] = true;
            }
        }
    }
    for (std::size_t i = 0; i < lights.size(); ++i) {
        if (used[i]) {
            continue;
        }
        Candidate c = lights[i];
        // A vehicle with headlight beams has no other headlight glow around it: only flashing
        // lamps and the red at the back stay.
        const bool red = c.light.color[0] > 5 * c.light.color[1];
        const bool flashing = (c.key >> 8) != 0;
        if (legacy_group(c) == model::LightGroup::Head && !red && !flashing &&
            std::any_of(out.begin(), out.end(), [](const Candidate& o) { return o.shape == kHeadShape; })) {
            continue;
        }
        if (!c.placed && legacy_group(c)) {
            // A quad all around the vehicle, stored at its centre: from its lamps, else the roof.
            Vec3 sum{0, 0, 0};
            float count = 0;
            for (const Candidate& o : lights) {
                if (o.placed && legacy_group(o) == legacy_group(c)) {
                    sum = sum + Vec3{o.light.position[0], o.light.position[1], o.light.position[2]};
                    ++count;
                }
            }
            const Vec3 at =
                count > 0 ? sum * (1 / count)
                          : Vec3{(body.min.x + body.max.x) / 2, (body.min.y + body.max.y) / 2, body.max.z};
            c.light.position[0] = at.x;
            c.light.position[1] = at.y;
            c.light.position[2] = at.z;
        }
        out.push_back(c);
    }
    lights = std::move(out);
}

// Merges lamps of one pattern that are close together, then keeps the most important ones.
void merge_surface_lights(std::vector<Candidate>& lights, std::size_t cap = kMaxSurfaceLights) {
    for (std::size_t i = 0; i < lights.size(); ++i) {
        for (std::size_t j = i + 1; j < lights.size();) {
            if (same_lamps(lights[i], lights[j]) &&
                distance3(lights[i].light.position, lights[j].light.position) <= kSurfaceMergeDistance) {
                merge(lights[i], lights[j]);
                lights.erase(lights.begin() + static_cast<std::ptrdiff_t>(j));
            } else {
                ++j;
            }
        }
    }
    // Still too many: the closest two of one pattern, as long as they are near each other. Lamps
    // from both ends of a vehicle would meet inside it.
    while (lights.size() > cap) {
        std::size_t best_i = 0, best_j = 0;
        float best = 3 * kSurfaceMergeDistance;
        for (std::size_t i = 0; i < lights.size(); ++i) {
            for (std::size_t j = i + 1; j < lights.size(); ++j) {
                const float d = distance3(lights[i].light.position, lights[j].light.position);
                if (same_lamps(lights[i], lights[j]) && d < best) {
                    best = d;
                    best_i = i;
                    best_j = j;
                }
            }
        }
        if (best_j == 0) {
            break;
        }
        merge(lights[best_i], lights[best_j]);
        lights.erase(lights.begin() + static_cast<std::ptrdiff_t>(best_j));
    }
    std::stable_sort(lights.begin(), lights.end(),
                     [](const Candidate& a, const Candidate& b) { return a.weight > b.weight; });
    if (lights.size() > cap) {
        lights.resize(cap);
    }
}

// Switched and flashing lamps shine on their surroundings in the better look; steady lamps of
// houses and streets keep the original's quads (until they are baked into a light texture).
// A surface light that the graphics setting leaves out.
bool replaced(const SurfaceNeed& need, bool original_vehicle_lights) {
    return original_vehicle_lights ? need.mapped : need.quad;
}

bool moving_light(const model::Light& l) {
    return l.group != model::LightGroup::Standard || l.flash.rate_hz > 0 || l.states != 7;
}

float polygon_span(const model::LitPolygon& poly) {
    if (poly.points.size() < 3) return 0;
    Vec3 lo = poly.points.front(), hi = lo;
    for (Vec3 p : poly.points) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    return std::max({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
}

// A station can put the ceiling and every bay door on one switch. Their
// centroid is not a headlamp and must not throw a hotspot across the floor.
bool area_wash(const model::Light& l) {
    if (l.group != model::LightGroup::Head || l.glow || l.corona) return false;
    return std::any_of(l.polygons.begin(), l.polygons.end(), [](const model::LitPolygon& p) {
        return p.blend != model::PolygonBlend::Darken && polygon_span(p) > 3 * kUnitsPerMetre;
    });
}

enum class PolygonPass { Lens, Brighten, Darken };

bool is_traffic_light(model::LightGroup group) {
    return group == model::LightGroup::TrafficGreen || group == model::LightGroup::TrafficYellow ||
           group == model::LightGroup::TrafficRed;
}

PolygonPass polygon_pass(const model::LitPolygon& poly, model::LightGroup group, bool scenery) {
    if (poly.blend == model::PolygonBlend::Darken) return PolygonPass::Darken;
    if (group == model::LightGroup::Blue) return PolygonPass::Lens;
    // Traffic light polygons brighten a painted lens underneath (often with a neutral grey/white
    // colour or over an arrow/pedestrian mask), so additive emission would wash them out to white.
    if (is_traffic_light(group)) return PolygonPass::Brighten;
    // Small, flat panels are the luminous faces themselves (e.g. taxiway
    // markers). A window, lightmap or stage wash should retain surface detail.
    if (scenery && poly.blend == model::PolygonBlend::Brighten && poly.texture.empty() &&
        polygon_span(poly) <= kUnitsPerMetre) {
        return PolygonPass::Lens;
    }
    return PolygonPass::Brighten;
}

// Airfield markers have a flat light outline at the rim of a shallow pointed
// cap. Fit that outline to the actual tip, not through it. Reject side faces,
// recessed outlines and tips outside the ring.
bool covers_peak(std::span<const Vec3> ring, Vec3 tip) {
    if (ring.size() < 5) return false;
    float winding = 0;
    for (std::size_t i = 0; i < ring.size(); ++i) {
        const Vec3 a = ring[i], b = ring[(i + 1) % ring.size()];
        if (std::abs(a.z - ring.front().z) > 1 || tip.z <= a.z || tip.z - a.z > 0.1f * kUnitsPerMetre) {
            return false;
        }
        const float side = cross(a - tip, b - tip).z;
        if (std::abs(side) < 1e-4f || winding * side < 0) return false;
        winding = side;
    }
    return true;
}

constexpr const char* kGlowName = "__glow"; // made here, not loaded

// The corona and the far ground glow of lights a sidecar adds: a round white spot.
model::Image glow_image(std::uint32_t size, bool corona) {
    model::Image out{size, size, std::vector<std::uint8_t>(std::size_t{size} * size * 4)};
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size) * 2 - 1;
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size) * 2 - 1;
            const float d = std::sqrt(u * u + v * v);
            const float soft = std::max(1 - d, 0.0f);
            const float level = corona
                                    ? std::min(1.0f, 0.55f * soft * soft + (d < 0.22f ? 1 - d / 0.22f : 0.0f))
                                    : soft * soft;
            const auto byte = static_cast<std::uint8_t>(level * 255 + 0.5f);
            std::uint8_t* p = out.rgba.data() + (std::size_t{y} * size + x) * 4;
            p[0] = p[1] = p[2] = corona ? 255 : byte;
            p[3] = corona ? byte : 255;
        }
    }
    return out;
}

std::uint32_t rgba8(const model::Color8& c) {
    return std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | 0xff000000u;
}

Vec3 linear_hue(const model::Color8& c) {
    const Vec3 t{linear(c.r), linear(c.g), linear(c.b)};
    const float top = std::max({t.x, t.y, t.z, 1e-3f});
    return {t.x / top, t.y / top, t.z / top};
}

std::uint32_t shape_code(model::LightShape shape) {
    return shape == model::LightShape::Wide ? 1u : shape == model::LightShape::Linear ? 2u : 0u;
}

// Direction and cone of a surface light of one of the preset shapes.
void set_shape(Candidate& c, model::LightShape shape, const Vec3& direction, float cone_degrees) {
    const float length =
        std::sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
    const Vec3 d = length > 1e-3f ? Vec3{direction.x / length, direction.y / length, direction.z / length}
                                  : Vec3{1, 0, 0};
    c.light.direction[0] = d.x;
    c.light.direction[1] = d.y;
    c.light.direction[2] = d.z;
    c.shape = shape_code(shape);
    c.light.cone_cos = shape == model::LightShape::Round
                           ? std::cos(std::clamp(cone_degrees, 2.0f, 89.0f) * std::numbers::pi_v<float> / 180)
                           : -2.0f;
    c.beam = false; // it has its place
}

} // namespace

float flash_level(const model::Flash& flash, float t, float frame_time) {
    const float rate = quantized_rate(flash.rate_hz);
    if (rate <= 0) {
        return 1;
    }
    const float s = std::sin(kTau * (rate * t + flash.phase));
    // So that no flash is shorter than a frame.
    const float threshold =
        std::min(flash.threshold, std::cos(std::numbers::pi_v<float> * rate * frame_time));
    return s <= threshold ? 0.0f : flash.full ? 1.0f : s;
}

LightLibrary::LightLibrary() {
    static std::atomic<std::uint64_t> next{1};
    id_ = next.fetch_add(1, std::memory_order_relaxed);
}

std::uint32_t LightLibrary::texture(LightTextureKind kind, const std::string& name,
                                    const LightTextureSource& source) {
    const bool corona = kind == LightTextureKind::Corona;
    auto& layers = corona ? corona_layers_ : lightmap_layers_;
    auto& images = corona ? corona_images_ : lightmap_images_;
    if (const auto it = layers.find(name); it != layers.end()) {
        return it->second;
    }
    std::uint32_t layer = kNoLightTexture;
    model::Image made;
    if (name == kGlowName) {
        made = glow_image(corona ? kCoronaTextureSize : kLightmapTextureSize, corona);
    }
    const model::Image* image = name == kGlowName ? &made : source ? source(kind, name) : nullptr;
    if (image && image->width > 0 && image->height > 0 &&
        image->rgba.size() >= std::size_t{image->width} * image->height * 4 &&
        images.size() < (corona ? kCoronaTextureLayers : kLightmapTextureLayers)) {
        layer = static_cast<std::uint32_t>(images.size());
        images.push_back(resize(*image, corona ? kCoronaTextureSize : kLightmapTextureSize));
    }
    layers.emplace(name, layer);
    return layer;
}

std::optional<Vec3> emergency_shadow_origin(std::span<const Vec3> lamps) {
    // Start from the biggest group of lamps within reach of one another, so that one stray lamp
    // never decides (two lamps far apart: the first).
    std::vector<bool> kept(lamps.size(), false);
    std::size_t best = 0, best_count = 0;
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        std::size_t count = 0;
        for (const Vec3& other : lamps) {
            count += lamp_in_shadow_reach(other, lamps[i]) ? 1 : 0;
        }
        if (count > best_count) {
            best = i;
            best_count = count;
        }
    }
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        kept[i] = lamp_in_shadow_reach(lamps[i], lamps[best]);
    }
    for (;;) {
        float x = 0, y = 0, top = -1e30f;
        std::uint32_t n = 0;
        for (std::size_t i = 0; i < lamps.size(); ++i) {
            if (kept[i]) {
                x += lamps[i].x;
                y += lamps[i].y;
                top = std::max(top, lamps[i].z);
                ++n;
            }
        }
        if (n == 0) {
            return std::nullopt;
        }
        const Vec3 origin{x / static_cast<float>(n), y / static_cast<float>(n), top + 10};
        // The farthest lamp out of reach goes first: the mean moves back to the vehicle.
        std::size_t far = lamps.size();
        float far_distance = kShadowReach * kShadowReach;
        for (std::size_t i = 0; i < lamps.size(); ++i) {
            const float dx = lamps[i].x - origin.x, dy = lamps[i].y - origin.y;
            if (kept[i] && dx * dx + dy * dy > far_distance) {
                far = i;
                far_distance = dx * dx + dy * dy;
            }
        }
        if (far == lamps.size()) {
            return origin;
        }
        kept[far] = false;
    }
}

std::optional<std::uint32_t> LightLibrary::add(std::span<const PlacedLights> parts, const Aabb& bounds,
                                               const LightTextureSource& textures,
                                               const model::LightSetup* setup, LightFixture fixture) {
    const bool scenery = fixture.scenery;
    struct Source {
        const model::Light* light;
        const Mat4* transform;
        std::uint32_t corona_layer;
        Vec3 position;
        int setup = -1;  // the sidecar light that takes it over or makes it
        int beacon = -1; // the beacon it is
        bool synthetic = false;
        std::string attachment{};
        bool default_enabled = true;
    };
    if (setup && setup->empty() && setup->lights.empty()) {
        setup = nullptr;
    }
    static const Mat4 identity{};
    std::vector<Source> sources;
    std::deque<model::Light> made; // lights the sidecar adds or changes; pointers to them are kept
    std::vector<bool> taken;       // sidecar lights that found a legacy light
    std::unordered_map<std::uint32_t, std::uint32_t> of_id; // lamps seen with each legacy id
    if (setup) {
        taken.assign(setup->lights.size(), false);
    }
    // Where the sidecar moves the next lamp of `id`, if it does.
    const auto moved = [&](std::uint32_t id) -> const model::LightMove* {
        if (!setup || setup->moves.empty()) {
            return nullptr;
        }
        const std::uint32_t index = of_id[id]++;
        const model::LightMove* found = nullptr;
        for (const model::LightMove& m : setup->moves) {
            if (m.legacy == id && (!m.index || *m.index == index)) {
                found = &m;
            }
        }
        return found;
    };
    const auto taking = [&](std::uint32_t id) {
        for (std::size_t i = 0; setup && i < setup->lights.size(); ++i) {
            const auto& ids = setup->lights[i].legacy;
            if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    for (const PlacedLights& part : parts) {
        if (!part.lights) {
            continue;
        }
        for (const model::Light& l : *part.lights) {
            Source s{&l, &part.transform, kNoLightTexture, transform_point(part.transform, l.position)};
            s.attachment = part.attachment;
            s.default_enabled = part.default_enabled;
            s.setup = taking(l.id);
            const model::LightMove* move = moved(l.id);
            if (s.setup < 0 && setup &&
                std::find(setup->hidden.begin(), setup->hidden.end(), l.id) != setup->hidden.end()) {
                continue;
            }
            const model::SetupLight* over =
                s.setup >= 0 ? &setup->lights[static_cast<std::size_t>(s.setup)] : nullptr;
            const bool first = over && !taken[static_cast<std::size_t>(s.setup)];
            // A lamp the sidecar reshapes: a copy of it in the vehicle's space.
            if (move || (over && (!over->polygons.empty() || over->glow))) {
                model::Light& copy = made.emplace_back(l);
                for (model::LitPolygon& polygon : copy.polygons) {
                    for (Vec3& p : polygon.points) {
                        p = transform_point(part.transform, p);
                    }
                }
                if (copy.glow) {
                    for (Vec3& p : copy.glow->corners) {
                        p = transform_point(part.transform, p);
                    }
                }
                copy.position = move ? move->position : s.position;
                if (over && !over->polygons.empty()) {
                    copy.polygons = first ? over->polygons : std::vector<model::LitPolygon>{};
                }
                if (over && over->glow) {
                    copy.glow = first ? over->glow : std::nullopt;
                }
                s.light = &copy;
                s.transform = &identity;
                s.position = copy.position;
            }
            const model::Corona* corona = l.corona ? &*l.corona : nullptr;
            if (over) {
                taken[static_cast<std::size_t>(s.setup)] = true;
                // A corona without a texture only resizes the lamp's own.
                corona = over->corona && !over->corona->texture.empty() ? &*over->corona : corona;
            }
            if (corona) {
                s.corona_layer = texture(LightTextureKind::Corona, corona->texture, textures);
            }
            if (s.corona_layer != kNoLightTexture || !s.light->polygons.empty() || s.light->glow ||
                s.setup >= 0) {
                sources.push_back(s);
            }
        }
    }
    // What the sidecar adds: lights with a place of their own, and the beacons.
    const auto synthetic = [&](const Vec3& position, const std::optional<model::Corona>& corona, int light,
                               int beacon, const std::string& attachment, bool default_enabled) {
        model::Light& l = made.emplace_back();
        l.id = 0xffffffffu;
        l.group = model::LightGroup::Blue;
        l.position = position;
        if (light >= 0) {
            l.polygons = setup->lights[static_cast<std::size_t>(light)].polygons;
            l.glow = setup->lights[static_cast<std::size_t>(light)].glow;
        }
        Source s{&l, &identity, kNoLightTexture, position, light, beacon, true, attachment, default_enabled};
        if (corona && !corona->texture.empty()) {
            s.corona_layer = texture(LightTextureKind::Corona, corona->texture, textures);
            l.corona = *corona;
        }
        if (s.corona_layer == kNoLightTexture) {
            s.corona_layer = texture(LightTextureKind::Corona, kGlowName, textures);
            l.corona = model::Corona{};
            l.corona->texture = kGlowName;
            l.corona->size = corona ? corona->size : beacon >= 0 ? 44.0f : 30.0f;
        }
        sources.push_back(s);
    };
    if (setup) {
        for (std::size_t i = 0; i < setup->lights.size(); ++i) {
            if (!taken[i] && setup->lights[i].position) {
                synthetic(*setup->lights[i].position, setup->lights[i].corona, static_cast<int>(i), -1,
                          setup->lights[i].attachment, setup->lights[i].default_enabled);
            }
        }
        for (std::size_t i = 0; i < std::min<std::size_t>(setup->beacons.size(), kMaxBeacons); ++i) {
            synthetic(setup->beacons[i].position, setup->beacons[i].corona, -1, static_cast<int>(i),
                      setup->beacons[i].attachment, setup->beacons[i].default_enabled);
        }
    }
    if (sources.empty()) {
        return std::nullopt;
    }
    // Coronas first: the corona draw takes the first corona_count records.
    std::stable_partition(sources.begin(), sources.end(),
                          [](const Source& s) { return s.corona_layer != kNoLightTexture; });

    LightSetRange set;
    set.body = bounds;
    set.first_record = static_cast<std::uint32_t>(records_.size());
    set.record_count = static_cast<std::uint32_t>(sources.size());
    Aabb reach{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    const auto extend = [&](const Vec3& p, float r) {
        reach.min = {std::min(reach.min.x, p.x - r), std::min(reach.min.y, p.y - r),
                     std::min(reach.min.z, p.z - r)};
        reach.max = {std::max(reach.max.x, p.x + r), std::max(reach.max.y, p.y + r),
                     std::max(reach.max.z, p.z + r)};
    };
    // The sidecar's groups: a bit each, rules by priority (equal: the later name first).
    std::vector<std::size_t> order;
    // A qualified switch reuses the ordinary group's rule and priority, restricted
    // to the lights of one installation. Resolve it once when baking this set.
    std::vector<const model::MountedLightGroup*> paths;
    const auto mounted_bit = [&](std::size_t g, std::size_t index, bool beacon) {
        for (std::size_t i = 0; i < paths.size(); ++i) {
            const auto& p = *paths[i];
            if (p.group == set.group_names[g] &&
                (beacon ? p.first_beacon <= index && index < p.end_beacon
                        : p.first_light <= index && index < p.end_light))
                return 1u << (order.size() + i);
        }
        return 0u;
    };
    if (setup) {
        set.has_setup = true;
        set.sync = setup->sync;
        const std::size_t groups = std::min<std::size_t>(setup->groups.size(), 32);
        for (std::size_t g = 0; g < groups; ++g) {
            set.group_names.push_back(setup->groups[g].name);
            order.push_back(g);
            const auto& blue = setup->blue_switch;
            if (std::find(blue.begin(), blue.end(), setup->groups[g].name) != blue.end()) {
                set.blue_mask |= 1u << g;
            }
        }
        for (const auto& entry : setup->mounted_groups) {
            if (set.group_names.size() >= model::kMaxSetupGroups)
                break;
            if (std::ranges::find(set.group_names, entry.path) == set.group_names.end()) {
                paths.push_back(&entry);
                set.group_names.push_back(entry.path);
            }
        }
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const model::LightGroupDef &x = setup->groups[a], &y = setup->groups[b];
            return x.priority != y.priority ? x.priority > y.priority : x.name > y.name;
        });
        for (std::size_t i = 0; i < std::min<std::size_t>(setup->beacons.size(), kMaxBeacons); ++i) {
            const model::Beacon& b = setup->beacons[i];
            std::uint32_t mask = 0;
            for (const std::size_t g : order) {
                if (std::find(b.groups.begin(), b.groups.end(), set.group_names[g]) != b.groups.end()) {
                    mask |= (1u << g) | mounted_bit(g, i, true);
                }
            }
            set.beacons.push_back(b);
            set.beacon_masks.push_back(mask);
        }
    }
    const auto has = [](const std::vector<std::string>& list, const std::string& name) {
        return std::find(list.begin(), list.end(), name) != list.end();
    };
    std::vector<SurfaceNeed> needs; // per source
    for (const Source& s : sources) {
        const model::Light& l = *s.light;
        LightRecordGpu r;
        r.position[0] = s.position.x;
        r.position[1] = s.position.y;
        r.position[2] = s.position.z;
        if (s.corona_layer != kNoLightTexture) {
            r.corona_size = l.corona ? l.corona->size : 0;
            r.corona_layer = s.corona_layer;
            ++set.corona_count;
            extend(s.position, l.corona->size);
        }
        facing(s.position, bounds, r.facing, r.facing_weight);
        r.rate = quantized_rate(l.flash.rate_hz);
        r.phase = l.flash.phase;
        r.threshold = l.flash.threshold;
        r.flags = (l.flash.full ? 1u : 0u) | (static_cast<std::uint32_t>(l.group) << 4) |
                  (static_cast<std::uint32_t>(l.schedule) << 8);
        SurfaceNeed need;
        need.legacy = static_cast<std::uint16_t>(1u << static_cast<unsigned>(l.group));
        need.emergency = l.group == model::LightGroup::Blue || l.group == model::LightGroup::Special;
        if (setup) {
            const std::size_t first = rules_.size();
            // Hidden while a beacon that replaces it shows.
            for (std::size_t i = 0; !s.synthetic && i < set.beacons.size(); ++i) {
                const auto& ids = set.beacons[i].replaces;
                if (std::find(ids.begin(), ids.end(), l.id) == ids.end()) {
                    continue;
                }
                for (std::uint32_t g = 0; g < set.group_names.size(); ++g) {
                    if ((set.beacon_masks[i] >> g) & 1u) {
                        rules_.push_back({g | (5u << 8), 0, 0, 0});
                    }
                }
            }
            bool owned = s.synthetic;
            if (s.beacon >= 0) {
                const std::uint32_t mask = set.beacon_masks[static_cast<std::size_t>(s.beacon)];
                for (std::uint32_t g = 0; g < set.group_names.size(); ++g) {
                    if ((mask >> g) & 1u) {
                        rules_.push_back({g, 0, 0, 0});
                    }
                }
                need.mask = mask;
            } else if (s.setup >= 0) {
                const model::SetupLight& over = setup->lights[static_cast<std::size_t>(s.setup)];
                for (const std::size_t g : order) {
                    const model::LightGroupDef& group = setup->groups[g];
                    LightRuleGpu rule;
                    rule.what = static_cast<std::uint32_t>(g);
                    bool found = false;
                    for (const std::string& name : group.patterns) {
                        for (const model::StepPattern& pattern : setup->patterns) {
                            if (pattern.id != name || found) {
                                continue;
                            }
                            for (const model::PatternRow& row : pattern.rows) {
                                if (!has(row.lights, over.id)) {
                                    continue;
                                }
                                const std::uint32_t steps =
                                    std::clamp(pattern.steps, 1u, model::kMaxPatternSteps);
                                rule.what |= (static_cast<std::uint32_t>(row.wigwag) << 8) | (steps << 16);
                                rule.on_low = static_cast<std::uint32_t>(row.on);
                                rule.on_high = static_cast<std::uint32_t>(row.on >> 32);
                                rule.frequency = pattern_frequency(pattern.bpm, steps);
                                found = true;
                                break;
                            }
                        }
                    }
                    if (found || has(group.lights, over.id)) {
                        rules_.push_back(rule);
                        need.mask |= 1u << g;
                        if (const auto bit = mounted_bit(g, static_cast<std::size_t>(s.setup), false)) {
                            // Only the low byte selects the group. Preserve pattern and wig-wag data.
                            rule.what = (rule.what & ~255u) | static_cast<unsigned>(std::countr_zero(bit));
                            rules_.push_back(rule);
                            need.mask |= bit;
                        }
                        // An emergency lamp that a group drives is dark unless a group lights it;
                        // head, tail and blinker lamps keep their normal switch besides.
                        owned = owned || need.emergency;
                    }
                }
                need.emergency = need.emergency || need.mask != 0;
            }
            r.rules = static_cast<std::uint32_t>(first) |
                      (static_cast<std::uint32_t>(std::min<std::size_t>(rules_.size() - first, 4095)) << 20);
            if (owned) {
                r.flags |= kRecordOwned;
                need.legacy = 0;
            }
            if (s.setup >= 0) {
                const model::SetupLight& over = setup->lights[static_cast<std::size_t>(s.setup)];
                if (over.flash) {
                    r.rate = quantized_rate(over.flash->rate_hz);
                    r.phase = over.flash->phase;
                    r.threshold = over.flash->threshold;
                    r.flags = (r.flags & ~kRecordFull) | (over.flash->full ? kRecordFull : 0u);
                }
                if (over.corona && s.corona_layer != kNoLightTexture) {
                    r.corona_size = over.corona->size;
                }
                if (over.source == model::LightSource::Halogen) {
                    const auto unorm = [](float seconds) {
                        return static_cast<std::uint32_t>(std::clamp(seconds / 2, 0.0f, 1.0f) * 65535 + 0.5f);
                    };
                    r.smooth = unorm(over.rise) | (unorm(over.fall) << 16);
                }
                if (l.corona && l.corona->texture == kGlowName) {
                    r.tint = rgba8(over.color.value_or(model::Color8{40, 90, 255, 255}));
                }
                if (s.synthetic && over.direction) {
                    const Vec3 d = *over.direction;
                    const float length = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                    if (length > 1e-3f) {
                        r.facing[0] = d.x / length;
                        r.facing[1] = d.y / length;
                        r.facing[2] = d.z / length;
                        r.facing_weight = 1;
                    }
                }
            }
            if (s.beacon >= 0) {
                const model::Beacon& b = set.beacons[static_cast<std::size_t>(s.beacon)];
                const int beams = std::clamp(b.beams, 1, model::kMaxBeams);
                r.facing_weight = 0;
                r.rate = 0;
                r.phase = static_cast<float>(s.beacon + 16 * beams);
                r.threshold = std::cos(std::clamp(b.cone, 2.0f, 89.0f) * std::numbers::pi_v<float> / 180);
                r.flags |= kRecordBeacon | kRecordFull;
                if (l.corona && l.corona->texture == kGlowName) {
                    r.tint = rgba8(b.color);
                }
            }
        }
        needs.push_back(need);
        if (setup && !setup->surfaces.empty() && (s.setup >= 0 || s.beacon >= 0)) {
            const auto& id = s.setup >= 0 ? setup->lights[static_cast<std::size_t>(s.setup)].id
                                          : set.beacons[static_cast<std::size_t>(s.beacon)].id;
            set.linked_records.emplace_back(id, static_cast<std::uint32_t>(records_.size()));
        }
        records_.push_back(r);
        set.ids.push_back(l.id);
        if (l.states != 7 || !set.record_states.empty()) {
            set.record_states.resize(set.ids.size() - 1, 7);
            set.record_states.push_back(l.states);
        }
        if (!s.attachment.empty() || !set.record_attachments.empty()) {
            if (set.record_attachments.empty()) {
                set.record_attachments.resize(set.ids.size() - 1);
                set.record_default_enabled.resize(set.ids.size() - 1, 1);
            }
            set.record_attachments.push_back(s.attachment);
            set.record_default_enabled.push_back(s.default_enabled ? 1 : 0);
        }
        if (s.synthetic) {
            continue;
        }
        set.groups |= static_cast<std::uint16_t>(1u << static_cast<unsigned>(l.group));
        set.always_lit = set.always_lit || (l.group == model::LightGroup::Standard &&
                                            l.schedule == model::LightSchedule::Always);
    }

    std::vector<Vec2> uvs;
    std::vector<Vec3> points, projected;
    const std::uint32_t glow_layer =
        std::any_of(sources.begin(), sources.end(),
                    [](const Source& s) {
                        return std::any_of(
                            s.light->polygons.begin(), s.light->polygons.end(),
                            [](const auto& p) { return p.blend == model::PolygonBlend::Glow; });
                    })
            ? texture(LightTextureKind::PolygonGlow, "litpolygon_glow.tga", textures)
            : kNoLightTexture;
    // A light head's own model takes the place of the lit polygons of the lamps it follows
    // (presentation.md "Emissive surfaces from glTF models"); their coronas stay.
    const auto modelled = [&](const Source& s) {
        return s.setup >= 0 &&
               std::any_of(setup->surfaces.begin(), setup->surfaces.end(), [&](const model::GlowSurface& g) {
                   return !g.model.empty() && g.light == setup->lights[static_cast<std::size_t>(s.setup)].id;
               });
    };
    const auto polygons = [&](PolygonPass pass) {
        for (std::size_t i = 0; i < sources.size(); ++i) {
            const Source& s = sources[i];
            if (s.light->polygons.empty() || modelled(s)) {
                continue;
            }
            for (const model::LitPolygon& poly : s.light->polygons) {
                if (poly.points.size() < 3 || polygon_pass(poly, s.light->group, scenery) != pass) {
                    continue;
                }
                points.clear();
                for (const Vec3& p : poly.points) {
                    points.push_back(transform_point(*s.transform, p));
                    extend(points.back(), 0);
                }
                std::uint32_t layer = kNoLightTexture;
                if (poly.blend == model::PolygonBlend::Glow) {
                    layer = glow_layer;
                } else if (!poly.texture.empty()) {
                    layer = texture(LightTextureKind::Lightmap, poly.texture, textures);
                }
                const std::uint32_t light = set.first_record + static_cast<std::uint32_t>(i);
                if (pass == PolygonPass::Lens && scenery && fixture.peak && s.light->corona &&
                    s.light->group != model::LightGroup::Blue && layer == kNoLightTexture &&
                    covers_peak(points, *fixture.peak)) {
                    extend(*fixture.peak, 0);
                    for (std::size_t j = 0; j < points.size(); ++j) {
                        for (Vec3 p : {*fixture.peak, points[j], points[(j + 1) % points.size()]}) {
                            vertices_.push_back(vertex(p, light, poly.color, 0, 0, layer));
                        }
                    }
                    continue;
                }
                polygon_uvs(points, uvs);
                polygon_triangles(points, projected, [&](std::size_t v) {
                    vertices_.push_back(vertex(points[v], light, poly.color, uvs[v].x, uvs[v].y, layer));
                });
            }
        }
    };
    set.brighten_first = static_cast<std::uint32_t>(vertices_.size());
    polygons(PolygonPass::Lens);
    set.emissive_count = static_cast<std::uint32_t>(vertices_.size()) - set.brighten_first;
    polygons(PolygonPass::Brighten);
    set.brighten_count = static_cast<std::uint32_t>(vertices_.size()) - set.brighten_first;
    if (scenery) set.wash_count = set.brighten_count - set.emissive_count;
    set.darken_first = static_cast<std::uint32_t>(vertices_.size());
    polygons(PolygonPass::Darken);
    set.darken_count = static_cast<std::uint32_t>(vertices_.size()) - set.darken_first;

    // Radiation quads: corners to the image's top right, top left, bottom left, bottom right,
    // split from the first corner to the third. So the bright tip of headlight.tga is at the lamp.
    set.glow_first = static_cast<std::uint32_t>(vertices_.size());
    static constexpr float kCornerUv[4][2] = {{1, 0}, {0, 0}, {0, 1}, {1, 1}};
    // Static lamps first (glow_kept), then headlights (glow_head), then the rest.
    const auto glow_pass = [](const model::Light& l) -> std::size_t {
        return !moving_light(l) ? 0 : l.group == model::LightGroup::Head ? 1 : 2;
    };
    for (std::size_t pass = 0; pass < 3 * sources.size(); ++pass) {
        const std::size_t i = pass % sources.size();
        const Source& s = sources[i];
        const auto written = static_cast<std::uint32_t>(vertices_.size()) - set.glow_first;
        if (pass == sources.size()) {
            set.glow_kept = written;
        } else if (pass == 2 * sources.size()) {
            set.glow_head = written - set.glow_kept;
        }
        if (!s.light->glow || glow_pass(*s.light) != pass / sources.size()) {
            continue;
        }
        const model::GroundGlow& g = *s.light->glow;
        const std::uint32_t layer = texture(LightTextureKind::Lightmap, g.texture, textures);
        if (layer == kNoLightTexture) {
            continue;
        }
        Vec3 corner[4];
        for (std::size_t c = 0; c < 4; ++c) {
            corner[c] = transform_point(*s.transform, g.corners[c]);
            extend(corner[c], 0);
        }
        const std::uint32_t light = set.first_record + static_cast<std::uint32_t>(i);
        for (const int c : {0, 1, 2, 0, 2, 3}) {
            vertices_.push_back(vertex(corner[c], light, g.color, kCornerUv[c][0], kCornerUv[c][1], layer));
        }
    }
    set.glow_count = static_cast<std::uint32_t>(vertices_.size()) - set.glow_first;

    // The better look's lights: from the radiation quad where there is one (its colour, reach and
    // direction), else from the lit polygons or the corona, all round.
    const auto candidate = [&](std::size_t i, bool fixed) {
        const Source& s = sources[i];
        const model::Light& l = *s.light;
        GroupLight group = group_light(l.group);
        // A window or a bare corona says little: weaker than a lamp with a radiation quad.
        if (fixed && !l.glow) {
            group.strength *= 0.45f;
        }
        Candidate c;
        c.light.record = set.first_record + static_cast<std::uint32_t>(i);
        // A light without a place of its own (at the object's origin) is where its polygons are.
        Vec3 at = s.position;
        c.placed = std::hypot(l.position.x, l.position.y, l.position.z) > 1;
        if (!c.placed && !l.polygons.empty()) {
            Vec3 sum{0, 0, 0};
            std::size_t n = 0;
            for (const model::LitPolygon& polygon : l.polygons) {
                for (const Vec3& p : polygon.points) {
                    const Vec3 q = transform_point(*s.transform, p);
                    sum = {sum.x + q.x, sum.y + q.y, sum.z + q.z};
                    ++n;
                }
            }
            if (n > 0) {
                const float k = 1.0f / static_cast<float>(n);
                at = {sum.x * k, sum.y * k, sum.z * k};
                c.placed = true;
            }
        }
        c.light.position[0] = at.x;
        c.light.position[1] = at.y;
        c.light.position[2] = at.z;
        Vec3 hue = group.color;
        const auto tint = [&](const model::Color8& color, const std::string& texture_name) {
            Vec3 t{linear(color.r), linear(color.g), linear(color.b)};
            if (!texture_name.empty()) {
                const std::uint32_t layer = texture(LightTextureKind::Lightmap, texture_name, textures);
                if (layer != kNoLightTexture) {
                    const Vec3 h = hue_of(lightmap_images_[layer]);
                    t = {t.x * h.x, t.y * h.y, t.z * h.z};
                }
            }
            const float top = std::max({t.x, t.y, t.z});
            // White or near black says nothing: the group's colour then.
            const bool white = std::min({t.x, t.y, t.z}) > 0.55f * top;
            if (top > 0.02f && !white) {
                hue = {t.x / top, t.y / top, t.z / top};
            }
        };
        float importance = group.weight;
        if (l.glow) {
            Vec3 corner[4], centre{0, 0, 0};
            for (std::size_t k = 0; k < 4; ++k) {
                corner[k] = transform_point(*s.transform, l.glow->corners[k]);
                centre = {centre.x + corner[k].x / 4, centre.y + corner[k].y / 4, centre.z + corner[k].z / 4};
            }
            float reach_to = 0, half = 0;
            for (const Vec3& p : corner) {
                reach_to = std::max(reach_to, std::hypot(p.x - at.x, p.y - at.y, p.z - at.z));
                half = std::max(half, std::hypot(p.x - centre.x, p.y - centre.y));
            }
            c.light.range = std::clamp(reach_to * 1.15f, 3 * kUnitsPerMetre, 25 * kUnitsPerMetre);
            // A quad away to one side of the lamp: the lamp points at it, slightly down.
            const Vec3 to{centre.x - at.x, centre.y - at.y, 0};
            const float length = std::hypot(to.x, to.y);
            // A headlight's often reaches back under the vehicle: ahead of the lamp is enough.
            const bool ahead = l.group == model::LightGroup::Head && at.x > -1 && to.x > 20;
            if ((length > 0.45f * half || ahead) && length > 1) {
                const float scale = 1.0f / std::sqrt(1.0f + 0.1f * 0.1f);
                c.light.direction[0] = to.x / length * scale;
                c.light.direction[1] = to.y / length * scale;
                c.light.direction[2] = -0.1f * scale;
                const float angle = std::atan2(half, length);
                c.light.cone_cos = std::cos(std::clamp(angle, 0.35f, 0.95f));
                c.beam = true;
                c.near_edge[0] = centre.x - to.x / length * half;
                c.near_edge[1] = centre.y - to.y / length * half;
                c.near_edge[2] = 30;
                c.aim[0] = centre.x;
                c.aim[1] = centre.y;
                c.aim_half = half;
            }
            tint(l.glow->color, l.glow->texture);
            // The original brightens by the quad's colour: a dim one is a weak lamp. Most are
            // about 100 of 255.
            if (fixed) {
                const float top = std::max({l.glow->color.r, l.glow->color.g, l.glow->color.b});
                group.strength *= std::clamp(top / 100.0f, 0.3f, 1.75f);
            }
        } else if (!l.polygons.empty()) {
            c.light.range = (fixed ? 4 : 5) * kUnitsPerMetre;
            tint(l.polygons.front().color, l.polygons.front().texture);
            importance *= 0.6f;
        } else {
            c.light.range = 3 * kUnitsPerMetre;
            importance *= 0.3f;
        }
        // A headlight has the colour its light's properties give it: modders choose it.
        const bool red = hue.x > 5 * hue.y && hue.x > 5 * hue.z; // not orange
        // The head group also holds the red tail lights: much weaker.
        if (l.group == model::LightGroup::Head && red) {
            group.strength = kTailLight;
            importance *= 0.3f;
        }
        c.light.color[0] = hue.x * group.strength;
        c.light.color[1] = hue.y * group.strength;
        c.light.color[2] = hue.z * group.strength;
        c.weight = importance * c.light.range / (10 * kUnitsPerMetre);
        const auto bits = [](float v) { return static_cast<std::uint64_t>(std::lround(v * 1024)) & 0xffff; };
        c.key = static_cast<std::uint64_t>(l.group) | (static_cast<std::uint64_t>(l.schedule) << 4);
        if (l.flash.rate_hz > 0) { // a steady lamp has no pattern to differ in
            c.key |= (std::uint64_t{l.flash.full} << 6) | (bits(l.flash.rate_hz) << 8) |
                     (bits(l.flash.phase) << 24) | (bits(l.flash.threshold) << 40);
        }
        return c;
    };
    // A sidecar light's surface light: the legacy one's, with what the sidecar says on top.
    const auto taken_over = [&](std::size_t i) {
        const Source& s = sources[i];
        const model::SetupLight& over = setup->lights[static_cast<std::size_t>(s.setup)];
        Candidate c;
        if (s.synthetic) {
            c.light.record = set.first_record + static_cast<std::uint32_t>(i);
            c.light.range = over.range.value_or(12 * kUnitsPerMetre);
            const Vec3 hue = linear_hue(over.color.value_or(model::Color8{40, 90, 255, 255}));
            const float strength = 1.1f * over.intensity.value_or(1.0f);
            c.light.color[0] = hue.x * strength;
            c.light.color[1] = hue.y * strength;
            c.light.color[2] = hue.z * strength;
        } else {
            c = candidate(i, false);
            if (over.range) {
                c.light.range = *over.range;
            }
            if (over.color || over.intensity) {
                Vec3 hue{c.light.color[0], c.light.color[1], c.light.color[2]};
                const float top = std::max({hue.x, hue.y, hue.z, 1e-6f});
                hue = over.color ? linear_hue(*over.color) : Vec3{hue.x / top, hue.y / top, hue.z / top};
                const float strength = over.intensity ? 1.1f * *over.intensity : top;
                c.light.color[0] = hue.x * strength;
                c.light.color[1] = hue.y * strength;
                c.light.color[2] = hue.z * strength;
            }
        }
        const Vec3 at =
            over.position.value_or(Vec3{c.light.position[0], c.light.position[1], c.light.position[2]});
        if (s.synthetic || over.position.has_value()) {
            c.light.position[0] = at.x;
            c.light.position[1] = at.y;
            c.light.position[2] = at.z;
            c.placed = true;
        }
        const LightRecordGpu& r = records_[set.first_record + i];
        const Vec3 out{r.facing[0], r.facing[1], r.facing[2]};
        const Vec3 aim = over.direction.value_or(
            c.light.cone_cos > -1.5f ? Vec3{c.light.direction[0], c.light.direction[1], c.light.direction[2]}
            : r.facing_weight > 0    ? out
                                     : Vec3{1, 0, 0});
        if (over.shape || s.synthetic) {
            const model::LightShape shape = over.shape.value_or(model::LightShape::Omni);
            if (shape == model::LightShape::Omni) {
                c.light.cone_cos = -2;
                c.beam = false;
            } else {
                set_shape(c, shape, aim, over.cone.value_or(40));
            }
        } else if (over.cone || over.direction) {
            set_shape(c, model::LightShape::Round, aim, over.cone.value_or(40));
        }
        c.weight = (needs[i].emergency ? 1.0f : 0.5f) *
                   std::max({c.light.color[0], c.light.color[1], c.light.color[2]}) * c.light.range /
                   (10 * kUnitsPerMetre);
        // Only lamps of one sidecar light merge.
        c.key = 0x100000000000000ull * static_cast<std::uint64_t>(1 + (s.setup % 255)) +
                static_cast<std::uint64_t>(s.setup);
        return c;
    };
    std::vector<Candidate> surface, lamps;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const Source& s = sources[i];
        const model::Light& l = *s.light;
        const std::uint32_t record = set.first_record + static_cast<std::uint32_t>(i);
        // Sidecar lights without a quad are new: they stay computed.
        needs[i].mapped = !s.synthetic && s.beacon < 0 && moving_light(l) &&
                          l.group != model::LightGroup::Head && l.group != model::LightGroup::Standard &&
                          (s.setup < 0 || l.glow.has_value());
        if (s.beacon >= 0) {
            const model::Beacon& b = set.beacons[static_cast<std::size_t>(s.beacon)];
            const int beams = std::clamp(b.beams, 1, model::kMaxBeams);
            const Vec3 hue = linear_hue(b.color);
            for (int k = 0; k < beams; ++k) {
                Candidate c;
                c.light.record = record;
                c.light.position[0] = b.position.x;
                c.light.position[1] = b.position.y;
                c.light.position[2] = b.position.z;
                c.light.range = b.range;
                const float strength = 1.1f * b.intensity;
                c.light.color[0] = hue.x * strength;
                c.light.color[1] = hue.y * strength;
                c.light.color[2] = hue.z * strength;
                const float a = kTau * static_cast<float>(k) / static_cast<float>(beams);
                const model::LightShape shape =
                    b.shape == model::LightShape::Omni ? model::LightShape::Round : b.shape;
                set_shape(c, shape, {std::cos(a), std::sin(a), -0.06f}, b.cone);
                c.beacon = 1;
                c.need = needs[i];
                c.weight = strength * c.light.range / (10 * kUnitsPerMetre);
                c.key = 0xff00000000000000ull + static_cast<std::uint64_t>(s.beacon) * 16 +
                        static_cast<std::uint64_t>(k);
                surface.push_back(c);
            }
        } else if (s.setup >= 0) {
            Candidate c = taken_over(i);
            c.need = needs[i];
            surface.push_back(c);
        } else if (scenery && area_wash(l)) {
            continue; // the lit polygon is already in the overlay pass
        } else if (moving_light(l)) {
            Candidate c = candidate(i, false);
            c.need = needs[i];
            surface.push_back(c);
        } else {
            Candidate c = candidate(i, true);
            c.light.cone_cos = -2; // a fixed lamp's quad says how far it reaches, not where it points
            c.need = needs[i];
            lamps.push_back(c);
        }
    }
    place_beams(surface, bounds);
    merge_surface_lights(surface, setup ? kMaxSetupSurfaceLights : kMaxSurfaceLights);
    set.surface_first = static_cast<std::uint32_t>(surfaces_.size());
    set.surface_count = static_cast<std::uint32_t>(surface.size());
    for (Candidate& c : surface) {
        // The shader's falloff is 1 / (d^2 + (range / 5)^2): the strength is what arrives a
        // quarter of the range away.
        const float intensity = 0.1025f * c.light.range * c.light.range;
        for (float& v : c.light.color) {
            v *= intensity;
        }
        const Vec3 p{c.light.position[0], c.light.position[1], c.light.position[2]};
        extend(p, c.light.range * 0.5f);
        c.light.record |= (c.shape << 24) | (c.beacon << 28);
        surfaces_.push_back(c.light);
        surface_weights_.push_back(c.weight);
        surface_needs_.push_back(c.need);
    }
    // The signal lamps' radiation quads as lights of their own (VehicleLights::Original): the
    // quad, taken as a parallelogram, puts its light map on whatever is under it.
    std::uint32_t quads_made = 0;
    for (std::size_t i = 0; i < sources.size() && quads_made < kMaxQuadLights; ++i) {
        const Source& s = sources[i];
        if (!needs[i].mapped || !s.light->glow) {
            continue;
        }
        const model::GroundGlow& g = *s.light->glow;
        const std::uint32_t layer = texture(LightTextureKind::Lightmap, g.texture, textures);
        if (layer == kNoLightTexture) {
            continue;
        }
        Vec3 p[4];
        for (std::size_t c = 0; c < 4; ++c) {
            p[c] = transform_point(*s.transform, g.corners[c]);
        }
        const Vec3 centre{(p[0].x + p[1].x + p[2].x + p[3].x) / 4, (p[0].y + p[1].y + p[2].y + p[3].y) / 4,
                          p[0].z};
        const float ux = (p[1].x - p[0].x + p[2].x - p[3].x) / 4, uy = (p[1].y - p[0].y + p[2].y - p[3].y) / 4;
        const float vx = (p[3].x - p[0].x + p[2].x - p[1].x) / 4, vy = (p[3].y - p[0].y + p[2].y - p[1].y) / 4;
        SurfaceLightGpu l;
        l.position[0] = centre.x;
        l.position[1] = centre.y;
        l.position[2] = centre.z;
        l.range = std::hypot(std::hypot(ux, uy) + std::hypot(vx, vy), std::abs(centre.z) + 64);
        l.direction[0] = -ux; // towards the image's right, as kCornerUv has it
        l.direction[1] = -uy;
        l.direction[2] = vx;
        l.cone_cos = vy;
        const std::uint32_t packed = std::uint32_t{g.color.r} | std::uint32_t{g.color.g} << 8 |
                                     std::uint32_t{g.color.b} << 16 | (layer + 64) << 24;
        l.color[0] = std::bit_cast<float>(packed);
        l.record = (set.first_record + static_cast<std::uint32_t>(i)) | (kQuadShape << 24);
        SurfaceNeed need = needs[i];
        need.mapped = false;
        need.quad = true;
        need.emergency = false; // no vehicle shadows: the quad says where its light falls
        surfaces_.push_back(l);
        surface_weights_.push_back(static_cast<float>(std::max({g.color.r, g.color.g, g.color.b})) / 255);
        surface_needs_.push_back(need);
        ++quads_made;
    }
    set.surface_count += quads_made;
    // Where the shadows of the emergency lamps are cast from: above the middle of the lamps that
    // are on the vehicle. A lamp placed far from it (a test light behind the car) is left out: it
    // would drag the point out of the vehicle, which then shadows itself, and the map is of no use
    // to it (cluster_expand.comp gives it no shadow).
    std::vector<Vec3> emergency;
    for (const Candidate& c : surface) {
        if (c.need.emergency) {
            emergency.push_back({c.light.position[0], c.light.position[1], c.light.position[2]});
        }
    }
    if (const auto origin = emergency_shadow_origin(emergency)) {
        set.has_emergency = true;
        set.shadow_origin = *origin;
    }
    // Far away a sidecar vehicle's lamps are only their glow on the ground.
    if (setup) {
        set.far_first = static_cast<std::uint32_t>(vertices_.size());
        const std::uint32_t layer = texture(LightTextureKind::Lightmap, kGlowName, textures);
        std::uint32_t quads = 0;
        for (const Candidate& c : surface) {
            if (!c.need.emergency || layer == kNoLightTexture || quads == 8) {
                continue;
            }
            ++quads;
            const float half = c.light.range * 0.3f;
            const float top = std::max({c.light.color[0], c.light.color[1], c.light.color[2], 1e-6f});
            const auto display = [&](float v) {
                return static_cast<std::uint8_t>(std::pow(std::clamp(v / top, 0.0f, 1.0f), 1 / 2.2f) * 140);
            };
            const model::Color8 color{display(c.light.color[0]), display(c.light.color[1]),
                                      display(c.light.color[2]), 255};
            const float x = c.light.position[0], y = c.light.position[1], z = bounds.min.z + 4;
            const Vec3 corner[4] = {{x - half, y + half, z},
                                    {x + half, y + half, z},
                                    {x + half, y - half, z},
                                    {x - half, y - half, z}};
            static constexpr float kUv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
            const std::uint32_t record = c.light.record & 0xffffffu;
            for (const int k : {0, 1, 2, 0, 2, 3}) {
                vertices_.push_back(vertex(corner[k], record, color, kUv[k][0], kUv[k][1], layer));
                extend(corner[k], 0);
            }
        }
        set.far_count = static_cast<std::uint32_t>(vertices_.size()) - set.far_first;
    }
    merge_surface_lights(lamps);
    set.static_first = static_cast<std::uint32_t>(surfaces_.size());
    set.static_count = static_cast<std::uint32_t>(lamps.size());
    for (Candidate& c : lamps) {
        // The shader's falloff is 1 / (d^2 + (range / 5)^2): the strength is what arrives a
        // quarter of the range away.
        const float intensity = 0.1025f * c.light.range * c.light.range;
        for (float& v : c.light.color) {
            v *= intensity;
        }
        surfaces_.push_back(c.light);
        surface_weights_.push_back(c.weight);
        surface_needs_.push_back(c.need);
    }
    set.lod_radius = 0.5f * std::hypot(bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y,
                                       bounds.max.z - bounds.min.z);

    if (reach.min.x <= reach.max.x) {
        set.center = {(reach.min.x + reach.max.x) * 0.5f, (reach.min.y + reach.max.y) * 0.5f,
                      (reach.min.z + reach.max.z) * 0.5f};
        const Vec3 d{reach.max.x - set.center.x, reach.max.y - set.center.y, reach.max.z - set.center.z};
        set.radius = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    }
    sets_.push_back(std::move(set));
    ++version_;
    return static_cast<std::uint32_t>(sets_.size() - 1);
}

void LightFrameBuilder::begin(const LightLibrary& library, const Frustum* frustum, double time,
                              double frame_time, bool night) {
    frame_.library = &library;
    frustum_ = frustum;
    double wrapped = std::fmod(time, double{kLightTimeWrap});
    wrapped += wrapped < 0 ? kLightTimeWrap : 0;
    time_ = time;
    frame_.time = static_cast<float>(wrapped);
    frame_.frame_time = static_cast<float>(frame_time);
    frame_.night = night;
    frame_.coronas = frame_.polygon_vertices = frame_.radiation_vertices = 0;
    frame_.objects.clear();
    frame_.draws.clear();
    frame_.blocks.clear();
    frame_.surface_lights.clear();
    frame_.shadow_candidates.clear();
    frame_.ray_candidates.clear();
    ray_lights_ = 0;
    frame_.beams = false;
    frame_.beacons_on = true;
    frame_.windows_replaced = false;
    frame_.original_vehicle_lights = false;
    casters_ = ShadowCasters::Sidecar;
    extra_.clear();
    surface_counts_.clear();
    focal_ = 0;
    scratch_.clear();
    pending_.clear();
}

void LightLibrary::night_lamps(std::uint32_t set, const Mat4& world, std::vector<SurfaceLightGpu>& out,
                               bool windows) const {
    if (set >= sets_.size()) {
        return;
    }
    const LightSetRange& range = sets_[set];
    const std::uint32_t seed = light_seed(world);
    for (std::uint32_t i = 0; i < range.static_count; ++i) {
        SurfaceLightGpu l = surfaces_[range.static_first + i];
        const std::uint32_t schedule = (records_[l.record].flags >> 8) & 3u;
        if (schedule == 2) { // at random: as light_level() in light_common.glsl
            if (!windows) {
                continue;
            }
            std::uint32_t h = seed ^ ((l.record - range.first_record) * 2654435761u);
            h = (h ^ (h >> 16)) * 2146121773u;
            if (((h >> 15) & 1u) != 0u) {
                continue;
            }
        }
        const Vec3 p = transform_point(world, Vec3{l.position[0], l.position[1], l.position[2]});
        l.position[0] = p.x;
        l.position[1] = p.y;
        l.position[2] = p.z;
        out.push_back(l);
    }
}

// CPU counterpart of light_common.glsl for the handful of lamps driving geometry.
// Use the actual baked records (including quantized frequencies and rule priority).
float linked_light_level(const LightFrame& frame, const LightObjectGpu& o, std::uint32_t record) {
    if (!frame.library || record >= frame.library->records().size() || record < o.first_record)
        return 0;
    const auto& r = frame.library->records()[record];
    const auto local = record - o.first_record;
    if (local < kMaxSwitchedLights && (o.disabled[local / 32] & (1u << (local % 32))))
        return 0;
    if ((r.flags & kRecordBeacon) && !frame.beacons_on)
        return 0;
    const auto clock = [&](float offset) {
        const float t = (frame.time + offset) * frame.flash_speed;
        return t - kLightTimeWrap * std::floor(t / kLightTimeWrap);
    };
    const auto flash = [&](float t) {
        return flash_level({r.rate, r.phase, r.threshold, (r.flags & kRecordFull) != 0}, t, frame.frame_time);
    };
    for (unsigned i = 0; i < (r.rules >> 20); ++i) {
        const auto& rule = frame.library->rules()[(r.rules & 0xfffffu) + i];
        if (!(o.mask & (1u << (rule.what & 31))))
            continue;
        const unsigned wig = (rule.what >> 8) & 15;
        if (wig == 5) {
            if (frame.beacons_on)
                return 0;
            continue;
        }
        if (wig) {
            const unsigned stops = (1u << (wig % 2 ? 8 : 9)) | (wig >= 3 ? 2u : 0u);
            if (o.groups & stops)
                break;
        }
        const unsigned steps = rule.what >> 16;
        const float t = clock(o.offset);
        if (!steps)
            return flash(t);
        const float rate = rule.frequency * static_cast<float>(steps);
        const float cycle = rule.frequency * t;
        const float at = (cycle - std::floor(cycle)) * static_cast<float>(steps);
        const unsigned step = std::min(static_cast<unsigned>(at), steps - 1);
        const auto lit = [&](unsigned back) {
            const unsigned n = (step + steps - back) % steps;
            return ((n < 32 ? rule.on_low : rule.on_high) & (1u << (n % 32))) != 0;
        };
        const bool on = lit(0) || (rate * frame.frame_time > 1 && lit(1));
        if (!r.smooth)
            return on ? 1.0f : 0.0f;
        unsigned back = 1;
        while (back < steps && lit(back) == on)
            ++back;
        if (back == steps)
            return on ? 1.0f : 0.0f;
        const float since = (at - static_cast<float>(step) + static_cast<float>(back - 1)) / rate;
        const auto duration = static_cast<float>(on ? r.smooth & 65535u : r.smooth >> 16) * (2.0f / 65535);
        const float fade = std::min(since / std::max(duration, 0.001f), 1.0f);
        return on ? fade : 1 - fade;
    }
    if (r.flags & kRecordOwned)
        return 0;
    const auto group = (r.flags >> 4) & 15u;
    if (group == 0) {
        const auto schedule = (r.flags >> 8) & 3u;
        if (schedule && !frame.night)
            return 0;
        if (schedule == 2) {
            auto h = o.seed ^ (local * 2654435761u);
            h = (h ^ (h >> 16)) * 2146121773u;
            if (frame.windows_replaced || ((h >> 15) & 1u))
                return 0;
        }
    } else if (!(o.groups & (1u << group))) {
        return 0;
    }
    return group < std::size(o.since) ? flash(clock(-o.since[group])) : 0;
}

const LightObjectGpu* LightFrameBuilder::add(std::uint32_t set, const Mat4& world,
                                             const LightSwitches& switches, bool baked) {
    if (!frame_.library || set >= frame_.library->set_count()) {
        return nullptr;
    }
    const LightSetRange& s = frame_.library->set(set);
    std::uint32_t mask = 0; // sidecar groups that are on
    if (s.sidecar()) {
        for (const std::string& name : switches.on_groups) {
            const auto it = std::find(s.group_names.begin(), s.group_names.end(), name);
            if (it != s.group_names.end()) {
                mask |= 1u << static_cast<unsigned>(it - s.group_names.begin());
            }
        }
        if (switches.groups & (1u << static_cast<unsigned>(model::LightGroup::Blue))) {
            mask |= s.blue_mask;
        }
    }
    // Nothing of it can be lit.
    if ((s.groups & switches.groups) == 0 && !s.always_lit && !(frame_.night && (s.groups & 1u)) &&
        mask == 0) {
        return nullptr;
    }
    const Vec3 middle = transform_point(world, s.center);
    bool culled = frustum_ && !sphere_visible(*frustum_, middle, s.radius);
    if (culled && s.linked_records.empty())
        return nullptr;
    LightObjectGpu o;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            o.rows[r][c] = world.m[r][c];
        }
    }
    o.seed = light_seed(world);
    o.baked = baked ? 1 : 0;
    o.groups = switches.groups;
    o.first_record = s.first_record;
    for (std::size_t g = 0; g < model::kLightGroupCount; ++g) {
        double t = std::fmod(switches.since[g], double{kLightTimeWrap});
        t += t < 0 ? kLightTimeWrap : 0;
        o.since[g] = static_cast<float>(t);
    }
    for (std::size_t i = 0; i < s.record_states.size() && i < kMaxSwitchedLights; ++i) {
        if (!(s.record_states[i] & switches.burn_state)) {
            o.disabled[i / 32] |= 1u << (i % 32);
        }
    }
    if (!switches.disabled.empty()) {
        const std::uint32_t n = std::min(s.record_count, kMaxSwitchedLights);
        for (std::uint32_t i = 0; i < n; ++i) {
            if (std::binary_search(switches.disabled.begin(), switches.disabled.end(), s.ids[i])) {
                o.disabled[i / 32] |= 1u << (i % 32);
            }
        }
    }
    if (!s.record_attachments.empty()) {
        const std::uint32_t n =
            std::min({s.record_count, kMaxSwitchedLights, static_cast<std::uint32_t>(s.record_attachments.size())});
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::string& att = s.record_attachments[i];
            if (att.empty()) {
                continue;
            }
            const bool off = std::find(switches.disabled_attachments.begin(), switches.disabled_attachments.end(),
                                       att) != switches.disabled_attachments.end();
            const bool on = !off && std::find(switches.enabled_attachments.begin(), switches.enabled_attachments.end(),
                                              att) != switches.enabled_attachments.end();
            const bool active = !off && (on || s.record_default_enabled[i] != 0);
            if (!active) {
                o.disabled[i / 32] |= 1u << (i % 32);
            }
        }
    }
    std::uint32_t surfaces = s.surface_count;
    bool far = false;
    if (focal_ > 0) { // small on screen: fewer lights
        const float away =
            std::max(std::hypot(middle.x - eye_.x, middle.y - eye_.y, middle.z - eye_.z), 1.0f);
        const float pixels = 2 * s.lod_radius * focal_ / away;
        culled = culled || (s.sidecar() && pixels < kCoronaLodNone);
        far = s.sidecar() && pixels < kSurfaceLodNone;
        surfaces = pixels < kSurfaceLodNone ? 0 : pixels < kSurfaceLodFew ? std::min(surfaces, 2u) : surfaces;
    }
    o.mask = mask;
    const bool synced = switches.sync == 2 || (switches.sync == 0 && s.sync);
    const double offset = !s.sidecar() || synced ? 0 : pattern_offset(switches.object);
    o.offset = static_cast<float>(offset);
    if (culled) {
        if (s.linked_records.empty())
            return nullptr;
        culled_ = o;
        return &culled_;
    }
    Extra extra;
    extra.id = switches.object;
    extra.at = middle;
    // Which of its surface lights may be lit, for the cull and the shadows.
    const std::vector<SurfaceNeed>& needs = frame_.library->surface_needs();
    const std::vector<float>& weights = frame_.library->surface_weights();
    const std::uint32_t legacy = switches.groups | (frame_.night ? 1u : 0u);
    bool emergency_lit = false;
    for (std::uint32_t i = 0; i < s.surface_count; ++i) {
        const SurfaceNeed& need = needs[s.surface_first + i];
        if (((need.mask & mask) == 0 && (need.legacy & legacy) == 0) ||
            replaced(need, frame_.original_vehicle_lights)) {
            continue;
        }
        emergency_lit = emergency_lit || need.emergency;
        if (i < surfaces) {
            extra.weight += weights[s.surface_first + i];
        }
    }
    const bool casts = casters_ == ShadowCasters::All || (casters_ == ShadowCasters::Sidecar && s.sidecar());
    if ((casts || ray_lights_) && s.has_emergency && emergency_lit && surfaces > 0) {
        extra.caster = casts;
        extra.ray = ray_lights_ != 0;
        extra.origin = transform_point(world, s.shadow_origin);
        extra.body = s.body;
    }
    if (s.sidecar()) {
        for (std::size_t i = 0; i < s.beacons.size() && i < kMaxBeacons; ++i) {
            const double t = (time_ + offset) * frame_.flash_speed;
            o.beacons[i] = beacon_angle(s.beacons[i], switches.beacon_controls, t, offset) *
                           std::numbers::pi_v<float> / 180;
            if (frame_.beacons_on && (s.beacon_masks[i] & mask) != 0) {
                frame_.beams = true;
            }
        }
    }
    surface_counts_.push_back(static_cast<std::uint8_t>(surfaces));
    extra_.push_back(extra);
    pending_.push_back({set, static_cast<std::uint32_t>(scratch_.size()), far});
    scratch_.push_back(o);
    return &scratch_.back();
}

void LightFrameBuilder::cull_weak() {
    const bool any = std::any_of(pending_.begin(), pending_.end(),
                                 [&](const Pending& p) { return frame_.library->set(p.set).sidecar(); });
    if (!any) {
        return;
    }
    // How much light there is around: per cell of the ground, in a small hash table.
    constexpr std::size_t kCells = 1024;
    cells_.assign(kCells, {~std::uint64_t{0}, 0.0f});
    const auto key = [](std::int64_t x, std::int64_t y) {
        return (static_cast<std::uint64_t>(x & 0x7fffffff) << 31) |
               static_cast<std::uint64_t>(y & 0x7fffffff);
    };
    const auto find = [&](std::uint64_t k) -> std::pair<std::uint64_t, float>* {
        std::size_t at = static_cast<std::size_t>((k * 0x9E3779B97F4A7C15ull) >> 54);
        for (std::size_t probe = 0; probe < 32; ++probe, at = (at + 1) % kCells) {
            if (cells_[at].first == k || cells_[at].first == ~std::uint64_t{0}) {
                cells_[at].first = k;
                return &cells_[at];
            }
        }
        return nullptr; // a very crowded table: the light is not counted
    };
    const auto cell = [](float v) { return static_cast<std::int64_t>(std::floor(v / kImportanceCell)); };
    for (const Extra& e : extra_) {
        if (auto* c = find(key(cell(e.at.x), cell(e.at.y)))) {
            c->second += e.weight;
        }
    }
    for (const Pending& p : pending_) {
        const LightSetRange& s = frame_.library->set(p.set);
        std::uint8_t& count = surface_counts_[p.object];
        if (!s.sidecar() || count == 0) {
            continue;
        }
        const Extra& e = extra_[p.object];
        float around = 0;
        for (std::int64_t dy = -1; dy <= 1; ++dy) {
            for (std::int64_t dx = -1; dx <= 1; ++dx) {
                if (auto* c = find(key(cell(e.at.x) + dx, cell(e.at.y) + dy))) {
                    around += c->second;
                }
            }
        }
        const float least = around * kImportanceShare;
        const LightObjectGpu& o = scratch_[p.object];
        std::uint32_t kept = 0;
        bool strongest = true;
        for (std::uint32_t i = 0; i < count; ++i) {
            const SurfaceNeed& need = frame_.library->surface_needs()[s.surface_first + i];
            if (((need.mask & o.mask) == 0 &&
                 (need.legacy & (o.groups | (frame_.night ? 1u : 0u))) == 0) ||
                replaced(need, frame_.original_vehicle_lights)) {
                continue;
            }
            // Sorted by weight at the bake, the strongest first.
            if (strongest || frame_.library->surface_weights()[s.surface_first + i] >= least) {
                kept = i + 1;
            }
            strongest = false;
        }
        count = static_cast<std::uint8_t>(kept);
    }
}

Vec2 ray_link(std::span<const RaySource> captured, RaySource current) {
    float best = 140.0f * 140.0f;
    Vec2 link{};
    for (std::size_t i = 0; i < captured.size(); ++i) {
        if (captured[i].id != current.id) continue;
        const auto d = current.origin - captured[i].origin;
        const float distance2 = dot(d, d);
        if (!(distance2 < best)) continue;
        best = distance2;
        const float t = std::clamp((best - 1600) / 18000, 0.0f, 1.0f);
        link = {static_cast<float>(i + 1), 1 - t * t * (3 - 2 * t)};
    }
    return link;
}

void LightFrameBuilder::set_shadow(std::uint32_t object, Vec3 origin, std::uint32_t slot) {
    if (object < frame_.objects.size()) {
        float* shadow = frame_.objects[object].shadow;
        shadow[0] = origin.x;
        shadow[1] = origin.y;
        shadow[2] = origin.z;
        shadow[3] = static_cast<float>(slot + 1);
    }
}

const LightFrame& LightFrameBuilder::end(std::uint8_t parts, bool enhanced, bool original_headlights) {
    frame_.original_headlights = enhanced && original_headlights;
    frame_.parts = parts;
    frame_.enhanced = enhanced;
    frame_.original_vehicle_lights = frame_.original_vehicle_lights && enhanced;
    if (enhanced) {
        cull_weak();
    }
    // Objects of one prototype together, for one instanced draw each.
    std::sort(pending_.begin(), pending_.end(), [](const Pending& a, const Pending& b) {
        return a.set != b.set ? a.set < b.set : a.far != b.far ? a.far < b.far : a.object < b.object;
    });
    for (const Pending& p : pending_) {
        const auto index = static_cast<std::uint32_t>(frame_.objects.size());
        frame_.objects.push_back(scratch_[p.object]);
        const bool far = p.far && enhanced;
        if (frame_.draws.empty() || frame_.draws.back().set != p.set || frame_.draws.back().far != far) {
            frame_.draws.push_back({p.set, index, 0, far});
        }
        ++frame_.draws.back().count;
        const LightSetRange& s = frame_.library->set(p.set);
        if (extra_[p.object].ray && enhanced && surface_counts_[p.object]) {
            const auto& e = extra_[p.object];
            frame_.ray_candidates.push_back({index, e.id, e.origin, e.body});
        }
        if (extra_[p.object].caster && enhanced) {
            frame_.shadow_candidates.push_back(
                {index, extra_[p.object].id, extra_[p.object].origin, extra_[p.object].body});
        }
        frame_.coronas += s.corona_count;
        frame_.polygon_vertices += s.brighten_count + s.darken_count;
        frame_.radiation_vertices +=
            enhanced ? s.glow_kept + (frame_.original_headlights ? s.glow_head : 0) + (far ? s.far_count : 0)
                     : s.glow_count;
        const std::uint32_t surfaces = enhanced ? surface_counts_[p.object] : 0;
        for (std::uint32_t i = 0; i < surfaces; ++i) {
            if (replaced(frame_.library->surface_needs()[s.surface_first + i],
                         frame_.original_vehicle_lights)) {
                continue;
            }
            frame_.surface_lights.push_back({index, s.surface_first + i});
        }
        for (std::uint32_t first = 0; first < s.corona_count; first += kLightBlock) {
            frame_.blocks.push_back(
                {index, s.first_record + first, std::min(kLightBlock, s.corona_count - first), 0});
        }
    }
    // Only selected vehicles expand their clustered-light bounds for diffuse returns.
    auto& candidates = frame_.ray_candidates;
    const auto count = std::min<std::size_t>(std::min(ray_lights_, kRayVehicles), candidates.size());
    const auto distance = [&](const ShadowCandidate& c) {
        const auto d = c.origin - ray_pivot_;
        return dot(d, d);
    };
    std::partial_sort(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(count),
                      candidates.end(), [&](const ShadowCandidate& a, const ShadowCandidate& b) {
                          return distance(a) < distance(b);
                      });
    candidates.resize(count);
    unsigned rank = 0;
    for (const auto& c : candidates) {
        auto& object = frame_.objects[c.object];
        object.ray_lamp = ++rank;
        object.shadow[0] = c.origin.x;
        object.shadow[1] = c.origin.y;
        object.shadow[2] = c.origin.z;
        object.shadow[3] = -1; // set_shadow can still supply an atlas tile
    }
    return frame_;
}

GroundGridShape ground_grid_shape(std::span<const LightObjectGpu> objects) {
    // A map's edge lamps may stand a little outside it: a few shared cells there cost nothing.
    constexpr float kSlack = 1.1f;
    GroundGridShape shape;
    if (objects.empty()) {
        return shape;
    }
    float low[2] = {objects[0].rows[0][3], objects[0].rows[1][3]}, high[2] = {low[0], low[1]};
    for (const LightObjectGpu& o : objects) {
        for (int axis = 0; axis < 2; ++axis) {
            low[axis] = std::min(low[axis], o.rows[axis][3]);
            high[axis] = std::max(high[axis], o.rows[axis][3]);
        }
    }
    const auto fits = [&](const GroundGridShape& s) {
        const auto cell = static_cast<float>(1u << s.cell_log2) * kSlack;
        return high[0] - low[0] <= static_cast<float>(s.across()) * cell &&
               high[1] - low[1] <= static_cast<float>(s.down()) * cell;
    };
    while (!fits(shape) && shape.cell_log2 < 12) {
        const auto cell = static_cast<float>(1u << (shape.cell_log2 + 1)) * kSlack;
        const auto sides = [&](float extent) { return extent <= 256.0f * cell ? 8u : 9u; };
        shape = {sides(high[0] - low[0]), sides(high[1] - low[1]), shape.cell_log2 + 1};
    }
    return shape;
}

} // namespace oe::render

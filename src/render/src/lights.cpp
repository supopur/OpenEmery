#include "oe/render/lights.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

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
                    const float u = (static_cast<float>(x) + (static_cast<float>(i) + 0.5f) / static_cast<float>(taps_x)) * sx - 0.5f;
                    const float v = (static_cast<float>(y) + (static_cast<float>(j) + 0.5f) / static_cast<float>(taps_y)) * sy - 0.5f;
                    const float cu = std::clamp(u, 0.0f, static_cast<float>(src.width - 1));
                    const float cv = std::clamp(v, 0.0f, static_cast<float>(src.height - 1));
                    const auto x0 = static_cast<std::uint32_t>(cu), y0 = static_cast<std::uint32_t>(cv);
                    const std::uint32_t x1 = std::min(x0 + 1, src.width - 1), y1 = std::min(y0 + 1, src.height - 1);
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
    case G::Blue: return {1.1f, {0.05f, 0.18f, 1.0f}, 1.0f};
    case G::Head: return {0.8f, {1.0f, 0.93f, 0.82f}, 0.95f};
    case G::Special: return {0.8f, {1.0f, 0.75f, 0.4f}, 0.7f};
    case G::Brake: return {0.35f, {1.0f, 0.04f, 0.02f}, 0.3f};
    case G::BlinkerLeft:
    case G::BlinkerRight: return {0.45f, {1.0f, 0.4f, 0.02f}, 0.4f};
    case G::TrafficRed: return {0.4f, {1.0f, 0.04f, 0.02f}, 0.35f};
    case G::TrafficYellow: return {0.4f, {1.0f, 0.55f, 0.02f}, 0.35f};
    case G::TrafficGreen: return {0.4f, {0.05f, 1.0f, 0.3f}, 0.35f};
    case G::Standard: break;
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
    float weight = 0;     // importance
    bool beam = false;    // points away from its lamp (a radiation quad to one side of it)
    bool placed = true;   // false: the file gives the beam no place of its own
    float near_edge[3] = {}; // of a beam without a place: where its quad starts
};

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
}

// Legacy vehicles store the headlights' beam as a radiation quad at the vehicle's centre, on the
// ground, and the lamps as separate coronas in front. A light from the centre would light nothing
// (it would lie in the road), so the beam goes to its lamps, and replaces their own lights.
void place_beams(std::vector<Candidate>& lights) {
    for (std::size_t i = 0; i < lights.size(); ++i) {
        if (!lights[i].beam) {
            continue;
        }
        const std::uint64_t key = lights[i].key;
        const float dx = lights[i].light.direction[0], dy = lights[i].light.direction[1];
        float sum[3] = {};
        std::uint32_t lamps = 0;
        for (std::size_t j = 0; j < lights.size();) {
            const Candidate& c = lights[j];
            const float* at = c.light.position;
            if (j != i && !c.beam && c.key == key && at[0] * dx + at[1] * dy > 0) { // on the beam's side
                for (int k = 0; k < 3; ++k) {
                    sum[k] += at[k];
                }
                ++lamps;
                lights.erase(lights.begin() + static_cast<std::ptrdiff_t>(j));
                i -= j < i ? 1 : 0;
            } else {
                ++j;
            }
        }
        if (!lights[i].placed) {
            for (int k = 0; k < 3; ++k) {
                lights[i].light.position[k] =
                    lamps > 0 ? sum[k] / static_cast<float>(lamps) : lights[i].near_edge[k];
            }
        }
        // A little ahead of the lamp, so that it does not glare on its own bumper.
        lights[i].light.position[0] += dx * 12;
        lights[i].light.position[1] += dy * 12;
    }
}

// Merges lamps of one pattern that are close together, then keeps the most important ones.
void merge_surface_lights(std::vector<Candidate>& lights) {
    for (std::size_t i = 0; i < lights.size(); ++i) {
        for (std::size_t j = i + 1; j < lights.size();) {
            if (lights[j].key == lights[i].key &&
                distance3(lights[i].light.position, lights[j].light.position) <= kSurfaceMergeDistance) {
                merge(lights[i], lights[j]);
                lights.erase(lights.begin() + static_cast<std::ptrdiff_t>(j));
            } else {
                ++j;
            }
        }
    }
    // Still too many: the closest two of one pattern, as long as there are any.
    while (lights.size() > kMaxSurfaceLights) {
        std::size_t best_i = 0, best_j = 0;
        float best = 1e30f;
        for (std::size_t i = 0; i < lights.size(); ++i) {
            for (std::size_t j = i + 1; j < lights.size(); ++j) {
                const float d = distance3(lights[i].light.position, lights[j].light.position);
                if (lights[j].key == lights[i].key && d < best) {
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
    if (lights.size() > kMaxSurfaceLights) {
        lights.resize(kMaxSurfaceLights);
    }
}

// Switched and flashing lamps shine on their surroundings in the better look; steady lamps of
// houses and streets keep the original's quads (until they are baked into a light texture).
bool moving_light(const model::Light& l) {
    return l.group != model::LightGroup::Standard || l.flash.rate_hz > 0;
}

} // namespace

float flash_level(const model::Flash& flash, float t, float frame_time) {
    const float rate = quantized_rate(flash.rate_hz);
    if (rate <= 0) {
        return 1;
    }
    const float s = std::sin(kTau * (rate * t + flash.phase));
    // So that no flash is shorter than a frame.
    const float threshold = std::min(flash.threshold, std::cos(std::numbers::pi_v<float> * rate * frame_time));
    return s <= threshold ? 0.0f : flash.full ? 1.0f : s;
}

std::uint32_t LightLibrary::texture(LightTextureKind kind, const std::string& name, const LightTextureSource& source) {
    const bool corona = kind == LightTextureKind::Corona;
    auto& layers = corona ? corona_layers_ : lightmap_layers_;
    auto& images = corona ? corona_images_ : lightmap_images_;
    if (const auto it = layers.find(name); it != layers.end()) {
        return it->second;
    }
    std::uint32_t layer = kNoLightTexture;
    const model::Image* image = source ? source(kind, name) : nullptr;
    if (image && image->width > 0 && image->height > 0 &&
        image->rgba.size() >= std::size_t{image->width} * image->height * 4 &&
        images.size() < (corona ? kCoronaTextureLayers : kLightmapTextureLayers)) {
        layer = static_cast<std::uint32_t>(images.size());
        images.push_back(resize(*image, corona ? kCoronaTextureSize : kLightmapTextureSize));
    }
    layers.emplace(name, layer);
    return layer;
}

std::optional<std::uint32_t> LightLibrary::add(std::span<const PlacedLights> parts, const Aabb& bounds,
                                               const LightTextureSource& textures) {
    struct Source {
        const model::Light* light;
        const Mat4* transform;
        std::uint32_t corona_layer;
        Vec3 position;
    };
    std::vector<Source> sources;
    for (const PlacedLights& part : parts) {
        if (!part.lights) {
            continue;
        }
        for (const model::Light& l : *part.lights) {
            Source s{&l, &part.transform, kNoLightTexture, transform_point(part.transform, l.position)};
            if (l.corona) {
                s.corona_layer = texture(LightTextureKind::Corona, l.corona->texture, textures);
            }
            if (s.corona_layer != kNoLightTexture || !l.polygons.empty() || l.glow) {
                sources.push_back(s);
            }
        }
    }
    if (sources.empty()) {
        return std::nullopt;
    }
    // Coronas first: the corona draw takes the first corona_count records.
    std::stable_partition(sources.begin(), sources.end(),
                          [](const Source& s) { return s.corona_layer != kNoLightTexture; });

    LightSetRange set;
    set.first_record = static_cast<std::uint32_t>(records_.size());
    set.record_count = static_cast<std::uint32_t>(sources.size());
    Aabb reach{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    const auto extend = [&](const Vec3& p, float r) {
        reach.min = {std::min(reach.min.x, p.x - r), std::min(reach.min.y, p.y - r), std::min(reach.min.z, p.z - r)};
        reach.max = {std::max(reach.max.x, p.x + r), std::max(reach.max.y, p.y + r), std::max(reach.max.z, p.z + r)};
    };
    for (const Source& s : sources) {
        const model::Light& l = *s.light;
        LightRecordGpu r;
        r.position[0] = s.position.x;
        r.position[1] = s.position.y;
        r.position[2] = s.position.z;
        if (s.corona_layer != kNoLightTexture) {
            r.corona_size = l.corona->size;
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
        records_.push_back(r);
        set.ids.push_back(l.id);
        set.groups |= static_cast<std::uint16_t>(1u << static_cast<unsigned>(l.group));
        set.always_lit = set.always_lit || (l.group == model::LightGroup::Standard &&
                                            l.schedule == model::LightSchedule::Always);
    }

    std::vector<Vec2> uvs;
    std::vector<Vec3> points;
    const std::uint32_t glow_layer =
        std::any_of(sources.begin(), sources.end(),
                    [](const Source& s) {
                        return std::any_of(s.light->polygons.begin(), s.light->polygons.end(), [](const auto& p) {
                            return p.blend == model::PolygonBlend::Glow;
                        });
                    })
            ? texture(LightTextureKind::PolygonGlow, "litpolygon_glow.tga", textures)
            : kNoLightTexture;
    const auto polygons = [&](bool darken) {
        for (std::size_t i = 0; i < sources.size(); ++i) {
            const Source& s = sources[i];
            for (const model::LitPolygon& poly : s.light->polygons) {
                if ((poly.blend == model::PolygonBlend::Darken) != darken || poly.points.size() < 3) {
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
                polygon_uvs(points, uvs);
                const std::uint32_t light = set.first_record + static_cast<std::uint32_t>(i);
                for (std::size_t k = 1; k + 1 < points.size(); ++k) { // a fan
                    for (const std::size_t v : {std::size_t{0}, k, k + 1}) {
                        vertices_.push_back(vertex(points[v], light, poly.color, uvs[v].x, uvs[v].y, layer));
                    }
                }
            }
        }
    };
    set.brighten_first = static_cast<std::uint32_t>(vertices_.size());
    polygons(false);
    set.brighten_count = static_cast<std::uint32_t>(vertices_.size()) - set.brighten_first;
    set.darken_first = static_cast<std::uint32_t>(vertices_.size());
    polygons(true);
    set.darken_count = static_cast<std::uint32_t>(vertices_.size()) - set.darken_first;

    // Radiation quads: corners to the image's top left, top right, bottom right, bottom left,
    // split from the first corner to the third.
    set.glow_first = static_cast<std::uint32_t>(vertices_.size());
    static constexpr float kCornerUv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (std::size_t pass = 0; pass < 2 * sources.size(); ++pass) { // static lamps first (glow_kept)
        const std::size_t i = pass % sources.size();
        const Source& s = sources[i];
        if (pass == sources.size()) {
            set.glow_kept = static_cast<std::uint32_t>(vertices_.size()) - set.glow_first;
        }
        if (!s.light->glow || moving_light(*s.light) != (pass >= sources.size())) {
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
            if (length > 0.45f * half && length > 1) {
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
        // The head group also holds the red tail lights: much weaker.
        if (l.group == model::LightGroup::Head && hue.x > 2 * hue.y && hue.x > 2 * hue.z) {
            group.strength = 0.3f;
            importance *= 0.3f;
        }
        c.light.color[0] = hue.x * group.strength;
        c.light.color[1] = hue.y * group.strength;
        c.light.color[2] = hue.z * group.strength;
        c.weight = importance * c.light.range / (10 * kUnitsPerMetre);
        const auto bits = [](float v) { return static_cast<std::uint64_t>(std::lround(v * 1024)) & 0xffff; };
        c.key = static_cast<std::uint64_t>(l.group) | (static_cast<std::uint64_t>(l.schedule) << 4) |
                (std::uint64_t{l.flash.full} << 6) | (bits(l.flash.rate_hz) << 8) | (bits(l.flash.phase) << 24) |
                (bits(l.flash.threshold) << 40);
        return c;
    };
    std::vector<Candidate> surface, lamps;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const model::Light& l = *sources[i].light;
        if (moving_light(l)) {
            surface.push_back(candidate(i, false));
        } else {
            Candidate c = candidate(i, true);
            c.light.cone_cos = -2; // a fixed lamp's quad says how far it reaches, not where it points
            lamps.push_back(c);
        }
    }
    place_beams(surface);
    merge_surface_lights(surface);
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
        surfaces_.push_back(c.light);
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

void LightFrameBuilder::begin(const LightLibrary& library, const Frustum* frustum, double time, double frame_time,
                              bool night) {
    frame_.library = &library;
    frustum_ = frustum;
    double wrapped = std::fmod(time, double{kLightTimeWrap});
    wrapped += wrapped < 0 ? kLightTimeWrap : 0;
    frame_.time = static_cast<float>(wrapped);
    frame_.frame_time = static_cast<float>(frame_time);
    frame_.night = night;
    frame_.coronas = frame_.polygon_vertices = frame_.radiation_vertices = 0;
    frame_.objects.clear();
    frame_.draws.clear();
    frame_.blocks.clear();
    frame_.surface_blocks.clear();
    frame_.surface_lights = 0;
    surface_counts_.clear();
    focal_ = 0;
    scratch_.clear();
    pending_.clear();
}

void LightLibrary::night_lamps(std::uint32_t set, const Mat4& world, std::vector<SurfaceLightGpu>& out) const {
    if (set >= sets_.size()) {
        return;
    }
    const LightSetRange& range = sets_[set];
    const std::uint32_t seed = light_seed(world);
    for (std::uint32_t i = 0; i < range.static_count; ++i) {
        SurfaceLightGpu l = surfaces_[range.static_first + i];
        const std::uint32_t schedule = (records_[l.record].flags >> 8) & 3u;
        if (schedule == 2) { // at random: as light_level() in light_common.glsl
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

void LightFrameBuilder::add(std::uint32_t set, const Mat4& world, const LightSwitches& switches,
                            bool baked) {
    if (!frame_.library || set >= frame_.library->set_count()) {
        return;
    }
    const LightSetRange& s = frame_.library->set(set);
    // Nothing of it can be lit.
    if ((s.groups & switches.groups) == 0 && !s.always_lit && !(frame_.night && (s.groups & 1u))) {
        return;
    }
    if (frustum_ && !sphere_visible(*frustum_, transform_point(world, s.center), s.radius)) {
        return;
    }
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
    if (!switches.disabled.empty()) {
        const std::uint32_t n = std::min(s.record_count, kMaxSwitchedLights);
        for (std::uint32_t i = 0; i < n; ++i) {
            if (std::binary_search(switches.disabled.begin(), switches.disabled.end(), s.ids[i])) {
                o.disabled[i / 32] |= 1u << (i % 32);
            }
        }
    }
    std::uint32_t surfaces = s.surface_count;
    if (focal_ > 0) { // small on screen: fewer lights
        const Vec3 at = transform_point(world, s.center);
        const float away = std::max(std::hypot(at.x - eye_.x, at.y - eye_.y, at.z - eye_.z), 1.0f);
        const float pixels = 2 * s.lod_radius * focal_ / away;
        surfaces = pixels < kSurfaceLodNone ? 0 : pixels < kSurfaceLodFew ? std::min(surfaces, 2u) : surfaces;
    }
    surface_counts_.push_back(static_cast<std::uint8_t>(surfaces));
    pending_.push_back({set, static_cast<std::uint32_t>(scratch_.size())});
    scratch_.push_back(o);
}

const LightFrame& LightFrameBuilder::end(std::uint8_t parts, bool enhanced) {
    frame_.parts = parts;
    frame_.enhanced = enhanced;
    // Objects of one prototype together, for one instanced draw each.
    std::sort(pending_.begin(), pending_.end(), [](const Pending& a, const Pending& b) {
        return a.set != b.set ? a.set < b.set : a.object < b.object;
    });
    for (const Pending& p : pending_) {
        const auto index = static_cast<std::uint32_t>(frame_.objects.size());
        frame_.objects.push_back(scratch_[p.object]);
        if (frame_.draws.empty() || frame_.draws.back().set != p.set) {
            frame_.draws.push_back({p.set, index, 0});
        }
        ++frame_.draws.back().count;
        const LightSetRange& s = frame_.library->set(p.set);
        frame_.coronas += s.corona_count;
        frame_.polygon_vertices += s.brighten_count + s.darken_count;
        frame_.radiation_vertices += enhanced ? s.glow_kept : s.glow_count;
        const std::uint32_t surfaces = enhanced ? surface_counts_[p.object] : 0;
        frame_.surface_lights += surfaces;
        for (std::uint32_t first = 0; first < surfaces; first += kSurfaceBlock) {
            frame_.surface_blocks.push_back(
                {index, s.surface_first + first, std::min(kSurfaceBlock, surfaces - first), 0});
        }
        for (std::uint32_t first = 0; first < s.corona_count; first += kLightBlock) {
            frame_.blocks.push_back(
                {index, s.first_record + first, std::min(kLightBlock, s.corona_count - first), 0});
        }
    }
    return frame_;
}

} // namespace oe::render

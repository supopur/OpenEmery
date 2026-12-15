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
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const Source& s = sources[i];
        if (!s.light->glow) {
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
    scratch_.clear();
    pending_.clear();
}

void LightFrameBuilder::add(std::uint32_t set, const Mat4& world, const LightSwitches& switches) {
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
    // FNV-1a over the position: the same every frame and on every machine.
    for (std::size_t r = 0; r < 3; ++r) {
        o.seed = (o.seed ^ static_cast<std::uint32_t>(static_cast<std::int32_t>(world.m[r][3]))) * 16777619u;
    }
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
    pending_.push_back({set, static_cast<std::uint32_t>(scratch_.size())});
    scratch_.push_back(o);
}

const LightFrame& LightFrameBuilder::end(std::uint8_t parts) {
    frame_.parts = parts;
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
        frame_.radiation_vertices += s.glow_count;
        for (std::uint32_t first = 0; first < s.corona_count; first += kLightBlock) {
            frame_.blocks.push_back(
                {index, s.first_record + first, std::min(kLightBlock, s.corona_count - first), 0});
        }
    }
    return frame_;
}

} // namespace oe::render

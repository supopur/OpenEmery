#include "oe/render/ray_lighting.hpp"

#include "oe/model/image.hpp"
#include "oe/model/map.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/math.hpp"
#include "oe/render/ray_shared.h"
#include "oe/render/texture_decode.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <numbers>

namespace oe::render {

static_assert(kRayPlanes == OE_RAY_PLANES);

std::shared_ptr<const RaySourceModel> make_ray_model(std::shared_ptr<const RenderMesh> mesh,
                                                     std::vector<RayMaterialSource> materials,
                                                     std::shared_ptr<const void> owner) {
    static std::atomic<std::uint64_t> next{1};
    std::uint32_t bones = 0;
    if (mesh) {
        for (const SkinnedVertex& v : mesh->skinned_vertices) {
            for (std::size_t i = 0; i < kMaxSkinInfluences; ++i) {
                if (v.influence[i].w > 0) bones = std::max(bones, std::uint32_t{v.bones[i]} + 1);
            }
        }
    }
    return std::make_shared<const RaySourceModel>(
        RaySourceModel{next++, std::move(mesh), std::move(materials), std::move(owner), bones, 0});
}

void RayRegistry::update_vertices(std::uint32_t mesh, std::span<const Vertex> vertices) {
    const auto it = models_.find(mesh);
    if (it == models_.end() || !it->second->mesh || it->second->mesh->vertices.size() != vertices.size()) {
        return;
    }
    const auto& source = *it->second->mesh;
    auto copy = std::make_shared<RenderMesh>();
    copy->vertices.assign(vertices.begin(), vertices.end());
    copy->skinned_vertices = source.skinned_vertices;
    copy->indices = source.indices;
    copy->submeshes = source.submeshes;
    copy->materials = source.materials;
    copy->bounds = source.bounds;
    copy->allow_lod = source.allow_lod;
    const RaySourceModel& old = *it->second;
    it->second = std::make_shared<const RaySourceModel>(RaySourceModel{
        old.uid, std::move(copy), old.materials, old.owner, old.bones, old.version + 1});
}

bool ray_mover_moved(const RayMover& mover, const InstanceSet& instances) {
    const auto now = instances.drawable(mover.id);
    if (!now) return true;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            // World units (below a metre, unseen at the traced resolution); rotation and scale.
            const float limit = c == 3 ? 48.0f : 0.08f;
            if (std::abs(now->gpu.rows[r][c] - mover.rows[r][c]) > limit) return true;
        }
    }
    return false;
}

bool ray_drop_moved(RayOutput& out, std::span<const std::uint8_t> moved) {
    bool changed = false;
    const std::size_t cells = out.shadow_caster.size();
    if (out.mirror_caster.size() != cells || out.pixels.size() < cells * 4 * 2) return false;
    for (std::size_t i = 0; i < cells; ++i) {
        const auto drop = [&](std::uint32_t& caster, std::size_t plane) {
            if (!caster || caster > moved.size() || !moved[caster - 1]) return;
            out.pixels[4 * (plane * cells + i) + 3] = 0;
            caster = 0;
            changed = true;
        };
        drop(out.shadow_caster[i], 0);
        drop(out.mirror_caster[i], 1);
    }
    return changed;
}

namespace {

constexpr unsigned kWallRays = 24;          // around each emergency vehicle
constexpr float kWallReach = 1600.0f;       // how far a wall may be from its lamps
constexpr float kWallFalloff = 360000.0f;   // distance squared at which a wall's light halves
constexpr float kReturnReach = 1400.0f;     // and from the surface the light returns to
constexpr float kReturnFalloff = 160000.0f;
constexpr float kLampReach = 3000.0f;       // a lamp's direct path
constexpr float kMirrorRange = 8000.0f;
constexpr float kBounceRange = 1400.0f;
constexpr float kPosedRadius = 8000.0f;     // skinned meshes farther away keep their bind pose
constexpr std::size_t kMaxPosed = 96;
constexpr std::uint64_t kEvictAfter = 240;  // updates without use before a mesh is dropped
constexpr float kMaxHistory = 12.0f;        // updates the diffuse bounce is averaged over
constexpr float kMovingWeight = 0.5f;       // the least weight of a new sample near movement
constexpr unsigned kRetries = 3;

struct Resolution {
    unsigned height, samples, tiles;
};
Resolution resolution(RayBackendKind kind, RayQuality quality) {
    const auto q = static_cast<std::size_t>(quality);
    if (kind == RayBackendKind::Gpu) {
        static constexpr Resolution kGpu[] = {{144, 2, 8}, {216, 3, 16}, {288, 4, 24}};
        return kGpu[std::min<std::size_t>(q, 2)];
    }
    static constexpr Resolution kCpu[] = {{56, 1, 1}, {72, 2, 1}, {96, 3, 2}};
    return kCpu[std::min<std::size_t>(q, 2)];
}

Vec3 multiply(Vec3 a, Vec3 b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
Vec3 lerp(Vec3 a, Vec3 b, float t) {
    return a + (b - a) * t;
}
bool finite(Vec3 v) {
    return std::abs(v.x) < 1e9f && std::abs(v.y) < 1e9f && std::abs(v.z) < 1e9f;
}
Vec3 apply(const float (&m)[3][4], Vec3 p) {
    return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3],
            m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3],
            m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3]};
}

std::uint8_t byte(float x) {
    return static_cast<std::uint8_t>(std::clamp(x, 0.0f, 1.0f) * 255 + 0.5f);
}
// Square root keeps the dim colours of night from banding in 8 bits.
void encode_colour(std::uint8_t* out, Vec3 c, float max) {
    out[0] = byte(std::sqrt(std::max(c.x, 0.0f) / max));
    out[1] = byte(std::sqrt(std::max(c.y, 0.0f) / max));
    out[2] = byte(std::sqrt(std::max(c.z, 0.0f) / max));
}

float hash(std::uint32_t a, std::uint32_t b) {
    std::uint32_t x = a * 0x9e3779b1u ^ (b + 0x85ebca6bu) * 0xc2b2ae35u;
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    return static_cast<float>(x >> 8) * (1.0f / 16777216.0f);
}

// Where a ray from `p` along `d` enters the box of a vehicle, or `range` if it does not.
float body_entry(const CullFilter::Body& body, Vec3 p, Vec3 d, float range) {
    const Vec3 o = transform_point(body.to_local, p), v = transform_direction(body.to_local, d);
    float near = 0, far = range;
    const float origin[3] = {o.x, o.y, o.z}, dir[3] = {v.x, v.y, v.z};
    const float low[3] = {body.box.min.x, body.box.min.y, body.box.min.z};
    const float high[3] = {body.box.max.x, body.box.max.y, body.box.max.z};
    for (int i = 0; i < 3; ++i) {
        if (std::abs(dir[i]) < 1e-9f) {
            if (origin[i] < low[i] || origin[i] > high[i]) return range;
            continue;
        }
        float a = (low[i] - origin[i]) / dir[i], b = (high[i] - origin[i]) / dir[i];
        if (a > b) std::swap(a, b);
        near = std::max(near, a);
        far = std::min(far, b);
    }
    return near <= far ? near : range;
}

bool in_box(const CullFilter::Body& body, Vec3 p) {
    const Vec3 q = transform_point(body.to_local, p);
    return q.x >= body.box.min.x && q.x <= body.box.max.x && q.y >= body.box.min.y &&
           q.y <= body.box.max.y && q.z >= body.box.min.z && q.z <= body.box.max.z;
}

enum PartKind : std::size_t { kOpaquePart, kAlphaPart, kPanePart, kParts };

struct Triangle {
    std::uint32_t v[3];
    std::uint32_t material;
};

struct Part {
    std::uint32_t mesh = 0; // backend id, 0: the model has no such triangles
    std::vector<Triangle> triangles;
    std::vector<RayFace> faces; // alpha part: masks numbered within this part
    std::vector<std::uint32_t> masks;
    std::uint32_t face_offset = OE_RAY_OPAQUE; // in the shared arrays
    bool only_water = true;
};

struct Cached {
    std::shared_ptr<const RaySourceModel> source;
    std::array<Part, kParts> parts;
    std::vector<Vec3> positions;
    std::vector<Vec3> average; // per material
    bool skinned = false;
    std::uint64_t used = 0;
};

struct Posed {
    std::uint64_t uid = 0;
    std::array<std::uint32_t, kParts> mesh{};
    std::vector<Vec3> positions;
    std::uint64_t used = 0;
};

// What the CPU needs about one instance of the backend's scene.
struct Item {
    const Cached* model = nullptr;
    const std::vector<Vec3>* positions = nullptr;
    const float (*rows)[3][4] = nullptr;
    std::size_t part = 0;
    float burn = 0;
    std::uint32_t mover = 0; // one based into RayOutput::movers, 0: stands still
};

struct Shaded {
    Vec3 point, normal;
    const Item* item = nullptr;
    const Triangle* triangle = nullptr;
    std::array<Vec3, 3> corner{};
};

std::optional<Vec3> texel(const RayMaterialSource& s, Vec2 uv) {
    if (s.texture) return ray_texel(*s.texture, uv);
    if (s.image) return ray_texel(*s.image, uv);
    return {};
}
std::optional<float> texel_alpha(const RayMaterialSource& s, Vec2 uv) {
    if (s.texture) return ray_texel_alpha(*s.texture, uv);
    if (s.image) return ray_texel_alpha(*s.image, uv);
    return {};
}

} // namespace

struct RayTracer::Impl {
    Impl(std::unique_ptr<RayBackend> b, RayBackendKind k, RayPool& p) : backend(std::move(b)), kind(k), pool(p) {}

    std::unique_ptr<RayBackend> backend;
    RayBackendKind kind;
    RayPool& pool;
    std::uint64_t frame = 0;
    std::uint32_t next_mesh = 1;

    std::unordered_map<std::uint64_t, Cached> models;
    std::unordered_map<std::uint32_t, Posed> posed;
    std::vector<RayFace> faces;
    std::vector<std::uint32_t> masks;
    bool alpha_dirty = false, alpha_compact = false;

    std::vector<RayInstance> scene;
    std::vector<Item> items;
    std::vector<std::uint32_t> indices;
    std::vector<std::pair<float, std::size_t>> nearest;

    RayOcclusion occlusion;
    std::shared_ptr<const model::Heightfield> terrain;
    std::vector<RayStaticItem> statics;
    std::vector<Ray> occlusion_rays;
    std::vector<RayHit> occlusion_hits;
    bool occlusion_shown = false;
    unsigned occlusion_pending = 0;

    std::vector<Ray> rays, secondary;
    std::vector<RayHit> hits, secondary_hits;
    struct Receiver {
        Vec3 p, n, view;
        std::uint32_t first = 0;
    };
    std::vector<Receiver> receivers;
    struct Patch {
        Vec3 point, normal, colour;
    };
    std::array<std::vector<Patch>, kRayVehicles> walls;
    struct Connection {
        std::uint32_t cell, lamp, direct, bounce;
        Vec3 colour;
    };
    std::vector<Connection> connections;

    std::vector<Vec3> bounce, filtered;
    std::vector<std::uint8_t> moving;
    // The history of the diffuse bounce.
    struct Past {
        Vec3 point, normal, colour;
        float count = 0;
        bool moving = false;
    };
    std::vector<Past> past, present;
    Mat4 past_projection{};
    unsigned past_width = 0, past_height = 0;

    void build_parts(Cached& c) {
        const RenderMesh& mesh = *c.source->mesh;
        c.skinned = !mesh.skinned_vertices.empty() && mesh.skinned_vertices.size() == mesh.vertices.size();
        c.positions.resize(mesh.vertices.size());
        for (std::size_t i = 0; i < c.positions.size(); ++i) {
            const Vec3 p = mesh.vertices[i].position;
            c.positions[i] = finite(p) ? p : Vec3{};
        }
        c.average.assign(mesh.materials.size(), Vec3{0.35f, 0.35f, 0.35f});
        for (std::size_t m = 0; m < mesh.materials.size(); ++m) {
            const Vec4 tint = mesh.materials[m].color;
            Vec3 colour{0.35f, 0.35f, 0.35f};
            if (m < c.source->materials.size()) {
                const RayMaterialSource& s = c.source->materials[m];
                if (s.average) {
                    colour = *s.average;
                } else {
                    Vec3 sum{};
                    float count = 0;
                    for (int i = 0; i < 16; ++i) {
                        const Vec2 uv{(static_cast<float>(i % 4) + 0.5f) / 4,
                                      (static_cast<float>(i / 4) + 0.5f) / 4};
                        if (const auto t = texel(s, uv)) {
                            sum = sum + *t;
                            count += 1;
                        }
                    }
                    if (count > 0) colour = sum * (1 / count);
                }
            }
            const Vec3 out = multiply(colour, {tint.x, tint.y, tint.z});
            c.average[m] = finite(out) ? out : Vec3{};
        }
        std::vector<std::uint32_t> material_mask(mesh.materials.size(), OE_RAY_OPAQUE);
        for (const Submesh& sub : mesh.submeshes) {
            if (sub.material >= mesh.materials.size() || sub.first_index > mesh.indices.size() ||
                sub.index_count > mesh.indices.size() - sub.first_index) {
                continue;
            }
            const Material& material = mesh.materials[sub.material];
            if (material.shading == Shading::Detail || material.shading == Shading::Modulate) continue;
            const bool pane = material.shading == Shading::Glass || material.shading == Shading::Water;
            // Blended surfaces are decals and effects lying on something else.
            if (!pane && material.alpha == AlphaMode::Blend) continue;
            const bool cut = !pane && material.alpha == AlphaMode::Test &&
                             sub.material < c.source->materials.size() &&
                             texel_alpha(c.source->materials[sub.material], {0.5f, 0.5f}).has_value();
            Part& part = c.parts[pane ? kPanePart : cut ? kAlphaPart : kOpaquePart];
            if (material.shading != Shading::Water) part.only_water = false;
            if (cut && material_mask[sub.material] == OE_RAY_OPAQUE) {
                material_mask[sub.material] =
                    static_cast<std::uint32_t>(part.masks.size() / OE_RAY_ALPHA_WORDS);
                part.masks.resize(part.masks.size() + OE_RAY_ALPHA_WORDS, 0);
                std::uint32_t* bits = part.masks.data() + part.masks.size() - OE_RAY_ALPHA_WORDS;
                const RayMaterialSource& s = c.source->materials[sub.material];
                constexpr auto side = static_cast<std::uint32_t>(OE_RAY_ALPHA_SIDE);
                for (std::uint32_t y = 0; y < side; ++y) {
                    for (std::uint32_t x = 0; x < side; ++x) {
                        const Vec2 uv{(static_cast<float>(x) + 0.5f) / static_cast<float>(side),
                                      (static_cast<float>(y) + 0.5f) / static_cast<float>(side)};
                        if (texel_alpha(s, uv).value_or(1.0f) * material.color.w >= 0.5f) {
                            const std::uint32_t bit = y * side + x;
                            bits[bit / 32] |= 1u << (bit % 32);
                        }
                    }
                }
            }
            for (std::size_t i = 0; i + 2 < sub.index_count; i += 3) {
                const std::uint32_t* idx = mesh.indices.data() + sub.first_index + i;
                if (std::max({idx[0], idx[1], idx[2]}) >= mesh.vertices.size()) continue;
                part.triangles.push_back({{idx[0], idx[1], idx[2]}, sub.material});
                if (cut) {
                    RayFace face;
                    for (std::size_t k = 0; k < 3; ++k) face.uv[k] = mesh.vertices[idx[k]].uv;
                    face.mask = material_mask[sub.material];
                    part.faces.push_back(face);
                }
            }
        }
    }

    bool upload(const Part& part, std::size_t kind_of_part, std::uint32_t id,
                const std::vector<Vec3>& positions) {
        indices.clear();
        indices.reserve(part.triangles.size() * 3);
        for (const Triangle& t : part.triangles) {
            indices.insert(indices.end(), {t.v[0], t.v[1], t.v[2]});
        }
        return backend->set_mesh(id, {positions, indices, kind_of_part != kAlphaPart});
    }

    void append_alpha(Part& part) {
        part.face_offset = static_cast<std::uint32_t>(faces.size());
        const auto base = static_cast<std::uint32_t>(masks.size() / OE_RAY_ALPHA_WORDS);
        for (RayFace f : part.faces) {
            f.mask += base;
            faces.push_back(f);
        }
        masks.insert(masks.end(), part.masks.begin(), part.masks.end());
        alpha_dirty = true;
    }

    Cached* cached(const std::shared_ptr<const RaySourceModel>& source) {
        const auto [it, fresh] = models.try_emplace(source->uid);
        Cached& c = it->second;
        c.used = frame;
        if (!fresh && c.source->version == source->version) return &c;
        if (!fresh) { // new vertices
            for (const Part& part : c.parts) {
                if (part.mesh) backend->remove_mesh(part.mesh);
                if (!part.faces.empty()) alpha_compact = true;
            }
            c = {};
            c.used = frame;
        }
        c.source = source;
        build_parts(c);
        for (std::size_t k = 0; k < kParts; ++k) {
            Part& part = c.parts[k];
            if (part.triangles.empty()) continue;
            part.mesh = next_mesh++;
            if (!upload(part, k, part.mesh, c.positions)) return nullptr;
            if (k == kAlphaPart) append_alpha(part);
        }
        return &c;
    }

    // Before a scene is built, so that nothing in it points at what goes or at moved faces.
    void evict() {
        for (auto it = posed.begin(); it != posed.end();) {
            if (it->second.used + 1 >= frame) {
                ++it;
                continue;
            }
            for (const std::uint32_t mesh : it->second.mesh) {
                if (mesh) backend->remove_mesh(mesh);
            }
            it = posed.erase(it);
        }
        for (auto it = models.begin(); it != models.end();) {
            if (it->second.used + kEvictAfter >= frame) {
                ++it;
                continue;
            }
            for (const Part& part : it->second.parts) {
                if (part.mesh) backend->remove_mesh(part.mesh);
                if (!part.faces.empty()) alpha_compact = true;
            }
            it = models.erase(it);
        }
        if (alpha_compact) {
            faces.clear();
            masks.clear();
            for (auto& [uid, c] : models) {
                Part& part = c.parts[kAlphaPart];
                if (part.mesh) append_alpha(part);
            }
            alpha_compact = false;
            alpha_dirty = true;
        }
    }

    bool build_scene(const RayInput& in, RayOutput& out) {
        evict();
        scene.clear();
        items.clear();
        out.movers.clear();
        statics.clear();
        nearest.clear();
        // The nearest skinned meshes get their current pose.
        for (std::size_t i = 0; i < in.instances.size(); ++i) {
            const RayInstanceInput& instance = in.instances[i];
            if (!instance.palette_floats) continue;
            const float dx = instance.rows[0][3] - in.pivot.x, dy = instance.rows[1][3] - in.pivot.y;
            const float d2 = dx * dx + dy * dy;
            if (d2 < kPosedRadius * kPosedRadius) nearest.emplace_back(d2, i);
        }
        if (nearest.size() > kMaxPosed) {
            std::nth_element(nearest.begin(), nearest.begin() + static_cast<std::ptrdiff_t>(kMaxPosed),
                             nearest.end());
            nearest.resize(kMaxPosed);
        }
        std::sort(nearest.begin(), nearest.end(),
                  [](const auto& a, const auto& b) { return a.second < b.second; });
        std::size_t next_posed = 0;
        for (std::size_t i = 0; i < in.instances.size(); ++i) {
            const RayInstanceInput& instance = in.instances[i];
            const bool pose = next_posed < nearest.size() && nearest[next_posed].second == i;
            if (pose) ++next_posed;
            if (!instance.model || !instance.model->mesh) continue;
            const Cached* model = cached(instance.model);
            if (!model) return false;
            const std::vector<Vec3>* positions = &model->positions;
            const Posed* shape = nullptr;
            if (pose && model->skinned &&
                std::size_t{instance.palette_first} + instance.palette_floats <= in.palettes.size()) {
                Posed& p = posed[instance.id];
                if (p.uid != model->source->uid) {
                    for (std::uint32_t& mesh : p.mesh) {
                        if (mesh) backend->remove_mesh(mesh);
                        mesh = 0;
                    }
                    p.uid = model->source->uid;
                }
                const std::span<const float> palette{in.palettes.data() + instance.palette_first,
                                                     instance.palette_floats};
                const auto& skinned = model->source->mesh->skinned_vertices;
                p.positions.resize(skinned.size());
                for (std::size_t v = 0; v < skinned.size(); ++v) {
                    const Vec3 at = ray_vertex(skinned[v], palette);
                    p.positions[v] = finite(at) ? at : Vec3{};
                }
                p.used = frame;
                for (std::size_t k = 0; k < kParts; ++k) {
                    if (model->parts[k].triangles.empty()) continue;
                    if (!p.mesh[k]) p.mesh[k] = next_mesh++;
                    if (!upload(model->parts[k], k, p.mesh[k], p.positions)) return false;
                }
                positions = &p.positions;
                shape = &p;
            }
            std::uint32_t mover = 0;
            if (instance.dynamic) {
                RayMover m;
                m.id = instance.id;
                std::copy_n(&instance.rows[0][0], 12, &m.rows[0][0]);
                out.movers.push_back(m);
                mover = static_cast<std::uint32_t>(out.movers.size());
            }
            for (std::size_t k = 0; k < kParts; ++k) {
                const Part& part = model->parts[k];
                if (part.triangles.empty() || (k == kPanePart && part.only_water && !in.water_visible)) {
                    continue;
                }
                RayInstance r;
                r.mesh = shape ? shape->mesh[k] : part.mesh;
                r.mask = k == kPanePart    ? OE_RAY_MASK_PANE
                         : instance.dynamic ? OE_RAY_MASK_DYNAMIC
                                            : OE_RAY_MASK_STATIC;
                r.face_offset = k == kAlphaPart ? part.face_offset : OE_RAY_OPAQUE;
                std::copy_n(&instance.rows[0][0], 12, &r.rows[0][0]);
                scene.push_back(r);
                items.push_back({model, positions, &instance.rows, k, instance.burn, mover});
            }
            if (!instance.dynamic && in.settings.sky_occlusion && in.terrain) {
                const Aabb& box = model->source->mesh->bounds;
                const Vec3 centre = apply(instance.rows, (box.min + box.max) * 0.5f);
                std::uint64_t key = model->source->uid * 0x100000001b3ull;
                for (const auto& row : instance.rows) {
                    for (const float v : row) {
                        key = (key ^ static_cast<std::uint64_t>(static_cast<std::int64_t>(
                                         std::clamp(v, -1e9f, 1e9f) * 16.0f))) *
                              0x100000001b3ull;
                    }
                }
                statics.push_back({key, {centre.x, centre.y, centre.z, length(box.max - box.min) * 0.5f}});
            }
        }
        if (alpha_dirty) {
            if (!backend->set_alpha(faces, masks)) return false;
            alpha_dirty = false;
        }
        return backend->set_scene(scene);
    }

    bool resolve(const Ray& ray, RayHit hit, Shaded& s) const {
        if (!hit.valid() || hit.index() >= items.size()) return false;
        const Item& item = items[hit.index()];
        const Part& part = item.model->parts[item.part];
        if (hit.primitive >= part.triangles.size()) return false;
        const Triangle& t = part.triangles[hit.primitive];
        const std::vector<Vec3>& positions = *item.positions;
        for (std::size_t k = 0; k < 3; ++k) {
            if (t.v[k] >= positions.size()) return false;
            s.corner[k] = apply(*item.rows, positions[t.v[k]]);
        }
        const RaySurface surface = ray_surface(ray, s.corner[0], s.corner[1], s.corner[2]);
        if (!(surface.distance > 0)) return false;
        s.point = surface.point;
        s.normal = surface.normal;
        s.item = &item;
        s.triangle = &t;
        return true;
    }

    const Material& material_of(const Shaded& s) const {
        return s.item->model->source->mesh->materials[s.triangle->material];
    }

    // The colour of a hit surface; `sharp` reads the texture where the ray hit.
    Vec3 albedo(const RayInput& in, const Shaded& s, bool sharp) const {
        const Cached& model = *s.item->model;
        const std::uint32_t m = s.triangle->material;
        Vec3 colour = model.average[m];
        if (sharp && m < model.source->materials.size()) {
            const Vec3 e = s.corner[1] - s.corner[0], f = s.corner[2] - s.corner[0];
            const Vec3 n = cross(e, f), d = s.point - s.corner[0];
            const float area = dot(n, n);
            if (area > 1e-12f) {
                const float u = dot(cross(d, f), n) / area, v = dot(cross(e, d), n) / area;
                const auto& vertices = model.source->mesh->vertices;
                const Vec2 a = vertices[s.triangle->v[0]].uv, b = vertices[s.triangle->v[1]].uv,
                           c = vertices[s.triangle->v[2]].uv;
                const Vec2 uv{a.x * (1 - u - v) + b.x * u + c.x * v, a.y * (1 - u - v) + b.y * u + c.y * v};
                if (const auto t = texel(model.source->materials[m], uv)) {
                    const Vec4 tint = material_of(s).color;
                    colour = multiply({tint.x, tint.y, tint.z}, *t);
                }
            }
        }
        const float burnt = std::clamp(std::fmod(s.item->burn, 2.0f), 0.0f, 1.0f);
        colour = colour * (1 - 0.8f * burnt);
        const float up = std::clamp((s.normal.z - 0.4f) / 0.4f, 0.0f, 1.0f);
        return lerp(colour, {0.8f, 0.82f, 0.86f}, std::clamp(in.snow, 0.0f, 1.0f) * up * (1 - burnt));
    }

    // What leaves a hit surface towards the ray: sun or sky and the nearby fire lights.
    Vec3 radiance(const RayInput& in, const Shaded& s, bool shadowed, bool sharp) const {
        const Vec3 base = albedo(in, s, sharp);
        if (material_of(s).unlit) return base; // lit windows and signs
        const float cosine = in.has_sun ? dot(s.normal, in.sun) : 0.0f;
        Vec3 light;
        if (in.daylight_on) {
            float facing = cosine * 0.5f + 0.5f;
            if (cosine > 0 && shadowed) facing = 0;
            const float at = std::clamp(facing, 0.0f, 1.0f) * 7;
            const auto i = static_cast<std::size_t>(std::min(at, 6.0f));
            light = lerp(in.daylight[i], in.daylight[i + 1], at - static_cast<float>(i));
        } else {
            light = in.ambient + in.direct * (shadowed ? 0.0f : std::max(cosine, 0.0f));
        }
        for (const RayPointLight& l : in.lights) {
            const Vec3 d = l.position - s.point;
            const float d2 = dot(d, d), r2 = l.range * l.range;
            if (!(d2 < r2) || !(d2 > 1e-4f)) continue;
            const float q = d2 / r2;
            const float window = std::clamp(1 - q * q, 0.0f, 1.0f);
            const float facing = std::max(dot(s.normal, d * (1 / std::sqrt(d2))), 0.0f);
            light = light + l.color * (facing * window * window / (d2 + 0.01f * r2));
        }
        return multiply(base, light);
    }

    bool cast(std::span<const Ray> from, Vec3 sun, std::vector<RayHit>& to) {
        to.resize(from.size());
        return from.empty() || backend->trace(from, sun, to);
    }

    bool bake_occlusion(const RayInput& in, RayOutput& out, unsigned tiles) {
        out.occlusion_changed = false;
        const bool on = in.settings.sky_occlusion && in.terrain;
        if (!on) {
            if (occlusion_shown) {
                out.occlusion_changed = true;
                out.occlusion_side = 0;
                out.occlusion_cells.clear();
                occlusion_shown = false;
            }
            occlusion.clear();
            terrain.reset();
            return true;
        }
        if (terrain != in.terrain) {
            terrain = in.terrain;
            occlusion.reset(*terrain, kind == RayBackendKind::Gpu ? 1024u : 256u);
        }
        if (occlusion.empty()) return true;
        occlusion.set_statics(statics);
        const std::uint32_t dirty = occlusion.dirty_tiles();
        out.stats.occlusion_tiles = dirty;
        if (!dirty) return true;
        const RayDistances distances = [&](std::span<const Vec3> origins, std::span<const Vec3> directions,
                                           float range, std::span<float> distance) {
            occlusion_rays.resize(origins.size());
            for (std::size_t i = 0; i < origins.size(); ++i) {
                occlusion_rays[i] = {origins[i], OE_RAY_MASK_STATIC, directions[i], range};
            }
            if (!cast(occlusion_rays, {0, 0, 1}, occlusion_hits)) return false;
            pool.run(origins.size(), 2048, [&](std::size_t first, std::size_t end) {
                Shaded s;
                for (std::size_t i = first; i < end; ++i) {
                    distance[i] = resolve(occlusion_rays[i], occlusion_hits[i], s)
                                      ? length(s.point - origins[i])
                                      : -1.0f;
                }
            });
            return true;
        };
        const std::uint32_t budget = in.complete ? dirty : tiles;
        if (!occlusion.bake(budget, in.pivot, distances)) return false;
        out.stats.occlusion_tiles = occlusion.dirty_tiles();
        // The first grid appears a few times while it fills, later changes when they are done.
        if (occlusion.dirty_tiles() == 0 || ++occlusion_pending >= 16) {
            occlusion_pending = 0;
            occlusion_shown = true;
            out.occlusion_changed = true;
            out.occlusion_side = occlusion.side();
            out.occlusion_origin = occlusion.origin();
            out.occlusion_step = occlusion.step();
            out.occlusion_cells = occlusion.cells();
        }
        return true;
    }

    bool trace(const RayInput& in, RayOutput& out) {
        const auto start = std::chrono::steady_clock::now();
        ++frame;
        out.stats = {};
        out.occlusion_changed = false;
        RayStats& stats = out.stats;
        stats.backend = kind;
        stats.name = backend->name();
        out.settings = in.settings;
        const RaySettings& settings = in.settings;
        const Resolution size = resolution(kind, settings.quality);
        const float aspect = in.projection.m[0][0] != 0 ? std::abs(in.projection.m[1][1] / in.projection.m[0][0])
                                                        : 1.0f;
        const unsigned h = size.height;
        const unsigned w =
            (std::clamp(static_cast<unsigned>(static_cast<float>(h) * std::clamp(aspect, 0.25f, 4.0f)), 64u,
                        640u) + 7u) / 8u * 8u;
        const std::size_t cells = std::size_t{w} * h;
        stats.width = w;
        stats.height = h;
        out.projection = in.projection * in.view;
        out.sources = {};
        out.pixels.assign(cells * 4 * kRayPlanes, 0);
        out.shadow_caster.assign(cells, 0);
        out.mirror_caster.assign(cells, 0);
        if (!build_scene(in, out)) return false;
        stats.instances = static_cast<unsigned>(scene.size());
        for (const Item& item : items) {
            stats.triangles += static_cast<unsigned>(item.model->parts[item.part].triangles.size());
        }
        const auto pixel = [&](std::size_t plane, std::size_t i) {
            return out.pixels.data() + 4 * (plane * cells + i);
        };

        // Camera rays, then rays around each emergency vehicle to find walls.
        constexpr std::uint32_t kSolid = OE_RAY_MASK_STATIC | OE_RAY_MASK_DYNAMIC;
        rays.clear();
        rays.reserve(cells + kRayVehicles * kWallRays);
        for (std::size_t i = 0; i < cells; ++i) {
            const Vec2 uv{(static_cast<float>(i % w) + 0.5f) / static_cast<float>(w),
                          (static_cast<float>(i / w) + 0.5f) / static_cast<float>(h)};
            Ray ray = camera_ray(in.view, in.projection, in.eye, uv);
            ray.mask = kSolid | OE_RAY_MASK_PANE;
            rays.push_back(ray);
        }
        const bool lamps = settings.emergency;
        const std::size_t budget = kind == RayBackendKind::Gpu ? kRayVehicles : kSoftwareRayVehicles;
        stats.sources = lamps ? static_cast<unsigned>(std::min(in.lamps.size(), budget)) : 0u;
        for (unsigned j = 0; j < stats.sources; ++j) {
            out.sources[j] = {in.lamps[j].origin, in.lamps[j].id};
            if (!settings.indirect) continue;
            for (unsigned k = 0; k < kWallRays; ++k) {
                const float a = static_cast<float>(k) * 2 * std::numbers::pi_v<float> / kWallRays;
                rays.push_back({in.lamps[j].origin, kSolid, normalize({std::cos(a), std::sin(a), 0.15f}),
                                kWallReach});
            }
        }
        if (!cast(rays, in.sun, hits)) return false;
        stats.rays = static_cast<unsigned>(rays.size());

        for (unsigned j = 0; j < kRayVehicles; ++j) walls[j].clear();
        if (settings.indirect) {
            for (unsigned j = 0; j < stats.sources; ++j) {
                for (unsigned k = 0; k < kWallRays; ++k) {
                    const std::size_t at = cells + std::size_t{j} * kWallRays + k;
                    Shaded s;
                    if (!resolve(rays[at], hits[at], s) || s.item->model->skinned ||
                        std::abs(s.normal.z) > 0.6f) {
                        continue;
                    }
                    const float distance = length(s.point - rays[at].origin);
                    // A long vehicle is not its own wall.
                    if (distance < 60 || (in.lamps[j].body && in_box(*in.lamps[j].body, s.point))) continue;
                    const float cosine = -dot(s.normal, rays[at].direction);
                    const float gain = cosine / (1 + distance * distance / kWallFalloff);
                    walls[j].push_back({s.point + s.normal * 2, s.normal, albedo(in, s, false) * gain});
                }
            }
        }

        // What each texel sees, and the rays that start there.
        receivers.assign(cells, {});
        secondary.clear();
        connections.clear();
        const bool sun_rays = settings.shadows && in.has_sun;
        const auto frame_seed = static_cast<std::uint32_t>(frame);
        for (std::size_t i = 0; i < cells; ++i) {
            Shaded s;
            if (!resolve(rays[i], hits[i], s)) continue;
            if (s.item->part == kPanePart) {
                ++(material_of(s).shading == Shading::Water ? stats.water : stats.glass);
            } else if (s.item->model->skinned) {
                ++stats.people;
            }
            Receiver& r = receivers[i];
            r = {s.point + s.normal, s.normal, rays[i].direction, static_cast<std::uint32_t>(secondary.size())};
            std::uint8_t* packed = pixel(2, i);
            const float depth = std::max(-transform_point(in.view, s.point).z, 1.0f);
            const auto z = static_cast<std::uint32_t>(
                std::clamp(std::log2(depth) / static_cast<float>(OE_RAY_DEPTH_LOG2_MAX), 0.0f, 1.0f) * 65535 +
                0.5f);
            packed[0] = static_cast<std::uint8_t>(z >> 8);
            packed[1] = static_cast<std::uint8_t>(z & 255);
            const Vec3 n = s.normal;
            const float inv = 1 / (std::abs(n.x) + std::abs(n.y) + std::abs(n.z));
            const float nx = n.x * inv, ny = n.y * inv;
            packed[2] = byte(0.5f + 0.5f * (n.z >= 0 ? nx : std::copysign(1 - std::abs(ny), nx)));
            packed[3] = byte(0.5f + 0.5f * (n.z >= 0 ? ny : std::copysign(1 - std::abs(nx), ny)));
            // The rays of one texel, in this order: sun, mirror, bounce.
            if (sun_rays) {
                secondary.push_back({r.p, kSolid, in.sun, static_cast<float>(OE_RAY_SUN_RANGE)});
            }
            if (settings.reflections) {
                secondary.push_back(
                    {r.p, kSolid, r.view - n * (2 * dot(n, r.view)), -kMirrorRange});
            }
            if (settings.indirect) {
                const Vec3 tangent = normalize(cross(n, std::abs(n.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{0, 1, 0}));
                const Vec3 bitangent = cross(n, tangent);
                const auto seed = static_cast<std::uint32_t>(i);
                const float r1 = hash(seed, frame_seed * 2), r2 = hash(seed, frame_seed * 2 + 1);
                for (unsigned j = 0; j < size.samples; ++j) {
                    const float u = (static_cast<float>(j) + r1) / static_cast<float>(size.samples);
                    const float angle =
                        static_cast<float>(j) * 2.39996323f + r2 * 2 * std::numbers::pi_v<float>;
                    const Vec3 radial = tangent * std::cos(angle) + bitangent * std::sin(angle);
                    secondary.push_back(
                        {r.p, kSolid, radial * std::sqrt(u) + n * std::sqrt(1 - u), -kBounceRange});
                }
            }
        }
        // Lamps: a 2 x 2 block of texels shares one transfer.
        for (std::size_t i = 0; i < cells; ++i) {
            const Receiver& r = receivers[i];
            if (r.n == Vec3{} || (i % w) % 2 || (i / w) % 2) continue;
            for (unsigned j = 0; j < stats.sources; ++j) {
                const RayLamp& lamp = in.lamps[j];
                const Vec3 to = lamp.origin - r.p;
                const float distance = length(to);
                if (!(distance > 2) || distance > kLampReach) continue;
                const Vec3 direction = to * (1 / distance);
                Connection link{static_cast<std::uint32_t>(i), j, 0xffffffffu, 0xffffffffu, {}};
                float range = distance - 1;
                // Up to the vehicle's own body only: it does not shade its lamps.
                if (lamp.body) range = body_entry(*lamp.body, r.p, direction, range);
                if (range > 1) {
                    link.direct = static_cast<std::uint32_t>(secondary.size());
                    secondary.push_back({r.p, kSolid, direction, range});
                }
                float best = 0;
                Ray back;
                for (const Patch& wall : walls[j]) {
                    const Vec3 d = wall.point - r.p;
                    const float d2 = dot(d, d);
                    if (d2 < 16 || d2 > kReturnReach * kReturnReach || dot(d, r.n) <= 0 ||
                        dot(d, wall.normal) >= 0) {
                        continue;
                    }
                    const float gain = -dot(d, r.n) * dot(d, wall.normal) / (d2 * (1 + d2 / kReturnFalloff));
                    if (gain <= best) continue;
                    best = gain;
                    const float dist = std::sqrt(d2);
                    back = {r.p, kSolid, d * (1 / dist), dist - 1};
                    link.colour = wall.colour * gain;
                }
                if (best > 0) {
                    link.bounce = static_cast<std::uint32_t>(secondary.size());
                    secondary.push_back(back);
                }
                connections.push_back(link);
            }
        }
        if (!cast(secondary, in.sun, secondary_hits)) return false;
        stats.rays += static_cast<unsigned>(secondary.size());

        bounce.assign(cells, {});
        moving.assign(cells, 0);
        pool.run(cells, 256, [&](std::size_t first, std::size_t end) {
            for (std::size_t i = first; i < end; ++i) {
                const Receiver& r = receivers[i];
                if (r.n == Vec3{}) continue;
                std::size_t at = r.first;
                std::uint8_t* light = pixel(0, i);
                Shaded s;
                const auto mover = [&](RayHit hit) {
                    const std::uint32_t m =
                        hit.valid() && hit.index() < items.size() ? items[hit.index()].mover : 0u;
                    if (m) moving[i] = 1;
                    return m;
                };
                if (sun_rays) {
                    const RayHit hit = secondary_hits[at++];
                    if (hit.valid()) {
                        light[3] = 255;
                        out.shadow_caster[i] = mover(hit);
                    }
                }
                if (settings.reflections) {
                    const Ray& ray = secondary[at];
                    const RayHit hit = secondary_hits[at++];
                    std::uint8_t* mirror = pixel(1, i);
                    if (resolve(ray, hit, s)) {
                        mirror[3] = 255;
                        out.mirror_caster[i] = mover(hit);
                        encode_colour(mirror, radiance(in, s, hit.shadowed(), true),
                                      static_cast<float>(OE_RAY_HDR_MAX));
                    }
                }
                if (settings.indirect) {
                    Vec3 sum{};
                    for (unsigned j = 0; j < size.samples; ++j, ++at) {
                        const RayHit hit = secondary_hits[at];
                        mover(hit);
                        if (resolve(secondary[at], hit, s)) sum = sum + radiance(in, s, hit.shadowed(), false);
                    }
                    bounce[i] = sum * (1.0f / static_cast<float>(size.samples));
                }
            }
        });
        for (std::size_t i = 0; i < cells; ++i) {
            if (pixel(0, i)[3]) ++stats.shadow_hits;
            if (pixel(1, i)[3]) ++stats.reflected;
            if (bounce[i] != Vec3{}) ++stats.indirect;
        }
        if (settings.indirect) {
            accumulate(out, w, h);
        } else {
            past_width = 0;
        }

        std::array<bool, kRayVehicles> blocked{}, returned{};
        for (const Connection& link : connections) {
            const std::size_t x = (link.cell % w) / 2 + (link.lamp % 2) * (w / 2);
            const std::size_t y = (link.cell / w) / 2 + ((link.lamp / 2) % 2) * (h / 2);
            std::uint8_t* transfer = pixel(3 + link.lamp / 4, y * w + x);
            if (link.direct != 0xffffffffu && secondary_hits[link.direct].valid()) {
                transfer[3] = 255;
                blocked[link.lamp] = true;
                ++stats.blocked;
            }
            if (link.bounce != 0xffffffffu && !secondary_hits[link.bounce].valid()) {
                encode_colour(transfer, link.colour, static_cast<float>(OE_RAY_TRANSFER_MAX));
                returned[link.lamp] = returned[link.lamp] || transfer[0] || transfer[1] || transfer[2];
                ++stats.bounces;
            }
        }
        for (unsigned j = 0; j < stats.sources; ++j) {
            if (blocked[j]) ++stats.casting;
            if (returned[j]) ++stats.returning;
        }
        if (!bake_occlusion(in, out, size.tiles)) return false;
        stats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return true;
    }

    // Averages the diffuse bounce over updates, rejecting history from another surface, clamping
    // it to what is around now and trusting it less where something moves, then smooths it.
    void accumulate(RayOutput& out, unsigned w, unsigned h) {
        const std::size_t cells = std::size_t{w} * h;
        const bool history = past_width == w && past_height == h && past.size() == cells;
        present.assign(cells, {});
        const Mat4& vp = past_projection;
        pool.run(cells, 256, [&](std::size_t first, std::size_t end) {
            for (std::size_t i = first; i < end; ++i) {
                const Receiver& r = receivers[i];
                if (r.n == Vec3{}) continue;
                Past& now = present[i];
                now = {r.p, r.n, bounce[i], 1, moving[i] != 0};
                if (!history) continue;
                const auto row = [&](std::size_t k) {
                    return vp.m[k][0] * r.p.x + vp.m[k][1] * r.p.y + vp.m[k][2] * r.p.z + vp.m[k][3];
                };
                const float depth = row(3);
                if (!(depth > 0)) continue;
                const float u = 0.5f + 0.5f * row(0) / depth, v = 0.5f - 0.5f * row(1) / depth;
                if (!(u >= 0 && u < 1 && v >= 0 && v < 1)) continue;
                const auto x = static_cast<std::size_t>(u * static_cast<float>(w));
                const auto y = static_cast<std::size_t>(v * static_cast<float>(h));
                const Past& before = past[y * w + x];
                if (!(before.count > 0) || dot(before.normal, r.n) < 0.9f ||
                    length(before.point - r.p) > 4 + 0.015f * depth) {
                    continue;
                }
                Vec3 low = bounce[i], high = bounce[i];
                const std::size_t cx = i % w, cy = i / w;
                for (std::size_t ny = cy ? cy - 1 : 0; ny <= std::min<std::size_t>(cy + 1, h - 1); ++ny) {
                    for (std::size_t nx = cx ? cx - 1 : 0; nx <= std::min<std::size_t>(cx + 1, w - 1); ++nx) {
                        const Vec3 c = bounce[ny * w + nx];
                        low = {std::min(low.x, c.x), std::min(low.y, c.y), std::min(low.z, c.z)};
                        high = {std::max(high.x, c.x), std::max(high.y, c.y), std::max(high.z, c.z)};
                    }
                }
                const Vec3 kept{std::clamp(before.colour.x, low.x, high.x),
                                std::clamp(before.colour.y, low.y, high.y),
                                std::clamp(before.colour.z, low.z, high.z)};
                now.count = std::min(before.count + 1, kMaxHistory);
                float weight = 1 / now.count;
                if (now.moving || before.moving) weight = std::max(weight, kMovingWeight);
                now.colour = lerp(kept, bounce[i], weight);
            }
        });
        filtered.assign(cells, {});
        pool.run(cells, 256, [&](std::size_t first, std::size_t end) {
            for (std::size_t i = first; i < end; ++i) {
                const Past& centre = present[i];
                if (!(centre.count > 0)) continue;
                const std::size_t cx = i % w, cy = i / w;
                Vec3 sum{};
                float total = 0;
                for (std::size_t ny = cy ? cy - 1 : 0; ny <= std::min<std::size_t>(cy + 1, h - 1); ++ny) {
                    for (std::size_t nx = cx ? cx - 1 : 0; nx <= std::min<std::size_t>(cx + 1, w - 1); ++nx) {
                        const Past& p = present[ny * w + nx];
                        if (!(p.count > 0) || dot(p.normal, centre.normal) < 0.85f ||
                            std::abs(dot(p.point - centre.point, centre.normal)) > 20) {
                            continue;
                        }
                        const float weight = ny == cy && nx == cx ? 4.0f : ny == cy || nx == cx ? 2.0f : 1.0f;
                        sum = sum + p.colour * weight;
                        total += weight;
                    }
                }
                filtered[i] = total > 0 ? sum * (1 / total) : centre.colour;
                encode_colour(out.pixels.data() + 4 * i, filtered[i], static_cast<float>(OE_RAY_HDR_MAX));
            }
        });
        past.swap(present);
        past_projection = out.projection;
        past_width = w;
        past_height = h;
    }
};

RayTracer::RayTracer(std::unique_ptr<RayBackend> backend, RayBackendKind kind, RayPool& pool)
    : impl_(std::make_unique<Impl>(std::move(backend), kind, pool)) {}
RayTracer::~RayTracer() = default;

bool RayTracer::trace(const RayInput& input, RayOutput& output) {
    if (impl_->trace(input, output)) return true;
    error_ = impl_->backend->error();
    if (error_.empty()) error_ = "Ray tracing failed";
    return false;
}

RayWorker::RayWorker(Factory hardware)
    : hardware_(std::move(hardware)) {
    const unsigned cores = std::thread::hardware_concurrency();
    pool_ = std::make_unique<RayPool>(std::clamp(cores > 3 ? cores - 3 : 1u, 1u, 8u));
    thread_ = std::thread([this] { loop(); });
}

RayWorker::~RayWorker() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

bool RayWorker::idle() const {
    const std::lock_guard lock(mutex_);
    return state_ == State::Idle;
}

void RayWorker::submit() {
    {
        const std::lock_guard lock(mutex_);
        state_ = State::Queued;
    }
    wake_.notify_all();
}

bool RayWorker::take(RayOutput& output, bool wait) {
    std::unique_lock lock(mutex_);
    if (wait) {
        done_.wait(lock, [this] { return state_ != State::Queued; });
    }
    if (state_ != State::Done) return false;
    std::swap(output, result_);
    state_ = State::Idle;
    return true;
}

void RayWorker::loop() {
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || state_ == State::Queued; });
            if (stop_) break;
        }
        run();
        {
            const std::lock_guard lock(mutex_);
            state_ = State::Done;
        }
        done_.notify_all();
    }
    tracer_.reset(); // the device goes on the thread that used it
}

void RayWorker::make_tracer() {
    if (input_.settings.mode != mode_) {
        mode_ = input_.settings.mode;
        failures_ = 0;
        no_hardware_ = false;
        reason_.clear();
    }
    std::unique_ptr<RayBackend> backend;
    auto kind = RayBackendKind::Cpu;
    if (mode_ == RayMode::Gpu && !no_hardware_ && failures_ < kRetries && hardware_) {
        std::string why;
        backend = hardware_(why);
        if (backend) {
            kind = RayBackendKind::Gpu;
        } else {
            no_hardware_ = true;
            reason_ = why;
        }
    }
    if (!backend) backend = make_cpu_ray_backend(*pool_);
    tracer_ = std::make_unique<RayTracer>(std::move(backend), kind, *pool_);
}

void RayWorker::run() {
    for (unsigned attempt = 0; attempt <= kRetries; ++attempt) {
        if (!tracer_ || input_.settings.mode != mode_) make_tracer();
        if (tracer_->trace(input_, result_)) {
            result_.stats.reason = reason_;
            return;
        }
        reason_ = tracer_->error();
        tracer_.reset();
        ++failures_;
    }
    result_.pixels.clear();
    result_.movers.clear();
    result_.occlusion_changed = false;
    result_.stats = {};
    result_.stats.reason = reason_;
}

} // namespace oe::render

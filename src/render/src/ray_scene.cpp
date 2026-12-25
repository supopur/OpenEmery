#include "oe/render/ray_scene.hpp"

#include "oe/render/math.hpp"
#include "oe/render/mesh.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace oe::render {

Vec3 ray_vertex(const SkinnedVertex& v, std::span<const float> palette) {
    const auto& base = v.influence[0];
    if (base.w <= 0) return {base.x, base.y, base.z};
    Vec3 p{};
    for (unsigned i = 0; i < kMaxSkinInfluences; ++i) {
        const auto& a = v.influence[i];
        const std::size_t offset = v.bones[i] * std::size_t{12};
        if (!(a.w > 0) || offset + 12 > palette.size()) continue;
        const auto row = [&](std::size_t r) {
            const float* m = palette.data() + offset + r * 4;
            return m[0] * a.x + m[1] * a.y + m[2] * a.z + m[3];
        };
        p = p + Vec3{row(0), row(1), row(2)} * a.w;
    }
    return p;
}

Ray camera_ray(const Mat4& view, const Mat4& projection, Vec3 eye, Vec2 uv) {
    const Vec3 local{(2 * uv.x - 1) / projection.m[0][0], (1 - 2 * uv.y) / projection.m[1][1], -1};
    const auto axis = [&](std::size_t i) {
        return view.m[0][i] * local.x + view.m[1][i] * local.y - view.m[2][i];
    };
    Ray ray;
    ray.origin = eye;
    ray.direction = normalize({axis(0), axis(1), axis(2)});
    ray.range = 4000000;
    return ray;
}

RaySurface ray_surface(const Ray& ray, Vec3 a, Vec3 b, Vec3 c) {
    auto n = normalize(cross(b - a, c - a));
    if (dot(n, ray.direction) > 0) n = n * -1.0f;
    const float cos = dot(n, ray.direction);
    if (!(cos < -1e-7f)) return {};
    const float distance = dot(n, a - ray.origin) / cos;
    if (!(distance > 0 && distance <= std::abs(ray.range) * 1.001f)) return {};
    return {ray.origin + ray.direction * distance, n, distance};
}

RayPool::RayPool(unsigned threads) {
    for (unsigned i = 0; i < threads; ++i) {
        threads_.emplace_back([this] { loop(); });
    }
}

RayPool::~RayPool() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    for (auto& t : threads_) {
        t.join();
    }
}

void RayPool::work() {
    for (;;) {
        const std::size_t first = next_.fetch_add(grain_);
        if (first >= count_) return;
        (*job_)(first, std::min(first + grain_, count_));
    }
}

void RayPool::run(std::size_t count, std::size_t grain,
                  const std::function<void(std::size_t, std::size_t)>& job) {
    if (threads_.empty() || count <= grain) {
        if (count) job(0, count);
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        job_ = &job;
        count_ = count;
        grain_ = std::max<std::size_t>(grain, 1);
        next_ = 0;
        busy_ = threads_.size();
        ++generation_;
    }
    wake_.notify_all();
    work();
    std::unique_lock lock(mutex_);
    done_.wait(lock, [this] { return busy_ == 0; });
    job_ = nullptr;
}

void RayPool::loop() {
    std::uint64_t seen = 0;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop_ || generation_ != seen; });
            if (stop_) return;
            seen = generation_;
        }
        work();
        const std::lock_guard lock(mutex_);
        if (--busy_ == 0) done_.notify_one();
    }
}

namespace {

constexpr unsigned kBins = 12;
constexpr unsigned kLeaf = 4;
constexpr unsigned kMaxDepth = 56; // the traversal stack holds more
constexpr std::size_t kStack = 64;

struct Box {
    Vec3 min{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
             std::numeric_limits<float>::max()};
    Vec3 max{-std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(),
             -std::numeric_limits<float>::max()};
    void add(Vec3 p) {
        min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
        max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
    }
    void add(const Box& b) {
        add(b.min);
        add(b.max);
    }
    float area() const {
        const Vec3 d = max - min;
        return d.x < 0 ? 0.0f : d.x * d.y + d.y * d.z + d.z * d.x;
    }
};

float axis_of(Vec3 v, unsigned axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

// Preorder: the left child follows its parent. A leaf has count > 0.
struct Node {
    Box box;
    std::uint32_t first = 0; // leaf: first in `order`; inner: the right child
    std::uint32_t count = 0;
};

struct Bvh {
    std::vector<Node> nodes;
    std::vector<std::uint32_t> order;

    void build(const std::vector<Box>& boxes) {
        nodes.clear();
        order.resize(boxes.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<std::uint32_t>(i);
        if (boxes.empty()) return;
        nodes.reserve(boxes.size() * 2);
        split(boxes, 0, static_cast<std::uint32_t>(boxes.size()), 0);
    }

    void split(const std::vector<Box>& boxes, std::uint32_t first, std::uint32_t end, unsigned depth) {
        const std::size_t at = nodes.size();
        nodes.emplace_back();
        Box box, centres;
        for (std::uint32_t i = first; i < end; ++i) {
            const Box& b = boxes[order[i]];
            box.add(b);
            centres.add((b.min + b.max) * 0.5f);
        }
        nodes[at] = {box, first, end - first};
        const std::uint32_t n = end - first;
        if (n <= kLeaf || depth >= kMaxDepth) return;
        const Vec3 size = centres.max - centres.min;
        unsigned axis = 0;
        if (size.y > size.x) axis = 1;
        if (size.z > axis_of(size, axis)) axis = 2;
        const float low = axis_of(centres.min, axis), span = axis_of(size, axis);
        if (!(span > 0)) return;
        const auto bin_of = [&](std::uint32_t i) {
            const Box& b = boxes[i];
            const float c = (axis_of(b.min, axis) + axis_of(b.max, axis)) * 0.5f;
            const float t = std::clamp((c - low) / span * static_cast<float>(kBins), 0.0f,
                                       static_cast<float>(kBins - 1));
            return static_cast<unsigned>(t);
        };
        std::array<Box, kBins> bins{};
        std::array<std::uint32_t, kBins> counts{};
        for (std::uint32_t i = first; i < end; ++i) {
            const unsigned b = bin_of(order[i]);
            bins[b].add(boxes[order[i]]);
            ++counts[b];
        }
        std::array<float, kBins> right_cost{};
        Box sweep;
        std::uint32_t seen = 0;
        for (unsigned b = kBins - 1; b > 0; --b) {
            sweep.add(bins[b]);
            seen += counts[b];
            right_cost[b] = sweep.area() * static_cast<float>(seen);
        }
        sweep = Box{};
        seen = 0;
        float best = std::numeric_limits<float>::max();
        unsigned cut = 0;
        for (unsigned b = 0; b + 1 < kBins; ++b) {
            sweep.add(bins[b]);
            seen += counts[b];
            if (seen == 0 || seen == n) continue;
            const float cost = sweep.area() * static_cast<float>(seen) + right_cost[b + 1];
            if (cost < best) {
                best = cost;
                cut = b + 1;
            }
        }
        if (cut == 0) return;
        const auto middle = std::partition(order.begin() + first, order.begin() + end,
                                           [&](std::uint32_t i) { return bin_of(i) < cut; });
        const auto mid = static_cast<std::uint32_t>(middle - order.begin());
        if (mid == first || mid == end) return;
        split(boxes, first, mid, depth + 1);
        const auto right = static_cast<std::uint32_t>(nodes.size());
        split(boxes, mid, end, depth + 1);
        nodes[at].first = right;
        nodes[at].count = 0;
    }

    // Distance to where the ray enters the box, or a negative value if it misses it.
    static float enter(const Box& b, Vec3 origin, Vec3 inverse, float limit) {
        const float x0 = (b.min.x - origin.x) * inverse.x, x1 = (b.max.x - origin.x) * inverse.x;
        const float y0 = (b.min.y - origin.y) * inverse.y, y1 = (b.max.y - origin.y) * inverse.y;
        const float z0 = (b.min.z - origin.z) * inverse.z, z1 = (b.max.z - origin.z) * inverse.z;
        const float near = std::max({std::min(x0, x1), std::min(y0, y1), std::min(z0, z1), 0.0f});
        const float far = std::min({std::max(x0, x1), std::max(y0, y1), std::max(z0, z1), limit});
        return near <= far * 1.000001f ? near : -1.0f;
    }

    // Calls leaf(primitive) for what the ray may reach within `limit`, nearest subtrees first;
    // leaf lowers `limit` on a hit and returns true to stop.
    template <class F> bool walk(Vec3 origin, Vec3 direction, float& limit, F&& leaf) const {
        if (nodes.empty()) return false;
        const auto inv = [](float d) { return 1.0f / (std::abs(d) > 1e-12f ? d : std::copysign(1e-12f, d)); };
        const Vec3 inverse{inv(direction.x), inv(direction.y), inv(direction.z)};
        std::array<std::uint32_t, kStack> stack{};
        std::size_t depth = 0;
        std::uint32_t at = 0;
        if (enter(nodes[0].box, origin, inverse, limit) < 0) return false;
        for (;;) {
            const Node& node = nodes[at];
            if (node.count) {
                for (std::uint32_t i = node.first; i < node.first + node.count; ++i) {
                    if (leaf(order[i])) return true;
                }
            } else {
                std::uint32_t a = at + 1, b = node.first;
                float da = enter(nodes[a].box, origin, inverse, limit);
                float db = enter(nodes[b].box, origin, inverse, limit);
                if (db >= 0 && (da < 0 || db < da)) {
                    std::swap(a, b);
                    std::swap(da, db);
                }
                if (da >= 0) {
                    if (db >= 0 && depth < stack.size()) stack[depth++] = b;
                    at = a;
                    continue;
                }
            }
            if (!depth) return false;
            at = stack[--depth];
        }
    }
};

struct CpuMesh {
    std::vector<Vec3> positions;
    std::vector<std::uint32_t> indices;
    Bvh bvh;
    bool opaque = true;
};

struct CpuInstance {
    const CpuMesh* mesh = nullptr;
    std::uint32_t mask = 0, face_offset = OE_RAY_OPAQUE;
    float rows[3][4]{};    // local to world
    float inverse[3][4]{}; // world to local
};

Vec3 apply(const float (&m)[3][4], Vec3 p, float w) {
    return {m[0][0] * p.x + m[0][1] * p.y + m[0][2] * p.z + m[0][3] * w,
            m[1][0] * p.x + m[1][1] * p.y + m[1][2] * p.z + m[1][3] * w,
            m[2][0] * p.x + m[2][1] * p.y + m[2][2] * p.z + m[2][3] * w};
}

bool invert(const float (&a)[3][4], float (&out)[3][4]) {
    const float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    const float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
    const float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    const float det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (!(std::abs(det) > 1e-12f)) return false;
    const float d = 1 / det;
    out[0][0] = c00 * d;
    out[1][0] = c01 * d;
    out[2][0] = c02 * d;
    out[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * d;
    out[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * d;
    out[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * d;
    out[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * d;
    out[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * d;
    out[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * d;
    for (std::size_t r = 0; r < 3; ++r) {
        out[r][3] = -(out[r][0] * a[0][3] + out[r][1] * a[1][3] + out[r][2] * a[2][3]);
    }
    return true;
}

class CpuRays final : public RayBackend {
  public:
    explicit CpuRays(RayPool& pool) : pool_(pool) {}
    std::string name() const override { return "CPU BVH"; }
    const std::string& error() const override { return error_; }

    bool set_mesh(std::uint32_t id, const RayMeshData& data) override {
        CpuMesh& mesh = meshes_[id];
        mesh.positions.assign(data.positions.begin(), data.positions.end());
        mesh.indices.assign(data.indices.begin(), data.indices.end());
        mesh.opaque = data.opaque;
        boxes_.clear();
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            Box box;
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t v = mesh.indices[i + k];
                box.add(v < mesh.positions.size() ? mesh.positions[v] : Vec3{});
            }
            boxes_.push_back(box);
        }
        mesh.bvh.build(boxes_);
        return true;
    }

    void remove_mesh(std::uint32_t id) override { meshes_.erase(id); }

    bool set_alpha(std::span<const RayFace> faces, std::span<const std::uint32_t> masks) override {
        faces_.assign(faces.begin(), faces.end());
        masks_.assign(masks.begin(), masks.end());
        return true;
    }

    bool set_scene(std::span<const RayInstance> instances) override {
        instances_.assign(instances.size(), {});
        boxes_.clear();
        for (std::size_t i = 0; i < instances.size(); ++i) {
            const RayInstance& in = instances[i];
            CpuInstance& out = instances_[i];
            const auto found = meshes_.find(in.mesh);
            Box box;
            if (found != meshes_.end() && !found->second.bvh.nodes.empty() && invert(in.rows, out.inverse)) {
                out.mesh = &found->second;
                out.mask = in.mask;
                out.face_offset = in.face_offset;
                std::copy_n(&in.rows[0][0], 12, &out.rows[0][0]);
                const Box& local = found->second.bvh.nodes[0].box;
                for (unsigned c = 0; c < 8; ++c) {
                    box.add(apply(in.rows,
                                  {c & 1 ? local.max.x : local.min.x, c & 2 ? local.max.y : local.min.y,
                                   c & 4 ? local.max.z : local.min.z},
                                  1.0f));
                }
            } else {
                box.add(Vec3{});
            }
            boxes_.push_back(box);
        }
        top_.build(boxes_);
        return true;
    }

    bool trace(std::span<const Ray> rays, Vec3 sun, std::span<RayHit> hits) override {
        if (hits.size() != rays.size()) {
            error_ = "hit buffer does not fit the rays";
            return false;
        }
        pool_.run(rays.size(), 512, [&](std::size_t first, std::size_t end) {
            for (std::size_t i = first; i < end; ++i) {
                const Ray& r = rays[i];
                float limit = std::abs(r.range);
                RayHit hit = cast(r.origin, r.direction, limit, r.mask, false);
                if (hit.instance && r.range < 0) {
                    float far = static_cast<float>(OE_RAY_SUN_RANGE);
                    const Vec3 from =
                        r.origin + r.direction * (limit - static_cast<float>(OE_RAY_SUN_BIAS));
                    if (cast(from, sun, far, OE_RAY_MASK_STATIC | OE_RAY_MASK_DYNAMIC, true).instance) {
                        hit.instance |= static_cast<std::uint32_t>(OE_RAY_SHADOW_BIT);
                    }
                }
                hits[i] = hit;
            }
        });
        return true;
    }

  private:
    bool covered(std::uint32_t face_offset, std::uint32_t primitive, float u, float v) const {
        if (face_offset == OE_RAY_OPAQUE) return true;
        const std::size_t at = std::size_t{face_offset} + primitive;
        if (at >= faces_.size()) return true;
        const RayFace& f = faces_[at];
        if (f.mask == OE_RAY_OPAQUE) return true;
        const float w = 1 - u - v;
        const float s = f.uv[0].x * w + f.uv[1].x * u + f.uv[2].x * v;
        const float t = f.uv[0].y * w + f.uv[1].y * u + f.uv[2].y * v;
        const auto texel = [](float c) {
            const float at_texel = (c - std::floor(c)) * static_cast<float>(OE_RAY_ALPHA_SIDE);
            return std::min(static_cast<std::uint32_t>(at_texel > 0 ? at_texel : 0.0f),
                            static_cast<std::uint32_t>(OE_RAY_ALPHA_SIDE - 1));
        };
        const std::uint32_t bit = texel(t) * OE_RAY_ALPHA_SIDE + texel(s);
        const std::size_t word = std::size_t{f.mask} * OE_RAY_ALPHA_WORDS + bit / 32;
        return word >= masks_.size() || (masks_[word] >> (bit % 32) & 1u) != 0;
    }

    RayHit cast(Vec3 origin, Vec3 direction, float& limit, std::uint32_t mask, bool any) const {
        RayHit hit;
        top_.walk(origin, direction, limit, [&](std::uint32_t index) {
            const CpuInstance& in = instances_[index];
            if (!in.mesh || (in.mask & mask) == 0) return false;
            // The same parameter in local space: the direction is not renormalized.
            const Vec3 o = apply(in.inverse, origin, 1.0f), d = apply(in.inverse, direction, 0.0f);
            const CpuMesh& mesh = *in.mesh;
            return mesh.bvh.walk(o, d, limit, [&](std::uint32_t tri) {
                const std::size_t base = std::size_t{tri} * 3;
                const std::uint32_t ia = mesh.indices[base], ib = mesh.indices[base + 1],
                                    ic = mesh.indices[base + 2];
                if (std::max({ia, ib, ic}) >= mesh.positions.size()) return false;
                const Vec3 a = mesh.positions[ia];
                const Vec3 e = mesh.positions[ib] - a, f = mesh.positions[ic] - a, h = cross(d, f);
                const float det = dot(e, h);
                if (!(std::abs(det) > 1e-12f)) return false;
                const Vec3 s = o - a;
                const float u = dot(s, h) / det;
                if (u < 0 || u > 1) return false;
                const Vec3 q = cross(s, e);
                const float v = dot(d, q) / det;
                if (v < 0 || u + v > 1) return false;
                const float distance = dot(f, q) / det;
                if (!(distance > static_cast<float>(OE_RAY_MIN_DISTANCE) && distance < limit)) return false;
                if (!mesh.opaque && !covered(in.face_offset, tri, u, v)) return false;
                limit = distance;
                hit = {index + 1u, tri};
                return any;
            });
        });
        return hit;
    }

    RayPool& pool_;
    std::unordered_map<std::uint32_t, CpuMesh> meshes_; // element addresses stay valid
    std::vector<CpuInstance> instances_;
    Bvh top_;
    std::vector<Box> boxes_;
    std::vector<RayFace> faces_;
    std::vector<std::uint32_t> masks_;
    std::string error_;
};

} // namespace

std::unique_ptr<RayBackend> make_cpu_ray_backend(RayPool& pool) {
    return std::make_unique<CpuRays>(pool);
}

} // namespace oe::render

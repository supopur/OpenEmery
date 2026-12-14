#include "oe/render/instances.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace oe::render {
namespace {

Vec4 world_sphere(const Mat4& m, const Vec4& local) {
    const Vec3 c = transform_point(m, {local.x, local.y, local.z});
    float scale = 0;
    for (int r = 0; r < 3; ++r) {
        scale = std::max(scale, m.m[0][r] * m.m[0][r] + m.m[1][r] * m.m[1][r] + m.m[2][r] * m.m[2][r]);
    }
    return {c.x, c.y, c.z, local.w * std::sqrt(scale)};
}

template <typename T> void permute(std::vector<T>& v, const std::vector<std::uint32_t>& order) {
    std::vector<T> out;
    out.reserve(v.size());
    for (const auto i : order) {
        out.push_back(v[i]);
    }
    v = std::move(out);
}

} // namespace

GpuInstance make_gpu_instance(const Mat4& transform, std::uint32_t bone_base) {
    GpuInstance g;
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            g.rows[r][c] = transform.m[r][c];
        }
    }
    g.bone_base = bone_base;
    return g;
}

void DrawList::add(std::uint32_t mesh, const GpuInstance& instance) {
    if (ranges.empty() || ranges.back().mesh != mesh) {
        ranges.push_back({mesh, static_cast<std::uint32_t>(instances.size()), 0});
    }
    instances.push_back(instance);
    ++ranges.back().count;
}

InstanceSet::Id InstanceSet::add(std::uint32_t mesh, const Mat4& transform, const Aabb& bounds,
                                 std::uint32_t bone_base) {
    const Vec3 c = (bounds.min + bounds.max) * 0.5f;
    const Vec4 local{c.x, c.y, c.z, length(bounds.max - bounds.min) * 0.5f};
    const auto id = static_cast<Id>(slot_of_id_.size());
    slot_of_id_.push_back(static_cast<std::uint32_t>(mesh_.size()));
    id_of_slot_.push_back(id);
    if (!mesh_.empty() && mesh < mesh_.back()) {
        sorted_ = false;
    }
    mesh_.push_back(mesh);
    gpu_.push_back(make_gpu_instance(transform, bone_base));
    local_sphere_.push_back(local);
    sphere_.push_back(world_sphere(transform, local));
    return id;
}

void InstanceSet::set_transform(Id id, const Mat4& transform) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    const std::uint32_t s = slot_of_id_[id];
    const std::uint32_t bone_base = gpu_[s].bone_base;
    gpu_[s] = make_gpu_instance(transform, bone_base);
    sphere_[s] = world_sphere(transform, local_sphere_[s]);
}

void InstanceSet::set_bone_base(Id id, std::uint32_t bone_base) {
    if (id < slot_of_id_.size()) {
        gpu_[slot_of_id_[id]].bone_base = bone_base;
    }
}

void InstanceSet::set_mesh(Id id, std::uint32_t mesh) {
    if (id < slot_of_id_.size()) {
        mesh_[slot_of_id_[id]] = mesh;
        sorted_ = false;
    }
}

Aabb InstanceSet::bounds() const {
    if (sphere_.empty()) {
        return {};
    }
    Aabb b{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (const Vec4& s : sphere_) {
        b.min = {std::min(b.min.x, s.x - s.w), std::min(b.min.y, s.y - s.w), std::min(b.min.z, s.z - s.w)};
        b.max = {std::max(b.max.x, s.x + s.w), std::max(b.max.y, s.y + s.w), std::max(b.max.z, s.z + s.w)};
    }
    return b;
}

void InstanceSet::sort() {
    std::vector<std::uint32_t> order(mesh_.size());
    std::iota(order.begin(), order.end(), 0u);
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return mesh_[a] < mesh_[b]; });
    permute(mesh_, order);
    permute(gpu_, order);
    permute(sphere_, order);
    permute(local_sphere_, order);
    permute(id_of_slot_, order);
    for (std::uint32_t s = 0; s < id_of_slot_.size(); ++s) {
        slot_of_id_[id_of_slot_[s]] = s;
    }
    sorted_ = true;
}

void InstanceSet::cull(const Frustum& frustum, DrawList& out) {
    if (!sorted_) {
        sort();
    }
    out.clear();
    const std::size_t n = mesh_.size();
    out.instances.reserve(n); // at most everything is visible: no growth while the view changes
    out.ranges.reserve(n);
    for (std::size_t s = 0; s < n; ++s) {
        const Vec4& sp = sphere_[s];
        if (sphere_visible(frustum, {sp.x, sp.y, sp.z}, sp.w)) {
            out.add(mesh_[s], gpu_[s]);
        }
    }
}

} // namespace oe::render

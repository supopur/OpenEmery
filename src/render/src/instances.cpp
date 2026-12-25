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

constexpr std::uint8_t kDynamic = 1;
constexpr std::uint8_t kCastsShadow = 2;           // also used by InstanceSet::for_each
constexpr std::uint8_t kHidden = 4;                // also used by InstanceSet::for_each
constexpr std::size_t kMaxStaticChanges = 1 << 16; // beyond this, everything counts as changed

void set_rows(GpuInstance& g, const Mat4& transform) {
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 4; ++c) {
            g.rows[r][c] = transform.m[r][c];
        }
    }
}

} // namespace

GpuInstance make_gpu_instance(const Mat4& transform, std::uint32_t bone_base) {
    GpuInstance g;
    set_rows(g, transform);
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
                                 std::uint32_t bone_base, Mobility mobility, bool casts_shadow) {
    const Vec3 c = (bounds.min + bounds.max) * 0.5f;
    const Vec4 local{c.x, c.y, c.z, length(bounds.max - bounds.min) * 0.5f};
    const auto id = static_cast<Id>(slot_of_id_.size());
    slot_of_id_.push_back(static_cast<std::uint32_t>(mesh_.size()));
    id_of_slot_.push_back(id);
    const std::uint8_t flags = static_cast<std::uint8_t>((mobility == Mobility::Dynamic ? kDynamic : 0) |
                                                         (casts_shadow ? kCastsShadow : 0));
    // Appending keeps the order (static before dynamic, then by mesh) or marks it for sorting.
    const bool dynamic = (flags & kDynamic) != 0;
    const bool last_dynamic = !flags_.empty() && (flags_.back() & kDynamic) != 0;
    if (!mesh_.empty() &&
        (last_dynamic && !dynamic ? true : last_dynamic == dynamic && mesh < mesh_.back())) {
        sorted_ = false;
    } else if (sorted_ && (!dynamic || !last_dynamic)) {
        first_dynamic_ = dynamic ? mesh_.size() : mesh_.size() + 1;
    }
    mesh_.push_back(mesh);
    flags_.push_back(flags);
    gpu_.push_back(make_gpu_instance(transform, bone_base));
    local_sphere_.push_back(local);
    sphere_.push_back(world_sphere(transform, local));
    note_static_change(static_cast<std::uint32_t>(mesh_.size() - 1));
    return id;
}

void InstanceSet::reserve(std::size_t count) {
    mesh_.reserve(count);
    flags_.reserve(count);
    gpu_.reserve(count);
    sphere_.reserve(count);
    local_sphere_.reserve(count);
    id_of_slot_.reserve(count);
    slot_of_id_.reserve(count);
}

void InstanceSet::note_static_change(std::uint32_t slot) {
    if ((flags_[slot] & (kDynamic | kCastsShadow)) != kCastsShadow || static_changes_overflow_) {
        return;
    }
    if (static_changes_.size() >= kMaxStaticChanges) {
        static_changes_overflow_ = true;
        static_changes_.clear();
        return;
    }
    static_changes_.push_back(sphere_[slot]);
}

bool InstanceSet::take_static_changes(std::vector<Vec4>& out) {
    const bool ok = !static_changes_overflow_;
    out.insert(out.end(), static_changes_.begin(), static_changes_.end());
    static_changes_.clear();
    static_changes_overflow_ = false;
    return ok;
}

std::size_t InstanceSet::dynamic_count() const {
    return static_cast<std::size_t>(
        std::count_if(flags_.begin(), flags_.end(), [](std::uint8_t f) { return (f & kDynamic) != 0; }));
}

void InstanceSet::set_transform(Id id, const Mat4& transform) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    const std::uint32_t s = slot_of_id_[id];
    note_static_change(s); // the old place
    set_rows(gpu_[s], transform);
    sphere_[s] = world_sphere(transform, local_sphere_[s]);
    note_static_change(s); // the new place
}

void InstanceSet::set_bone_base(Id id, std::uint32_t bone_base) {
    if (id < slot_of_id_.size()) {
        gpu_[slot_of_id_[id]].bone_base = bone_base;
    }
}

Vec4 InstanceSet::sphere(Id id) const {
    return id < slot_of_id_.size() ? sphere_[slot_of_id_[id]] : Vec4{};
}

std::optional<InstanceSet::Drawable> InstanceSet::drawable(Id id) const {
    if (id >= slot_of_id_.size()) {
        return std::nullopt;
    }
    const std::uint32_t s = slot_of_id_[id];
    if ((flags_[s] & kHidden) != 0) {
        return std::nullopt;
    }
    return Drawable{mesh_[s], gpu_[s], sphere_[s]};
}

std::optional<InstanceSet::Pick> InstanceSet::pick(Vec3 origin, Vec3 direction, float max_radius) const {
    std::optional<Pick> best;
    for (std::size_t s = 0; s < sphere_.size(); ++s) {
        const Vec4& sp = sphere_[s];
        if (sp.w <= 0 || sp.w > max_radius || (flags_[s] & kHidden) != 0) {
            continue;
        }
        const Vec3 rel{sp.x - origin.x, sp.y - origin.y, sp.z - origin.z};
        const float along = dot(rel, direction);
        const float d2 = dot(rel, rel) - along * along;
        if (d2 > sp.w * sp.w || along + sp.w < 0) {
            continue;
        }
        const float enter = along - std::sqrt(std::max(0.0f, sp.w * sp.w - d2));
        if (!best || enter < best->distance) {
            best = Pick{id_of_slot_[s], sp, enter};
        }
    }
    return best;
}

void InstanceSet::find_inside(Vec3 center, float radius, float max_radius, std::vector<Id>& out) const {
    for (std::size_t s = 0; s < sphere_.size(); ++s) {
        const Vec4& sp = sphere_[s];
        const Vec3 rel{sp.x - center.x, sp.y - center.y, sp.z - center.z};
        if (sp.w > 0 && sp.w <= max_radius && dot(rel, rel) <= radius * radius &&
            (flags_[s] & kHidden) == 0) {
            out.push_back(id_of_slot_[s]);
        }
    }
}

void InstanceSet::set_burn_stage(Id id, std::uint8_t stage) {
    if (id < slot_of_id_.size()) {
        auto& burn = gpu_[slot_of_id_[id]].burn;
        burn = std::fmod(burn, 2.0f) + 2.0f * std::min<std::uint8_t>(stage, 2);
    }
}

void InstanceSet::set_burn(Id id, float burn, float heat) {
    if (id < slot_of_id_.size()) {
        GpuInstance& g = gpu_[slot_of_id_[id]];
        g.burn = 2.0f * std::floor(g.burn * 0.5f) + std::clamp(burn, 0.0f, 1.0f);
        g.heat = std::clamp(heat, 0.0f, 1.0f);
    }
}

void InstanceSet::set_heat(Id id, float heat) {
    if (id < slot_of_id_.size()) {
        gpu_[slot_of_id_[id]].heat = std::clamp(heat, 0.0f, 1.0f);
    }
}

void InstanceSet::set_snow(Id id, float snow) {
    if (id < slot_of_id_.size()) {
        gpu_[slot_of_id_[id]].snow =
            snow <= -2.5f   ? kSnowOnHouse
            : snow <= -1.5f ? kSnowOnScenery
            : snow < 0.0f   ? kSnowFromGround
                            : std::min(snow, 1.0f);
    }
}

void InstanceSet::replace_geometry(Id id, std::uint32_t mesh, const Aabb& bounds) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    Mat4 world;
    const auto& instance = gpu_[slot_of_id_[id]];
    for (int r = 0; r < 3; ++r) {
        std::copy_n(instance.rows[r], 4, world.m[r].begin());
    }
    replace_geometry(id, mesh, bounds, world);
}

void InstanceSet::replace_geometry(Id id, std::uint32_t mesh, const Aabb& bounds, const Mat4& transform) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    const Vec3 c = (bounds.min + bounds.max) * 0.5f;
    local_sphere_[slot_of_id_[id]] = {c.x, c.y, c.z, length(bounds.max - bounds.min) * 0.5f};
    set_mesh(id, mesh);
    set_transform(id, transform);
}

void InstanceSet::set_mesh(Id id, std::uint32_t mesh) {
    // A settled door may request its cached pose on every frame.
    if (id >= slot_of_id_.size() || mesh_[slot_of_id_[id]] == mesh) {
        return;
    }
    const std::uint32_t slot = slot_of_id_[id];
    mesh_[slot] = mesh;
    note_static_change(slot);
    sorted_ = false;
}

void InstanceSet::set_casts_shadow(Id id, bool casts_shadow) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    const std::uint32_t s = slot_of_id_[id];
    if (((flags_[s] & kCastsShadow) != 0) != casts_shadow) {
        flags_[s] |= kCastsShadow; // recorded as a caster, so that its shadow goes away or appears
        note_static_change(s);
        flags_[s] = static_cast<std::uint8_t>(casts_shadow ? flags_[s] : flags_[s] & ~kCastsShadow);
    }
}

void InstanceSet::set_mobility(Id id, Mobility mobility) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    const std::uint32_t s = slot_of_id_[id];
    const bool dynamic = mobility == Mobility::Dynamic;
    if (((flags_[s] & kDynamic) != 0) != dynamic) {
        note_static_change(s); // leaving the cache
        flags_[s] ^= kDynamic;
        note_static_change(s); // or entering it
        sorted_ = false;
    }
}

void InstanceSet::set_visible(Id id, bool visible) {
    if (id >= slot_of_id_.size()) {
        return;
    }
    const std::uint32_t s = slot_of_id_[id];
    if (((flags_[s] & kHidden) == 0) != visible) {
        flags_[s] ^= kHidden;
        note_static_change(s); // its shadow goes or comes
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
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        const int da = flags_[a] & kDynamic, db = flags_[b] & kDynamic;
        return da != db ? da < db : mesh_[a] < mesh_[b];
    });
    permute(mesh_, order);
    permute(flags_, order);
    permute(gpu_, order);
    permute(sphere_, order);
    permute(local_sphere_, order);
    permute(id_of_slot_, order);
    for (std::uint32_t s = 0; s < id_of_slot_.size(); ++s) {
        slot_of_id_[id_of_slot_[s]] = s;
    }
    first_dynamic_ = static_cast<std::size_t>(
        std::find_if(flags_.begin(), flags_.end(), [](std::uint8_t f) { return (f & kDynamic) != 0; }) -
        flags_.begin());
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
        if ((flags_[s] & kHidden) == 0 && sphere_visible(frustum, {sp.x, sp.y, sp.z}, sp.w)) {
            out.add(mesh_[s], gpu_[s]);
        }
    }
}

void InstanceSet::cull(const Frustum& frustum, DrawList& out, const CullFilter& filter, AxisRange* range) {
    if (!sorted_) {
        sort();
    }
    out.clear();
    const std::size_t begin = filter.statics ? 0 : first_dynamic_;
    const std::size_t end = filter.dynamics ? mesh_.size() : first_dynamic_;
    if (begin >= end) {
        return;
    }
    out.instances.reserve(end - begin);
    out.ranges.reserve(end - begin);
    for (std::size_t s = begin; s < end; ++s) {
        const Vec4& sp = sphere_[s];
        if (sp.w < filter.min_radius || (filter.shadow_casters && (flags_[s] & kCastsShadow) == 0) ||
            (flags_[s] & kHidden) != 0 || (filter.under && stands_under(sp, *filter.under)) ||
            (filter.body && inside_body(sp, *filter.body))) {
            continue;
        }
        if (sphere_visible(frustum, {sp.x, sp.y, sp.z}, sp.w)) {
            out.add(mesh_[s], gpu_[s]);
            if (range) {
                const float d = dot(range->axis, {sp.x, sp.y, sp.z});
                range->min = std::min(range->min, d - sp.w);
                range->max = std::max(range->max, d + sp.w);
            }
        }
    }
}

} // namespace oe::render

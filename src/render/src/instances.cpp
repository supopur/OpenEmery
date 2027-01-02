#include "oe/render/instances.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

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

// Side of a grid square: a terrain chunk.
constexpr float kCellSize = 2048;
// Instances larger than a square (and those with no sensible place) share one cell that every
// culling looks into, so that they do not blow up the bounds of the square they stand in.
constexpr std::uint64_t kLargeSquare = ~std::uint64_t{0} >> 1;

std::uint64_t square_of(const Vec4& sphere, bool dynamic) {
    std::uint64_t key = kLargeSquare;
    if (sphere.w <= kCellSize && std::abs(sphere.x) < 1e8f && std::abs(sphere.y) < 1e8f) {
        const auto x = static_cast<std::int32_t>(std::floor(sphere.x / kCellSize)) + (1 << 20);
        const auto y = static_cast<std::int32_t>(std::floor(sphere.y / kCellSize)) + (1 << 20);
        key = std::uint64_t(x) << 32 | std::uint64_t(y);
    }
    return key | std::uint64_t{dynamic} << 63;
}

Aabb box_of(const Vec4& s) {
    return {{s.x - s.w, s.y - s.w, s.z - s.w}, {s.x + s.w, s.y + s.w, s.z + s.w}};
}

void grow(Aabb& a, const Aabb& b) {
    a.min = {std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)};
    a.max = {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)};
}

enum class Side : std::uint8_t { Outside, Crossing, Inside };

Side side_of(const Frustum& f, const Aabb& b) {
    Side side = Side::Inside;
    for (const Vec4& p : f.planes) {
        const float far = p.x * (p.x > 0 ? b.max.x : b.min.x) + p.y * (p.y > 0 ? b.max.y : b.min.y) +
                          p.z * (p.z > 0 ? b.max.z : b.min.z) + p.w;
        if (far < 0) {
            return Side::Outside;
        }
        const float near = p.x * (p.x > 0 ? b.min.x : b.max.x) + p.y * (p.y > 0 ? b.min.y : b.max.y) +
                           p.z * (p.z > 0 ? b.min.z : b.max.z) + p.w;
        if (near < 0) {
            side = Side::Crossing;
        }
    }
    return side;
}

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
    const auto id = static_cast<Id>(mesh_.size());
    mesh_.push_back(mesh);
    mesh_end_ = std::max(mesh_end_, mesh + 1);
    flags_.push_back(static_cast<std::uint8_t>((mobility == Mobility::Dynamic ? kDynamic : 0) |
                                               (casts_shadow ? kCastsShadow : 0)));
    dynamic_count_ += mobility == Mobility::Dynamic;
    gpu_.push_back(make_gpu_instance(transform, bone_base));
    local_sphere_.push_back(local);
    sphere_.push_back(world_sphere(transform, local));
    cell_.push_back(0);
    place_.push_back(0);
    enter_cell(id);
    note_static_change(id);
    return id;
}

void InstanceSet::reserve(std::size_t count) {
    mesh_.reserve(count);
    flags_.reserve(count);
    gpu_.reserve(count);
    sphere_.reserve(count);
    local_sphere_.reserve(count);
    cell_.reserve(count);
    place_.reserve(count);
}

void InstanceSet::enter_cell(Id id) {
    const Vec4& s = sphere_[id];
    const bool dynamic = (flags_[id] & kDynamic) != 0;
    const auto [it, fresh] =
        cell_of_square_.try_emplace(square_of(s, dynamic), static_cast<std::uint32_t>(cells_.size()));
    if (fresh) {
        cells_.emplace_back().dynamic = dynamic;
    }
    Cell& cell = cells_[it->second];
    if (cell.entries.empty()) {
        cell.bounds = box_of(s);
    } else {
        grow(cell.bounds, box_of(s));
    }
    cell_[id] = it->second;
    place_[id] = static_cast<std::uint32_t>(cell.entries.size());
    cell.entries.push_back({s, id, flags_[id]});
}

void InstanceSet::park(Id id) {
    if (id < mesh_.size() && cell_[id] != kNoCell) {
        note_static_change(id); // its shadow goes
        leave_cell(id);
        cell_[id] = kNoCell;
    }
}

void InstanceSet::unpark(Id id, std::uint32_t mesh) {
    if (id < mesh_.size() && cell_[id] == kNoCell) {
        mesh_[id] = mesh;
        mesh_end_ = std::max(mesh_end_, mesh + 1);
        enter_cell(id);
        note_static_change(id);
    }
}

void InstanceSet::leave_cell(Id id) {
    auto& entries = cells_[cell_[id]].entries;
    entries[place_[id]] = entries.back();
    place_[entries.back().id] = place_[id];
    entries.pop_back();
}

void InstanceSet::note_static_change(Id id) {
    bool& overflow = changes_can_wait_ ? waiting_changes_overflow_ : static_changes_overflow_;
    std::vector<Vec4>& changes = changes_can_wait_ ? waiting_changes_ : static_changes_;
    if ((flags_[id] & (kDynamic | kCastsShadow)) != kCastsShadow || overflow || cell_[id] == kNoCell) {
        return;
    }
    if (changes.size() >= kMaxStaticChanges) {
        overflow = true;
        changes.clear();
        return;
    }
    changes.push_back(sphere_[id]);
}

bool InstanceSet::take_waiting_changes(std::vector<Vec4>& out) {
    const bool ok = !waiting_changes_overflow_;
    out.insert(out.end(), waiting_changes_.begin(), waiting_changes_.end());
    waiting_changes_.clear();
    waiting_changes_overflow_ = false;
    return ok;
}

bool InstanceSet::take_static_changes(std::vector<Vec4>& out) {
    const bool ok = !static_changes_overflow_;
    out.insert(out.end(), static_changes_.begin(), static_changes_.end());
    static_changes_.clear();
    static_changes_overflow_ = false;
    return ok;
}

void InstanceSet::set_transform(Id id, const Mat4& transform) {
    if (id >= mesh_.size()) {
        return;
    }
    note_static_change(id); // the old place
    set_rows(gpu_[id], transform);
    const Vec4 s = world_sphere(transform, local_sphere_[id]);
    if (cell_[id] == kNoCell) {
        sphere_[id] = s;
        return;
    }
    const bool dynamic = (flags_[id] & kDynamic) != 0;
    const bool same = square_of(s, dynamic) == square_of(sphere_[id], dynamic);
    sphere_[id] = s;
    if (same) {
        Cell& cell = cells_[cell_[id]];
        cell.entries[place_[id]].sphere = s;
        grow(cell.bounds, box_of(s));
    } else {
        leave_cell(id);
        enter_cell(id);
    }
    note_static_change(id); // the new place
}

void InstanceSet::set_bone_base(Id id, std::uint32_t bone_base) {
    if (id < mesh_.size()) {
        gpu_[id].bone_base = bone_base;
    }
}

Vec4 InstanceSet::sphere(Id id) const {
    return id < mesh_.size() ? sphere_[id] : Vec4{};
}

std::optional<InstanceSet::Drawable> InstanceSet::drawable(Id id) const {
    if (id >= mesh_.size() || (flags_[id] & kHidden) != 0 || cell_[id] == kNoCell) {
        return std::nullopt;
    }
    return Drawable{mesh_[id], gpu_[id], sphere_[id]};
}

std::optional<InstanceSet::Pick> InstanceSet::pick(Vec3 origin, Vec3 direction, float max_radius) const {
    std::optional<Pick> best;
    // Distance along the ray to the sphere, or nothing if it misses.
    const auto enter = [&](const Vec4& sp) -> std::optional<float> {
        const Vec3 rel{sp.x - origin.x, sp.y - origin.y, sp.z - origin.z};
        const float along = dot(rel, direction);
        const float d2 = dot(rel, rel) - along * along;
        if (d2 > sp.w * sp.w || along + sp.w < 0) {
            return std::nullopt;
        }
        return along - std::sqrt(std::max(0.0f, sp.w * sp.w - d2));
    };
    for (const Cell& cell : cells_) {
        if (cell.entries.empty()) {
            continue;
        }
        const auto reached = enter(around(cell.bounds));
        if (!reached || (best && *reached > best->distance)) {
            continue;
        }
        for (const Entry& e : cell.entries) {
            if (e.sphere.w <= 0 || e.sphere.w > max_radius || (e.flags & kHidden) != 0) {
                continue;
            }
            if (const auto d = enter(e.sphere); d && (!best || *d < best->distance)) {
                best = Pick{e.id, e.sphere, *d};
            }
        }
    }
    return best;
}

void InstanceSet::find_inside(Vec3 center, float radius, float max_radius, std::vector<Id>& out) const {
    for (const Cell& cell : cells_) {
        const Aabb& b = cell.bounds;
        if (cell.entries.empty() || b.min.x > center.x + radius || b.max.x < center.x - radius ||
            b.min.y > center.y + radius || b.max.y < center.y - radius) {
            continue;
        }
        for (const Entry& e : cell.entries) {
            const Vec3 rel{e.sphere.x - center.x, e.sphere.y - center.y, e.sphere.z - center.z};
            if (e.sphere.w > 0 && e.sphere.w <= max_radius && dot(rel, rel) <= radius * radius &&
                (e.flags & kHidden) == 0) {
                out.push_back(e.id);
            }
        }
    }
}

void InstanceSet::set_burn_stage(Id id, std::uint8_t stage) {
    if (id < mesh_.size()) {
        auto& burn = gpu_[id].burn;
        burn = std::fmod(burn, 2.0f) + 2.0f * std::min<std::uint8_t>(stage, 2);
    }
}

void InstanceSet::set_burn(Id id, float burn, float heat) {
    if (id < mesh_.size()) {
        GpuInstance& g = gpu_[id];
        g.burn = 2.0f * std::floor(g.burn * 0.5f) + std::clamp(burn, 0.0f, 1.0f);
        set_heat(id, heat);
    }
}

void InstanceSet::set_heat(Id id, float heat) {
    if (id < mesh_.size()) {
        float& packed = gpu_[id].heat;
        packed = 2 * std::floor(packed * 0.5f) + std::clamp(heat, 0.0f, 1.0f);
    }
}

void InstanceSet::set_snow(Id id, float snow) {
    if (id < mesh_.size()) {
        gpu_[id].snow =
            snow <= -2.5f   ? kSnowOnHouse
            : snow <= -1.5f ? kSnowOnScenery
            : snow < 0.0f   ? kSnowFromGround
                            : std::min(snow, 1.0f);
    }
}

void InstanceSet::replace_geometry(Id id, std::uint32_t mesh, const Aabb& bounds) {
    if (id >= mesh_.size()) {
        return;
    }
    Mat4 world;
    const auto& instance = gpu_[id];
    for (int r = 0; r < 3; ++r) {
        std::copy_n(instance.rows[r], 4, world.m[r].begin());
    }
    replace_geometry(id, mesh, bounds, world);
}

void InstanceSet::replace_geometry(Id id, std::uint32_t mesh, const Aabb& bounds, const Mat4& transform) {
    if (id >= mesh_.size()) {
        return;
    }
    const Vec3 c = (bounds.min + bounds.max) * 0.5f;
    local_sphere_[id] = {c.x, c.y, c.z, length(bounds.max - bounds.min) * 0.5f};
    set_mesh(id, mesh);
    set_transform(id, transform);
}

void InstanceSet::set_mesh(Id id, std::uint32_t mesh) {
    // A settled door may request its cached pose on every frame.
    if (id >= mesh_.size() || mesh_[id] == mesh) {
        return;
    }
    mesh_[id] = mesh;
    mesh_end_ = std::max(mesh_end_, mesh + 1);
    note_static_change(id);
}

void InstanceSet::set_casts_shadow(Id id, bool casts_shadow) {
    if (id >= mesh_.size()) {
        return;
    }
    if (((flags_[id] & kCastsShadow) != 0) != casts_shadow) {
        flags_[id] |= kCastsShadow; // recorded as a caster, so that its shadow goes away or appears
        note_static_change(id);
        flags_[id] = static_cast<std::uint8_t>(casts_shadow ? flags_[id] : flags_[id] & ~kCastsShadow);
        show_flags(id);
    }
}

void InstanceSet::set_mobility(Id id, Mobility mobility) {
    if (id >= mesh_.size()) {
        return;
    }
    const bool dynamic = mobility == Mobility::Dynamic;
    if (((flags_[id] & kDynamic) != 0) != dynamic) {
        note_static_change(id); // leaving the cache
        const bool stands = cell_[id] != kNoCell;
        if (stands) {
            leave_cell(id);
        }
        flags_[id] ^= kDynamic;
        if (stands) {
            enter_cell(id);
        }
        dynamic_count_ += dynamic ? 1 : std::size_t(-1);
        note_static_change(id); // or entering it
    }
}

void InstanceSet::set_visible(Id id, bool visible) {
    if (id >= mesh_.size()) {
        return;
    }
    if (((flags_[id] & kManualHidden) == 0) != visible) {
        flags_[id] ^= kManualHidden;
        show_flags(id);
        note_static_change(id); // its shadow goes or comes
    }
}

void InstanceSet::set_mesh_light(Id id, bool on, float emission) {
    if (id >= mesh_.size())
        return;
    if (((flags_[id] & kLightOff) == 0) != on) {
        flags_[id] ^= kLightOff;
        show_flags(id);
        note_static_change(id);
    }
    float& packed = gpu_[id].heat;
    const float heat = packed - 2 * std::floor(packed * 0.5f);
    packed = heat + 2 * std::round(std::clamp(emission, 0.0f, 80.0f) * 1024);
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

void InstanceSet::group_by_mesh(std::vector<Id>& found) const {
    // A counting sort over the meshes that occur: the work follows what was found.
    thread_local std::vector<std::uint32_t> count, meshes;
    thread_local std::vector<Id> grouped;
    if (count.size() < mesh_end_) {
        count.resize(mesh_end_, 0);
    }
    meshes.clear();
    for (const Id id : found) {
        if (count[mesh_[id]]++ == 0) {
            meshes.push_back(mesh_[id]);
        }
    }
    std::sort(meshes.begin(), meshes.end());
    std::uint32_t first = 0;
    for (const std::uint32_t mesh : meshes) {
        const std::uint32_t n = count[mesh];
        count[mesh] = first;
        first += n;
    }
    grouped.resize(found.size());
    for (const Id id : found) {
        grouped[count[mesh_[id]]++] = id;
    }
    for (const std::uint32_t mesh : meshes) {
        count[mesh] = 0;
    }
    found.assign(grouped.begin(), grouped.end());
}

void InstanceSet::cull(const Frustum& frustum, DrawList& out) const {
    cull(frustum, out, CullFilter{});
}

void InstanceSet::cull(const Frustum& frustum, DrawList& out, const CullFilter& filter,
                       AxisRange* range) const {
    out.clear();
    thread_local std::vector<Id> found;
    found.clear();
    const bool plain = !filter.shadow_casters && filter.min_radius <= 0 && !filter.under && !filter.body;
    for (const Cell& cell : cells_) {
        if (cell.entries.empty() || !(cell.dynamic ? filter.dynamics : filter.statics)) {
            continue;
        }
        const Side side = side_of(frustum, cell.bounds);
        if (side == Side::Outside) {
            continue;
        }
        for (const Entry& e : cell.entries) {
            if ((plain ? (e.flags & kHidden) != 0 : !takes(filter, e)) ||
                (side == Side::Crossing &&
                 !sphere_visible(frustum, {e.sphere.x, e.sphere.y, e.sphere.z}, e.sphere.w))) {
                continue;
            }
            found.push_back(e.id);
            if (range) {
                const float d = dot(range->axis, {e.sphere.x, e.sphere.y, e.sphere.z});
                range->min = std::min(range->min, d - e.sphere.w);
                range->max = std::max(range->max, d + e.sphere.w);
            }
        }
    }
    group_by_mesh(found);
    out.instances.reserve(found.size());
    for (const Id id : found) {
        out.add(mesh_[id], gpu_[id]);
    }
}

} // namespace oe::render

#pragma once
// The drawable contents of a scene as flat arrays, and the per-frame list of what
// is visible.
//
// An InstanceSet holds every placed mesh: its transform, world bounding sphere and
// (for skinned meshes) bone palette, in arrays sorted by mesh. Culling walks the
// arrays once and writes the visible instances, grouped by mesh, into a DrawList
// that the renderer uploads as one instance buffer and draws with one instanced
// call per mesh and material. The same arrays can later be uploaded for culling
// on the GPU.
//
// Every instance is static (placed once: buildings, trees, terrain) or dynamic
// (may move or animate: vehicles, people, doors). Shadows depend on it: static
// casters are cached, dynamic ones are drawn every frame (docs/shadows.md). Changes
// to static instances are recorded so that cached shadows under them can be
// invalidated.

#include "oe/core/math.hpp"
#include "oe/render/culling.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::render {

// GpuInstance::snow of an instance that takes the snow of the ground it stands on.
inline constexpr float kSnowFromGround = -1.0f;
// GpuInstance::bone_base of a rigid part of a vehicle: it has no bone palette, so the value tags
// it for the shaders.
inline constexpr std::uint32_t kRigidVehicle = 0xffffffffu;

// GpuInstance::snow of big static scenery (buildings, tree canopies): the grid's snow and wetness like
// the ground, but no puddles and no slush, which belong to the terrain and road surfaces.
inline constexpr float kSnowOnScenery = -2.0f;
// Scenery that is a house: the same weather, and its dark upright surfaces are windows that reflect.
inline constexpr float kSnowOnHouse = -3.0f;

// One instance as the GPU reads it (64 bytes).
struct GpuInstance {
    float rows[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}; // affine model-to-world, three rows
    std::uint32_t bone_base = 0;                                   // first bone of the palette (skinned)
    float burn = 0; // 2 * damage stage + local char (0 .. 1) (fire, docs/presentation.md)
    float heat = 0; // 0 .. 1: glow of embers at the edge of the char (burning now)
    // Snow (docs/presentation.md "Weather", surfaces): below 0 the instance is ground, road or
    // building and takes the snow of the weather grid where it stands; 0 .. 1 is its own snow on the
    // surfaces that face up (a vehicle's roof), and 0 none at all (people, props).
    float snow = kSnowFromGround;
};
static_assert(sizeof(GpuInstance) == 64);

// Instances [first, first + count) of `instances` all use `mesh`.
struct DrawRange {
    std::uint32_t mesh = 0;
    std::uint32_t first = 0;
    std::uint32_t count = 0;
};

struct DrawList {
    std::vector<GpuInstance> instances;
    std::vector<DrawRange> ranges;

    void clear() {
        instances.clear();
        ranges.clear();
    }
    // Adds one instance; consecutive calls with the same mesh share a range.
    void add(std::uint32_t mesh, const GpuInstance& instance);
};

enum class Mobility : std::uint8_t { Static, Dynamic };

// Which instances a culling pass takes (see InstanceSet::cull).
struct CullFilter {
    bool statics = true;
    bool dynamics = true;
    float min_radius = 0;        // instances with a smaller bounding sphere are skipped
    bool shadow_casters = false; // only instances that cast shadows
    // Skips the vehicle that stands under this point (a lamp of its own, whose shadow map would
    // else be its roof): instances of a vehicle's size whose middle is near it, below it.
    std::optional<Vec3> under = std::nullopt;
    // Skips everything that belongs to one vehicle (its own lamps' shadows never show itself:
    // lamps sit on the outside and shine outward, docs/presentation.md "Lights"): instances of
    // at most `max_radius` whose middle lies inside `box`, which is in the vehicle's own space;
    // `to_local` takes world space to it. Parts of a vehicle (the rear box, a door) are skipped
    // wherever the lamp's point is; a neighbouring vehicle or a person is not.
    struct Body {
        Mat4 to_local;
        Aabb box;
        float max_radius = 0;
    };
    std::optional<Body> body = std::nullopt;
};

inline bool stands_under(const Vec4& sphere, const Vec3& point) {
    const float dx = sphere.x - point.x, dy = sphere.y - point.y, near = sphere.w * 0.6f;
    return sphere.w < 450 && sphere.z < point.z && dx * dx + dy * dy < near * near;
}

inline bool inside_body(const Vec4& sphere, const CullFilter::Body& body) {
    if (sphere.w > body.max_radius) {
        return false;
    }
    const auto& m = body.to_local.m;
    const float x = m[0][0] * sphere.x + m[0][1] * sphere.y + m[0][2] * sphere.z + m[0][3];
    const float y = m[1][0] * sphere.x + m[1][1] * sphere.y + m[1][2] * sphere.z + m[1][3];
    const float z = m[2][0] * sphere.x + m[2][1] * sphere.y + m[2][2] * sphere.z + m[2][3];
    return x >= body.box.min.x && x <= body.box.max.x && y >= body.box.min.y && y <= body.box.max.y &&
           z >= body.box.min.z && z <= body.box.max.z;
}

// Range of a value along an axis, e.g. the depth of culled instances along a light direction.
struct AxisRange {
    Vec3 axis{0, 0, 1};
    float min = 1e30f;
    float max = -1e30f;
    bool empty() const { return max < min; }
};

class InstanceSet {
  public:
    using Id = std::uint32_t;

    // Places `mesh` (renderer handle) with model-space bounds `bounds`.
    Id add(std::uint32_t mesh, const Mat4& transform, const Aabb& bounds, std::uint32_t bone_base = 0,
           Mobility mobility = Mobility::Static, bool casts_shadow = true);
    void set_transform(Id id, const Mat4& transform);
    void set_bone_base(Id id, std::uint32_t bone_base);
    void set_mesh(Id id, std::uint32_t mesh);
    // Replace editable geometry, updating both the local bounds and the culling sphere.
    void replace_geometry(Id id, std::uint32_t mesh, const Aabb& bounds);
    void replace_geometry(Id id, std::uint32_t mesh, const Aabb& bounds, const Mat4& transform);
    void set_casts_shadow(Id id, bool casts_shadow);
    // Changes whether it is cached as static or drawn every frame: the editor moves what is being
    // dragged out of the shadow cache and back when it is let go. The next culling sorts again.
    void set_mobility(Id id, Mobility mobility);
    // A hidden instance is not drawn, casts nothing and is not picked (the editor's layers).
    void set_visible(Id id, bool visible);
    // How burned the instance looks: `burn` 0 (untouched) .. 1 (charred all over),
    // `heat` 0 .. 1 (burning now: melts snow; a cold burnt surface collects it). Values are clamped.
    void set_burn_stage(Id id, std::uint8_t stage);
    void set_burn(Id id, float burn, float heat = 0);
    // `heat` alone: what burns now melts its snow, however charred it is.
    void set_heat(Id id, float heat);
    // How the instance takes snow: `kSnowFromGround` (the default), `kSnowOnScenery`, `kSnowOnHouse`,
    // or its own snow 0 .. 1 on surfaces that face up (0: none). Kept when the instance moves. Values
    // above 1 are clamped.
    void set_snow(Id id, float snow);

    std::size_t size() const { return mesh_.size(); }
    // World bounding sphere (center, radius) of an instance.
    Vec4 sphere(Id id) const;
    // What cull() draws of one instance (the target highlight draws it again): its mesh, its GPU
    // data and its world bounding sphere. Nothing for an unknown or hidden instance.
    struct Drawable {
        std::uint32_t mesh = 0;
        GpuInstance gpu;
        Vec4 sphere;
    };
    std::optional<Drawable> drawable(Id id) const;

    // The instance whose bounding sphere the ray (unit `direction`) enters first,
    // among those no larger than `max_radius` (to skip terrain chunks and the like).
    struct Pick {
        Id id = 0;
        Vec4 sphere;
        float distance = 0; // along the ray to the sphere
    };
    std::optional<Pick> pick(Vec3 origin, Vec3 direction, float max_radius) const;
    // Appends the instances whose bounding sphere has its center inside the sphere
    // (center, radius) and is no larger than `max_radius`.
    void find_inside(Vec3 center, float radius, float max_radius, std::vector<Id>& out) const;
    std::size_t dynamic_count() const;
    // World-space bounds of all instances (empty box if there are none).
    Aabb bounds() const;

    // Writes the instances whose bounding sphere touches the frustum into `out`
    // (cleared first), grouped by mesh. Does not allocate once `out` has grown.
    void cull(const Frustum& frustum, DrawList& out);
    // As above, for the instances `filter` takes. If `range` is given, it is
    // widened to the extent of the taken spheres along its axis.
    void cull(const Frustum& frustum, DrawList& out, const CullFilter& filter, AxisRange* range = nullptr);

    // Calls fn(mesh, const GpuInstance&, const Vec4& world_sphere) for every
    // instance `filter` takes (its frustum test aside), grouped by mesh as cull() writes them.
    template <typename Fn> void for_each(const CullFilter& filter, Fn&& fn);
    // As for_each, with fn(id, mesh, const GpuInstance&, const Vec4&, bool dynamic).
    template <typename Fn> void for_each_with_id(const CullFilter& filter, Fn&& fn);

    // World bounding spheres (center, radius) of static shadow casters that were
    // added, moved, changed or removed from shadows since the last call, old and
    // new place both, appended to `out`. Returns false if more changed than is worth
    // listing (then everything should be treated as changed); the list is reset either way.
    bool take_static_changes(std::vector<Vec4>& out);
    // Room for this many instances, so that adding one does not move them all.
    void reserve(std::size_t count);

  private:
    void sort();
    void note_static_change(std::uint32_t slot);

    // Per slot, sorted by mobility, then mesh after sort().
    std::vector<std::uint32_t> mesh_;
    std::vector<std::uint8_t> flags_; // kDynamic, kCastsShadow, kHidden
    std::vector<GpuInstance> gpu_;
    std::vector<Vec4> sphere_;       // world center, radius
    std::vector<Vec4> local_sphere_; // model-space center, radius
    std::vector<Id> id_of_slot_;
    std::vector<std::uint32_t> slot_of_id_;
    std::size_t first_dynamic_ = 0; // slots before it are static (after sort())
    bool sorted_ = true;
    std::vector<Vec4> static_changes_;
    bool static_changes_overflow_ = false;
};

GpuInstance make_gpu_instance(const Mat4& transform, std::uint32_t bone_base = 0);

template <typename Fn> void InstanceSet::for_each(const CullFilter& filter, Fn&& fn) {
    for_each_with_id(filter, [&](Id, std::uint32_t mesh, const GpuInstance& gpu, const Vec4& sphere, bool) {
        fn(mesh, gpu, sphere);
    });
}

template <typename Fn> void InstanceSet::for_each_with_id(const CullFilter& filter, Fn&& fn) {
    if (!sorted_) {
        sort();
    }
    const std::size_t begin = filter.statics ? 0 : first_dynamic_;
    const std::size_t end = filter.dynamics ? mesh_.size() : first_dynamic_;
    for (std::size_t s = begin; s < end; ++s) {
        if (sphere_[s].w < filter.min_radius || (filter.shadow_casters && (flags_[s] & 2) == 0) ||
            (flags_[s] & 4) != 0 || (filter.under && stands_under(sphere_[s], *filter.under)) ||
            (filter.body && inside_body(sphere_[s], *filter.body))) {
            continue;
        }
        fn(id_of_slot_[s], mesh_[s], gpu_[s], sphere_[s], (flags_[s] & 1) != 0);
    }
}

} // namespace oe::render

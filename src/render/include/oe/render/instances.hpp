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

#include "oe/core/math.hpp"
#include "oe/render/culling.hpp"

#include <cstdint>
#include <vector>

namespace oe::render {

// One instance as the GPU reads it (64 bytes).
struct GpuInstance {
    float rows[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}; // affine model-to-world, three rows
    std::uint32_t bone_base = 0;                                   // first bone of the palette (skinned)
    std::uint32_t reserved[3] = {};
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

class InstanceSet {
  public:
    using Id = std::uint32_t;

    // Places `mesh` (renderer handle) with model-space bounds `bounds`.
    Id add(std::uint32_t mesh, const Mat4& transform, const Aabb& bounds, std::uint32_t bone_base = 0);
    void set_transform(Id id, const Mat4& transform);
    void set_bone_base(Id id, std::uint32_t bone_base);
    void set_mesh(Id id, std::uint32_t mesh);

    std::size_t size() const { return mesh_.size(); }
    // World-space bounds of all instances (empty box if there are none).
    Aabb bounds() const;

    // Writes the instances whose bounding sphere touches the frustum into `out`
    // (cleared first), grouped by mesh. Does not allocate once `out` has grown.
    void cull(const Frustum& frustum, DrawList& out);

  private:
    void sort();

    // Per slot, sorted by mesh after sort().
    std::vector<std::uint32_t> mesh_;
    std::vector<GpuInstance> gpu_;
    std::vector<Vec4> sphere_;       // world center, radius
    std::vector<Vec4> local_sphere_; // model-space center, radius
    std::vector<Id> id_of_slot_;
    std::vector<std::uint32_t> slot_of_id_;
    bool sorted_ = true;
};

GpuInstance make_gpu_instance(const Mat4& transform, std::uint32_t bone_base = 0);

} // namespace oe::render

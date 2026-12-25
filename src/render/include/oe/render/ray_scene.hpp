#pragma once
// Triangle ray queries over instanced meshes: the interface both the hardware devices
// (oe/drivers/ray_device.hpp) and the CPU tracer implement, and the geometry helpers.

#include "oe/core/math.hpp"
#include "oe/render/ray_shared.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace oe::render {

struct SkinnedVertex;

struct Ray {
    Vec3 origin;
    std::uint32_t mask = OE_RAY_MASK_STATIC | OE_RAY_MASK_DYNAMIC; // instances it may hit
    Vec3 direction;
    float range = 0; // negative also tests sunlight from the hit
};
static_assert(sizeof(Ray) == 32);

struct RayHit {
    std::uint32_t instance = 0; // one based, 0: miss; OE_RAY_SHADOW_BIT: the sun is blocked
    std::uint32_t primitive = 0;
    bool valid() const { return (instance & ~static_cast<std::uint32_t>(OE_RAY_SHADOW_BIT)) != 0; }
    std::uint32_t index() const { return (instance & ~static_cast<std::uint32_t>(OE_RAY_SHADOW_BIT)) - 1u; }
    bool shadowed() const { return (instance & static_cast<std::uint32_t>(OE_RAY_SHADOW_BIT)) != 0; }
    bool operator==(const RayHit&) const = default;
};
static_assert(sizeof(RayHit) == 8);

// The alpha test of one triangle: its texture coordinates and the mask to look them up in.
struct RayFace {
    Vec2 uv[3];
    std::uint32_t mask = OE_RAY_OPAQUE;
    std::uint32_t pad = 0;
};
static_assert(sizeof(RayFace) == 32);

struct RayMeshData {
    std::span<const Vec3> positions;
    std::span<const std::uint32_t> indices; // triangle list
    bool opaque = true;                     // false: candidates are alpha tested
};

struct RayInstance {
    std::uint32_t mesh = 0;                        // id given to set_mesh
    std::uint32_t mask = OE_RAY_MASK_STATIC;
    std::uint32_t face_offset = OE_RAY_OPAQUE;     // first RayFace of its triangles
    float rows[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}; // local to world
};

// One thread uses a backend at a time. Meshes keep their acceleration structures until they are
// replaced or removed; the instances are set for every scene.
class RayBackend {
  public:
    virtual ~RayBackend() = default;
    virtual std::string name() const = 0;
    virtual bool set_mesh(std::uint32_t id, const RayMeshData& mesh) = 0;
    virtual void remove_mesh(std::uint32_t id) = 0;
    // The faces and masks that RayInstance::face_offset and RayFace::mask index.
    virtual bool set_alpha(std::span<const RayFace> faces, std::span<const std::uint32_t> masks) = 0;
    virtual bool set_scene(std::span<const RayInstance> instances) = 0;
    // `sun` points towards the sun. `hits` has the size of `rays`.
    virtual bool trace(std::span<const Ray> rays, Vec3 sun, std::span<RayHit> hits) = 0;
    // What the last failed call said.
    virtual const std::string& error() const = 0;
};

// Threads that share loops. The caller works too; `run` returns when all of it is done.
class RayPool {
  public:
    explicit RayPool(unsigned threads);
    ~RayPool();
    RayPool(const RayPool&) = delete;
    RayPool& operator=(const RayPool&) = delete;
    void run(std::size_t count, std::size_t grain, const std::function<void(std::size_t, std::size_t)>& job);

  private:
    void loop();
    void work();
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(std::size_t, std::size_t)>* job_ = nullptr;
    std::atomic<std::size_t> next_{0};
    std::size_t count_ = 0, grain_ = 1;
    std::uint64_t generation_ = 0;
    std::size_t busy_ = 0;
    bool stop_ = false;
};

// A tracer on the CPU: a cached SAH BVH per mesh under one over the instances, rays in
// parallel on `pool`, which must outlive it.
std::unique_ptr<RayBackend> make_cpu_ray_backend(RayPool& pool);

// Current GPU pose using the same four influences as skinned.vert.
Vec3 ray_vertex(const SkinnedVertex& vertex, std::span<const float> palette);

// Map pixel centres in the capture view to world rays. Resolution is independent of aspect.
Ray camera_ray(const Mat4& view, const Mat4& projection, Vec3 eye, Vec2 uv);

// Reconstruct a point on a known hit triangle and orient its normal toward the ray origin.
struct RaySurface {
    Vec3 point, normal;
    float distance = 0;
};
RaySurface ray_surface(const Ray& ray, Vec3 a, Vec3 b, Vec3 c);

} // namespace oe::render

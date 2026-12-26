#pragma once
// The traced lighting of one view, from a snapshot of the scene to the texture the shaders
// sample (ray_light.glsl). Nothing here touches the live scene: the viewer fills a RayInput,
// a RayWorker traces it on its own thread and hands back a RayOutput.

#include "oe/core/math.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/lights.hpp"
#include "oe/render/mesh.hpp"
#include "oe/render/ray_ao.hpp"
#include "oe/render/ray_scene.hpp"

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace oe::model {
struct Heightfield;
struct Image;
struct Texture;
} // namespace oe::model

namespace oe::render {

// What rays read of one material's texture: its alpha (cut-outs) and its colour.
struct RayMaterialSource {
    const model::Texture* texture = nullptr;
    const model::Image* image = nullptr;
    std::optional<Vec3> average; // known average colour (linear), when the texture is gone
};

// A mesh as the tracer sees it. Immutable: a change of geometry makes a new one with a new uid.
struct RaySourceModel {
    std::uint64_t uid = 0;
    std::shared_ptr<const RenderMesh> mesh;
    std::vector<RayMaterialSource> materials; // by material index; may be shorter than the mesh's
    std::shared_ptr<const void> owner;        // keeps the textures alive
    std::uint32_t bones = 0;                  // palette size the skinned vertices use
    std::uint32_t version = 0;                // of the vertices, under one uid
};

std::shared_ptr<const RaySourceModel> make_ray_model(std::shared_ptr<const RenderMesh> mesh,
                                                     std::vector<RayMaterialSource> materials = {},
                                                     std::shared_ptr<const void> owner = {});

// The source model of every renderer mesh handle that rays should see.
class RayRegistry {
  public:
    void set(std::uint32_t mesh, std::shared_ptr<const RaySourceModel> model) {
        models_[mesh] = std::move(model);
    }
    std::shared_ptr<const RaySourceModel> find(std::uint32_t mesh) const {
        const auto it = models_.find(mesh);
        return it == models_.end() ? nullptr : it->second;
    }
    // A dynamic mesh whose vertices changed: a copy of its model with the new ones, the next
    // version under the same uid.
    void update_vertices(std::uint32_t mesh, std::span<const Vertex> vertices);
    void erase(std::uint32_t mesh) { models_.erase(mesh); }
    void clear() { models_.clear(); }

  private:
    std::unordered_map<std::uint32_t, std::shared_ptr<const RaySourceModel>> models_;
};

struct RayInstanceInput {
    std::shared_ptr<const RaySourceModel> model;
    float rows[3][4] = {};
    std::uint32_t id = 0; // InstanceSet id
    bool dynamic = false;
    float burn = 0;                  // GpuInstance::burn
    std::uint32_t palette_first = 0; // into RayInput::palettes; skinned meshes
    std::uint32_t palette_floats = 0;
};

struct RayLamp {
    Vec3 origin;
    std::uint32_t id = 0;
    std::optional<CullFilter::Body> body; // the vehicle's own box, which does not block its lamps
};

struct RayPointLight {
    Vec3 position, color;
    float range = 0;
};

struct RayInput {
    RaySettings settings;
    Mat4 view, projection;
    Vec3 eye, pivot;
    Vec3 sun{0, 0, 1}; // towards the sun
    bool has_sun = false;
    Vec3 direct, ambient;
    bool daylight_on = false;
    std::array<Vec3, 8> daylight{}; // as FrameParams::daylight
    float snow = 0;                 // snow cover 0..1
    bool water_visible = true;
    bool complete = false;          // finish everything now (screenshots)
    std::shared_ptr<const model::Heightfield> terrain; // maps: for the sky occlusion grid
    std::vector<RayInstanceInput> instances;
    std::vector<float> palettes;
    std::vector<RayLamp> lamps;
    std::vector<RayPointLight> lights;
    // Empties the lists and keeps their memory.
    void clear() {
        instances.clear();
        palettes.clear();
        lamps.clear();
        lights.clear();
        terrain.reset();
    }
};

enum class RayBackendKind : std::uint8_t { None, Cpu, Gpu };

struct RayStats {
    RayBackendKind backend = RayBackendKind::None;
    std::string name = "Waiting for map";
    std::string reason; // why the hardware is not used, or what last failed
    unsigned width = 0, height = 0, triangles = 0, instances = 0, rays = 0;
    unsigned shadow_hits = 0, reflected = 0, indirect = 0, people = 0, glass = 0, water = 0;
    unsigned sources = 0, blocked = 0, bounces = 0, casting = 0, returning = 0;
    unsigned occlusion_tiles = 0; // still to bake
    double ms = 0;
};

// Something that moved when the update was traced, for ray_drop_moved.
struct RayMover {
    std::uint32_t id = 0;
    float rows[3][4] = {};
};

struct RayOutput {
    RayStats stats;
    RaySettings settings;
    Mat4 projection{}; // view-projection the texture was traced in
    std::array<RaySource, kRayVehicles> sources{};
    // width x (height * OE_RAY_PLANES) RGBA8 texels.
    std::vector<std::uint8_t> pixels;
    // Per texel: one based index into `movers` of what blocked the sun or was reflected, 0: none.
    std::vector<std::uint32_t> shadow_caster, mirror_caster;
    std::vector<RayMover> movers;
    // The sky occlusion grid changed (side 0: none).
    bool occlusion_changed = false;
    std::uint32_t occlusion_side = 0;
    Vec2 occlusion_origin{};
    float occlusion_step = 0;
    std::vector<Vec2> occlusion_cells;
};

// Whether a mover has moved, turned or gone since it was traced.
bool ray_mover_moved(const RayMover& mover, const InstanceSet& instances);
// Clears the shadow and reflection of texels whose caster is in `moved` (one flag per mover), so
// that nothing is left behind where a car was. True if a texel changed.
bool ray_drop_moved(RayOutput& output, std::span<const std::uint8_t> moved);

// Traces one RayInput after another with a backend, keeping its acceleration structures and the
// history that the noisy diffuse bounce is averaged over. One thread uses it.
class RayTracer {
  public:
    RayTracer(std::unique_ptr<RayBackend> backend, RayBackendKind kind, RayPool& pool);
    ~RayTracer();
    bool trace(const RayInput& input, RayOutput& output);
    const std::string& error() const { return error_; }

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string error_;
};

// The one worker thread. While it is idle the caller fills input() and submits; take() then
// hands the finished output over by swapping, so that neither side allocates each update.
class RayWorker {
  public:
    // Makes the hardware backend, or returns null and says why.
    using Factory = std::function<std::unique_ptr<RayBackend>(std::string& reason)>;
    explicit RayWorker(Factory hardware);
    ~RayWorker();
    RayWorker(const RayWorker&) = delete;
    RayWorker& operator=(const RayWorker&) = delete;
    bool idle() const;
    RayInput& input() { return input_; } // only while idle()
    void submit();
    // True if a finished update was swapped into `output`; `wait` blocks for one that runs.
    bool take(RayOutput& output, bool wait);

  private:
    enum class State : std::uint8_t { Idle, Queued, Done };
    void loop();
    void run();
    void make_tracer();

    Factory hardware_;
    std::unique_ptr<RayPool> pool_;
    std::unique_ptr<RayTracer> tracer_; // destroyed before pool_
    RayInput input_;
    RayOutput result_;
    RayMode mode_ = RayMode::Off;
    unsigned failures_ = 0;
    bool no_hardware_ = false;
    std::string reason_;

    mutable std::mutex mutex_;
    std::condition_variable wake_, done_;
    State state_ = State::Idle;
    bool stop_ = false;
    std::thread thread_;
};

} // namespace oe::render

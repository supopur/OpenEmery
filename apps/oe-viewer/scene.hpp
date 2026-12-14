#pragma once
// What the viewer shows: instances of meshes, an optional animated model, the
// camera and the lights. Loaders fill a Scene from a model, prototype or map;
// maps stream in while the window is already open.

#include "assets.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/map.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/shadows.hpp"
#include "oe/render/water.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

struct ViewOptions {
    std::string clip;
    double time_ms = 0;
    std::optional<std::vector<float>> camera; // x, y, z, yaw, pitch, distance (degrees)
    render::ShadowQuality shadows = render::ShadowQuality::High;
    float sun_azimuth = 37;   // degrees, counter-clockwise from +X (east)
    float sun_elevation = 45; // degrees above the horizon
    float sun_speed = 0;      // degrees of azimuth per second (time of day)
    bool shadow_debug = false;
    render::WaterQuality water = render::WaterQuality::High;
    bool overlays = true; // decals and detail polygons
};

class Scene {
  public:
    render::OrbitCamera camera;
    render::FrameParams lighting;
    float zoom_min = 1, zoom_max = 1e6f;
    Aabb world_bounds;              // what the scene covers (for camera paths)
    std::vector<std::string> notes; // printed after loading
    render::InstanceSet instances;
    Aabb shadow_bounds{{-1, -1, -1}, {1, 1, 1}}; // what can cast or receive shadows

    // Sun and shadows.
    float sun_azimuth = 37, sun_elevation = 45, sun_speed = 0; // degrees, degrees per second
    bool shadow_debug = false;
    render::SunShadows shadows;

    // Water and overlays (map_surfaces.hpp); time animates the water.
    render::WaterQuality water = render::WaterQuality::High;
    bool overlays = true;
    double time_s = 0;

    // Places the parts of a prototype at `world`. Returns the instance of the first part.
    std::optional<render::InstanceSet::Id> place(GpuAssets& gpu, const Prototype& p, const Mat4& world);

    // Animates the instance `instance` of `model`: skeletal clips from its
    // animation sets on a bone palette of its own, or its morph animations on a
    // dynamic copy of its mesh. `clip` selects the first clip by name.
    void animate(drivers::Renderer& renderer, GpuAssets& gpu, const CpuModel& model,
                 render::InstanceSet::Id instance, const std::string& clip);
    std::vector<std::string> clip_names() const;
    std::string clip_label() const;
    void next_clip(int step);

    // Poses the animated model at `time_ms` (looping). Does not allocate.
    void update(drivers::Renderer& renderer, double time_ms);
    // Camera control from input.
    void control(const drivers::InputFrame& input, float dt);
    // Sun and shadow keys: J L azimuth, I K elevation, T time of day, O quality, V debug view;
    // H water quality, B decals on / off.
    void control_sun(const drivers::InputFrame& input, float dt);
    void advance_sun(float dt); // time of day
    void apply_view_options(const ViewOptions& view);

    render::FrameParams frame(float aspect) const;
    // The instances in view of the camera, grouped by mesh.
    const render::DrawList& visible(float aspect);
    // The shadow work of this frame for a view `height` pixels high; null if shadows are off.
    const render::ShadowFrame* shadow_frame(float aspect, std::uint32_t height, double dt);

    void apply_camera_option(const ViewOptions& view);

  private:
    struct Clip {
        std::string name;
        const model::AnimationClip* skeletal = nullptr;
        std::vector<int> tracks;
        const model::MorphAnimation* morph = nullptr;
    };

    render::DrawList list_;
    render::ShadowFrame shadow_frame_;
    const CpuModel* animated_ = nullptr;
    std::vector<Clip> clips_;
    std::size_t current_ = 0;
    std::uint32_t palette_ = 0;    // first bone of the animated model's palette
    std::uint32_t morph_mesh_ = 0; // dynamic copy of the mesh for morph animation
    std::vector<Mat4> bind_local_, local_, world_;
    std::vector<std::uint8_t> pose_scratch_;
    std::vector<render::Vertex> vertices_;
    render::MorphScratch morph_scratch_;
};

// A model or prototype, loaded at once (on the calling thread).
Result<void> load_model_view(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                             const std::string& path, const ViewOptions& view, Scene& scene);

// A map. start() builds the terrain and asks the loader for every prototype,
// nearest to the starting view first; pump() places what has finished loading.
class MapStream {
  public:
    Result<void> start(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer,
                       const std::string& path, const ViewOptions& view, Scene& scene);
    // Places prototypes that have finished loading, until `budget_ms` has passed
    // (0: no limit). Returns true once every object is placed.
    bool pump(Scene& scene, double budget_ms);
    bool done() const { return started_ && waiting_.empty(); }
    std::size_t objects() const { return objects_.size(); }
    std::size_t objects_placed() const { return placed_; }
    // Adds the placement summary to the scene's notes.
    void finish(Scene& scene) const;

  private:
    struct Object {
        Mat3 rotation;
        Vec3 position;
        Aabb bounds; // as stored in the map, world space
    };
    AssetLoader* loader_ = nullptr;
    GpuAssets* gpu_ = nullptr;
    bool started_ = false;
    std::vector<Object> objects_;
    std::unordered_map<std::string, std::vector<std::uint32_t>> waiting_; // prototype key -> objects
    std::vector<std::shared_ptr<const Prototype>> ready_;
    std::size_t ready_next_ = 0;
    std::size_t placed_ = 0, placeholders_ = 0;
    std::size_t checked_ = 0, fits_rows_ = 0, fits_columns_ = 0;
};

} // namespace oe::viewer

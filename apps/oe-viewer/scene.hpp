#pragma once
// What the viewer shows: instances of meshes, an optional animated model, the
// camera and the light. Loaders fill a Scene from a model, prototype or map.

#include "assets.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/render/camera.hpp"

#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace oe::viewer {

struct ViewOptions {
    std::string clip;
    double time_ms = 0;
    std::optional<std::vector<float>> camera; // x, y, z, yaw, pitch, distance (degrees)
};

class Scene {
  public:
    render::OrbitCamera camera;
    render::FrameParams lighting;
    float zoom_min = 1, zoom_max = 1e6f;
    std::vector<std::string> notes; // printed after loading

    void add_instance(std::uint32_t mesh, const Mat4& transform) { instances_[mesh].push_back(transform); }
    std::size_t instance_count() const;

    // Makes `model` (loaded as dynamic) play skeletal clips from `sets` or, for a
    // rigid model, its morph animations. `clip` selects the first clip by name.
    void animate(const Model* model, const std::vector<const model::SkeletalAnimationSet*>& sets,
                 const std::string& clip);
    std::vector<std::string> clip_names() const;
    std::string clip_label() const;
    void next_clip(int step);

    // Poses the animated model at `time_ms` (looping) and uploads its vertices.
    void update(drivers::Renderer& renderer, double time_ms);
    // Camera control from input.
    void control(const drivers::InputFrame& input, float dt);

    render::FrameParams frame(float aspect) const;
    std::span<const drivers::DrawBatch> batches();

    void apply_camera_option(const ViewOptions& view);

  private:
    struct Clip {
        std::string name;
        const model::AnimationClip* skeletal = nullptr;
        std::vector<int> tracks;
        const model::MorphAnimation* morph = nullptr;
    };

    std::map<std::uint32_t, std::vector<Mat4>> instances_;
    std::vector<drivers::DrawBatch> batches_;
    const Model* animated_ = nullptr;
    std::vector<Clip> clips_;
    std::size_t current_ = 0;
    std::vector<Mat4> bind_local_;
    std::vector<render::Vertex> vertices_;
};

Result<void> load_model_view(Assets& assets, const std::string& path, const ViewOptions& view, Scene& scene);
Result<void> load_map(Assets& assets, drivers::Renderer& renderer, const std::string& path,
                      const ViewOptions& view, Scene& scene);

} // namespace oe::viewer

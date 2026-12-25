#pragma once
// The viewer's side of the traced lighting: it copies what a render::RayWorker needs from the
// scene, and hands the result to the renderer. The tracing is in oe/render/ray_lighting.hpp.

#include "oe/model/map.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/ray_lighting.hpp"

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace oe::drivers {
class Renderer;
}

namespace oe::viewer {
class Scene;

class RayView {
  public:
    // Once a frame, after the frame's lights: fills frame.ray_*. `synchronous` (screenshots)
    // waits for an update of exactly this frame.
    void update(Scene& scene, drivers::Renderer& gpu, const render::RaySettings& settings,
                render::FrameParams& frame, bool synchronous);
    const render::RayStats& stats() const { return output_.stats; }
    bool busy() const { return worker_ && !worker_->idle(); }
    // Why the hardware is not used, once each time it changes: for the player.
    std::optional<std::string> take_notice() { return std::exchange(notice_, std::nullopt); }
    bool freeze = false;
    int debug = 0;

  private:
    void release(drivers::Renderer& gpu);
    void gather(Scene& scene, drivers::Renderer& gpu, const render::RaySettings& settings,
                const render::FrameParams& frame, bool complete, render::RayInput& input);
    void present(drivers::Renderer& gpu, const Scene& scene, bool fresh);

    std::unique_ptr<render::RayWorker> worker_;
    render::RayOutput output_; // the last finished update
    std::vector<std::uint8_t> moved_; // per output_.movers
    std::shared_ptr<const model::Heightfield> terrain_;
    const float* terrain_source_ = nullptr;
    std::uint32_t texture_ = 0xffffffff;
    unsigned width_ = 0, height_ = 0; // of texture_
    bool occlusion_on_ = false;
    std::chrono::steady_clock::time_point next_{};
    std::string reason_;
    std::optional<std::string> notice_;
};
} // namespace oe::viewer

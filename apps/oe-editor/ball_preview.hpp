#pragma once
// The ball of a material that is being changed, drawn on a thread of its own: the pictures are read
// again only when a map or what is baked into it changes, the ball is redrawn for every value.

#include "oe/drivers/renderer.hpp"
#include "oe/materials/convert.hpp"
#include "oe/model/surface_material.hpp"

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace oe::editor_app {

class BallPreview {
  public:
    static constexpr std::uint32_t kSide = 320;

    explicit BallPreview(drivers::Renderer& renderer);
    ~BallPreview();
    BallPreview(const BallPreview&) = delete;
    BallPreview& operator=(const BallPreview&) = delete;

    // Draws this material; a newer one replaces what waits. `read` and `lookup` are used on the
    // thread and must stay usable until clear() or the destructor.
    void show(const model::SurfaceMaterial& material, materials::FileReader read,
              materials::MaterialLookup lookup);
    // The latest picture as an ImTextureID, or 0 while there is none. Call once a frame.
    std::uint64_t image();
    // What could not be read; "" for nothing.
    const std::string& problem() const { return problem_; }
    // Drops the picture and what was read, and waits until nothing is being drawn.
    void clear();

  private:
    struct Job {
        model::SurfaceMaterial material;
        materials::FileReader read;
        materials::MaterialLookup lookup;
    };
    struct Done {
        std::optional<model::Image> image;
        std::string problem;
    };
    void work();

    drivers::Renderer& renderer_;
    std::uint64_t image_ = 0;
    std::string problem_;
    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::optional<Job> job_;
    std::optional<Done> done_;
    bool busy_ = false, stop_ = false, forget_ = false;
    std::thread thread_;
};

} // namespace oe::editor_app

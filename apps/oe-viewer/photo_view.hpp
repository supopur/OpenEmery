#pragma once
// Photo mode in the running game (docs/studio-plan.md): opens PhotoMode over the viewer's scene, holds
// this player's picture still, lays the world overrides over a frame and saves pictures. Single-player
// pauses meanwhile; in a network game only this picture stands still.

#include "photo_mode.hpp"
#include "scene.hpp"
#include "shot_view.hpp"
#include "sim_view.hpp"

#include <optional>
#include <string>

namespace oe::viewer {

class PhotoView {
  public:
    bool open() const { return mode_.open(); }
    // Needs a running simulation with a picture.
    void enter(drivers::Renderer& gpu, AssetLoader& loader, Scene& scene, SimView& sim, float fog);
    void leave(Scene& scene, SimView& sim);

    // Once a frame before the scene is built. False: photo mode was closed.
    bool frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height, float dt,
               Scene& scene, const MapStream& stream, SimView& sim);
    // A picture was asked for: this frame is drawn at that size and taken instead of shown.
    bool taking() const { return taking_; }
    std::uint32_t picture_width() const { return width_; }
    std::uint32_t picture_height() const { return height_; }
    void take(const Result<model::Image>& picture);
    bool stepped() const { return stepped_; } // this frame went one tick on

    render::FrameParams::Part part() const; // of the window, where the preview goes
    ShotView& view() { return view_; }
    const render::UiDrawList& list() const { return mode_.list(); }
    bool typing() const { return mode_.typing(); }

  private:
    PhotoMode mode_;
    ShotView view_;
    bool resume_ = false; // the game ran before
    bool taking_ = false, stepped_ = false;
    int steps_due_ = 0;   // ticks asked of the server that have not arrived
    bool route_ = false, roads_ = false; // overlays shown before
    std::uint32_t width_ = 0, height_ = 0;
};

} // namespace oe::viewer

#pragma once
// The cinematic vehicle camera while playing (docs/studio-plan.md "Cinematic camera"): as long as a key is
// held, studio::CinematicCamera films the selected vehicle. It changes the picture only.
//
// The game must go on seeing the player's camera (it is reported to the server): call restore() at the
// top of each frame and frame() from SimView::frame()'s `before_draw` hook (after Scene::control() and
// camera sync, before culling, animation and lights read scene.camera).

#include "oe/render/camera.hpp"
#include "oe/sim/ids.hpp"
#include "oe/studio/cinematic.hpp"
#include "scene.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::viewer {

class SimView;

class CinematicView {
  public:
    // Once a frame; `held`: the key is down. `stream`: keeps the camera out of buildings; null: it may
    // stand in one. True while the scene's camera is the cinematic one.
    bool frame(bool held, float dt, Scene& scene, const SimView& sim, const MapStream* stream = nullptr);
    // Puts the player's camera back into the scene (nothing while the scene has it).
    void restore(Scene& scene);
    bool active() const { return camera_.has_value(); } // blend out the HUD

  private:
    void end(Scene& scene);
    void keep_clear(studio::CinematicPose& pose, const MapStream& stream);

    std::optional<studio::CinematicCamera> camera_;
    render::Camera player_; // the scene's own, for the way back
    bool shown_ = false;    // the scene holds the cinematic camera
    bool lost_ = false;     // the vehicle went: nothing until the key is let go
    sim::ObjectId vehicle_;
    studio::VehicleState state_;
    std::uint64_t takes_ = 0; // another choice of shots each time
    std::vector<MapStream::PickHit> hits_;
};

} // namespace oe::viewer

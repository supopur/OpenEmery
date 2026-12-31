#pragma once
// Carries out what scripts ask of a view's camera (model::ScriptCamera, docs/sim.md
// "Script camera and sound"): moves, follow, turns, shake and locks. It knows nothing of
// the simulation; one driver per view.

#include "oe/core/math.hpp"
#include "oe/model/map.hpp"
#include "oe/model/script_view.hpp"
#include "oe/render/camera.hpp"

#include <cstdint>
#include <functional>
#include <optional>

namespace oe::render {

// Puts the camera's eye at `eye` looking along `forward` (length 1), with the point it
// looks at on the ground (`ground_height` may be empty: level 0).
void set_camera_pose(Camera& camera, Vec3 eye, Vec3 forward,
                     const std::function<float(float, float)>& ground_height);
// Leave the fallback view intact if the saved camera does not look down onto the map.
void set_map_camera(Camera& camera, const model::MapCameraView& start, const model::Heightfield& terrain);

// Slide the pivot horizontally, relative to the heading. Travel is measured in fractions
// of camera height above the terrain. The caller follows the ground after all input.
void scroll_map_camera(Camera& camera, Vec2 travel, const model::Heightfield& terrain);

// The camera's view direction, length 1.
Vec3 camera_direction(const Camera& camera);

struct ScriptCameraScene {
    double time = 0; // simulation time, also between ticks
    bool cutscene = false;
    std::function<std::optional<Vec3>(std::uint32_t)> object_position;
    std::function<float(float, float)> ground_height;
};

class ScriptCameraDriver {
public:
    // Once per frame, after the player's own camera input: undoes what the player may not
    // do and applies the script's shot.
    void apply(Camera& camera, const model::ScriptCamera& state, const ScriptCameraScene& scene);
    // Something else put the camera there (Camera::Set): it stays.
    void place(const Camera& camera);
    bool moving() const { return moving_; }

private:
    struct Pose {
        Vec3 eye, forward;
    };

    bool started_ = false;
    Camera held_; // last frame's camera without the shake
    Vec3 shake_offset_{};
    bool cutscene_ = false;
    std::optional<Camera> saved_; // the camera when the cut-scene began
    std::uint32_t move_ = 0;
    std::uint32_t spin_ = 0;
    float spun_ = 0; // radians of the current turn applied
    bool moving_ = false;
    bool restoring_ = false;
    Pose from_, to_;
};

} // namespace oe::render

#pragma once
// What scripts ask of the players' cameras and speakers (legacy Camera::, Audio:: and the
// ambient sound functions). It is state of the simulation; each view carries it out with
// its own camera and mixer (docs/sim.md, "Script camera and sound").

#include "oe/core/math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

// A camera saved in a map. Angles in degrees as the map stores them: yaw from +X
// counter-clockwise (**likely**), pitch positive downwards.
struct MapCameraView {
    std::string name;
    Vec3 position;
    float yaw = 0;
    float pitch = 0;
    float roll = 0;
    bool operator==(const MapCameraView&) const = default;
};

inline constexpr float kRadiansPerDegree = 0.017453292519943295f;

// The view direction of legacy angles (degrees), length 1.
inline Vec3 camera_forward(float yaw, float pitch) {
    const float y = yaw * kRadiansPerDegree;
    const float p = pitch * kRadiansPerDegree;
    return {std::cos(y) * std::cos(p), std::sin(y) * std::cos(p), -std::sin(p)};
}

// The legacy angles of a direction; 0, 0 for a zero one.
inline void camera_angles(Vec3 forward, float& yaw, float& pitch) {
    const float length = std::hypot(forward.x, forward.y, forward.z);
    if (!(length > 0)) {
        yaw = pitch = 0;
        return;
    }
    yaw = std::atan2(forward.y, forward.x) / kRadiansPerDegree;
    pitch = std::asin(std::clamp(-forward.z / length, -1.0f, 1.0f)) / kRadiansPerDegree;
}

// What the player may not do with the camera (ScriptCamera::locks).
inline constexpr std::uint8_t kCameraLockMove = 1;
inline constexpr std::uint8_t kCameraLockRotate = 2;
inline constexpr std::uint8_t kCameraLockZoom = 4;
inline constexpr std::uint8_t kCameraLockAll = 7;

struct ScriptCamera {
    // The last move a script asked for; `move` grows with each.
    std::uint32_t move = 0;
    bool restore = false; // back to where the view was when the cut-scene began
    Vec3 eye;
    Vec3 forward; // zero: the view keeps its own
    float seconds = 0;
    double move_started = 0; // simulation time

    std::uint32_t follow = 0; // object the view stays with; 0: none
    Vec3 offset;              // eye from the object; zero: as far as the view is
    std::uint32_t look_at = 0; // object the view turns to; 0: none

    // A turn around the point looked at; `spin` grows with each new one.
    std::uint32_t spin = 0;
    float spin_rate = 0;  // radians per second, positive counter-clockwise
    float spin_angle = 0; // radians in all
    double spin_started = 0;

    std::uint32_t shake = 0; // grows with each new one
    float shake_strength = 0;
    float shake_seconds = 0;
    double shake_started = 0;
    bool shake_enabled = true;

    std::uint8_t locks = 0;
    std::uint8_t inverted_wheel = 0; // kInvertWheel... bits (oe/model/controls.hpp)
    bool cutscene = false; // the player's camera is in a cut-scene: no input, a view remembers its camera
    float min_pitch = -1; // degrees; negative: none
    float max_pitch = -1;

    bool operator==(const ScriptCamera&) const = default;
};

// The volume a script gave a map's ambient sound, by the area's name or its file.
struct AmbientVolume {
    std::string name;
    bool by_file = false;
    float volume = 1;
    bool operator==(const AmbientVolume&) const = default;
};

struct ScriptAudio {
    std::uint32_t soundtrack_started = 0; // grows with each PlaySoundtrack and StopSoundtrack
    std::string soundtrack;               // empty: none
    float music_level = 0;
    std::vector<AmbientVolume> ambient;
    bool operator==(const ScriptAudio&) const = default;
};

} // namespace oe::model

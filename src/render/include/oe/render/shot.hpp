#pragma once
// A photographed view (docs/studio-plan.md): the camera with a real lens, and what the picture
// overrides of the world. Used by photo mode, Studio's clips and the export. Nothing here
// reaches the simulation.

#include "oe/model/look.hpp"
#include "oe/render/camera.hpp"
#include "oe/render/frame.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::render {

inline constexpr float kShotUnitsPerMetre = 62.5f; // docs/sim.md
inline constexpr float kSensorHeightMm = 24;       // full frame
inline constexpr float kMinFocalMm = 14, kMaxFocalMm = 400;
inline constexpr float kMinStop = 1.2f, kMaxStop = 22;

float fov_from_focal(float mm); // vertical, radians
float focal_from_fov(float fov);

struct Lens {
    float focal_mm = 35;
    bool blur = false;        // depth of field
    float f_stop = 2.8f;
    float focus = 1000;       // world units along the view, from the eye
    std::uint8_t blades = 0;  // of the aperture, 5..9; 0: round
    float blade_turn = 0;     // radians
    float squeeze = 1;        // 1 round, 2 anamorphic: bokeh twice as high as wide
    float cat_eye = 0;        // 0..1: bokeh cut off towards the corners
    float tilt_shift = 0;     // 0..1: a sharp band in place of the depth of field
    float tilt_centre = 0.5f; // of the picture's height, from the top
    float tilt_width = 0.2f;
    float shutter = 0;        // seconds the shutter is open; 0: no motion blur
    float aberration = 0;     // 0..1, colour fringes
    float distortion = 0;     // -1 pincushion .. 1 barrel
    float flare = 0;          // 0..1, streaks and ghosts of bright lights
    bool peaking = false;     // marks what is sharp; never in a finished picture
    bool operator==(const Lens&) const = default;
};

struct Shot {
    Camera camera; // its fov follows lens.focal_mm (apply_lens)
    Lens lens;
    bool operator==(const Shot&) const = default;
};
void apply_lens(Shot& shot); // camera.fov from the focal length

struct StudioLight {
    Light light; // Point or Spot; colour times strength
    bool on = true;
};

// What the picture shows instead of the game's; empty: as the game has it.
struct SceneOverrides {
    std::optional<float> hour;                  // 0..24
    std::optional<float> sun_azimuth, sun_height; // degrees
    std::optional<float> rain, snow, storm, fog; // 0..1
    std::optional<float> wind_x, wind_y;         // metres a second
    std::optional<float> wetness, snow_cover;    // 0..1, everywhere alike
    std::optional<bool> puddles;                 // unset uses the graphics setting
    std::optional<model::LookValues> look;       // over the look files (LookView::edit)
    std::vector<StudioLight> lights;
    bool any() const {
        return hour || sun_azimuth || sun_height || rain || snow || storm || fog || wind_x || wind_y || wetness ||
               snow_cover || puddles || look || !lights.empty();
    }
};

// What the lens pass of the renderer needs (FrameParams::lens); off by default.
struct LensFrame {
    bool enabled = false;
    // Radius of the blur circle in pixels of a surface at `distance` along the view:
    // blur_scale * (1 / focus - 1 / distance), clamped to max_blur; negative in front of the focus.
    float blur_scale = 0, focus = 0, max_blur = 0;
    float blades = 0, blade_turn = 0, squeeze = 1, cat_eye = 0;
    float tilt_shift = 0, tilt_centre = 0.5f, tilt_width = 0.2f;
    float aberration = 0, distortion = 0, flare = 0;
    bool peaking = false;
    // Camera motion blur: a point of this frame's clip space to where it was when the shutter opened.
    float motion = 0; // 0: none
    Mat4 reproject{};
};
// `previous`: view * projection of the last frame, `dt` seconds ago; null: no motion blur.
// One of `count` pictures whose mean is a frame with real depth of field and smooth edges: moves the eye
// over the lens' opening, keeping what is in focus in place, and the picture within a pixel. What the
// opening's points leave between them the lens' own blur fills. No shutter: the caller moves time.
void sample_shot(Shot& shot, std::uint32_t index, std::uint32_t count, float width, float height);

LensFrame lens_frame(const Shot& shot, float aspect, std::uint32_t height, const Mat4* previous, float dt);

} // namespace oe::render

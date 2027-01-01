#pragma once
// Lays a photographed view (render::Shot, render::SceneOverrides) over the viewer's scene and frame.
// Photo mode and Studio each have one; the viewer's loop asks the active one.

#include "oe/render/precipitation.hpp"
#include "oe/render/shot.hpp"
#include "oe/sim/weather.hpp"
#include "scene.hpp"

#include <cstdint>
#include <optional>

namespace oe::viewer {

class ShotView {
  public:
    void open(const Scene& scene); // keeps what the scene had, for close()
    void close(Scene& scene);
    bool active() const { return open_; }
    float sun_azimuth() const { return sun_azimuth_; } // the scene's own
    float sun_elevation() const { return sun_elevation_; }

    // This frame's view: moves the scene's camera, sun and look.
    void show(const render::Shot& shot, const render::SceneOverrides& overrides, Scene& scene);
    void restart() { last_view_projection_.reset(); } // the camera jumped: no motion blur across it
    // This frame is a finished picture: no peaking marks.
    void set_taking(bool taking) { taking_ = taking; }

    // Each does nothing while inactive. apply_time: after SimView::frame(), which sets the scene's clock.
    void apply_time(Scene& scene) const;
    void apply(sim::WeatherValues& weather) const;
    void apply(render::PrecipitationInput& in) const;
    void apply(render::GroundWeatherFrame& ground) const;
    std::optional<float> fog() const;
    void add_lights(render::FrameParams& frame) const;
    // `dt`: seconds of the world since the last frame. `follow` false: that frame stays the last one.
    void apply_lens(render::FrameParams& frame, float aspect, std::uint32_t height, float dt, bool follow = true);

  private:
    bool open_ = false, taking_ = false;
    render::Shot shot_;
    render::SceneOverrides overrides_;
    render::Camera camera_; // the scene's own, for the way back
    float sun_azimuth_ = 0, sun_elevation_ = 0;
    std::optional<model::LookValues> look_edit_;
    render::LensFrame lens_;
    float last_aspect_ = 0;
    std::optional<Mat4> last_view_projection_;
};

} // namespace oe::viewer

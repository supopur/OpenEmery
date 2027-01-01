#include "shot_view.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::viewer {

using render::operator*;

void ShotView::open(const Scene& scene) {
    camera_ = scene.camera;
    sun_azimuth_ = scene.sun_azimuth;
    sun_elevation_ = scene.sun_elevation;
    look_edit_ = scene.look.edit;
    last_view_projection_.reset();
    taking_ = false;
    open_ = true;
}

void ShotView::close(Scene& scene) {
    if (!open_) {
        return;
    }
    scene.camera = camera_;
    scene.sun_azimuth = sun_azimuth_;
    scene.sun_elevation = sun_elevation_;
    scene.look.edit = look_edit_;
    open_ = false;
}

void ShotView::show(const render::Shot& shot, const render::SceneOverrides& overrides, Scene& scene) {
    shot_ = shot;
    overrides_ = overrides;
    scene.camera = shot.camera;
    scene.sun_azimuth = overrides.sun_azimuth.value_or(sun_azimuth_);
    scene.sun_elevation = overrides.sun_height.value_or(sun_elevation_);
    scene.look.edit = overrides.look ? overrides.look : look_edit_;
}

void ShotView::apply_time(Scene& scene) const {
    if (active() && overrides_.hour) {
        scene.day_seconds = static_cast<double>(*overrides_.hour) * 3600.0;
    }
}

void ShotView::apply(sim::WeatherValues& weather) const {
    if (!active()) {
        return;
    }
    const auto& o = overrides_;
    weather.rain = o.rain.value_or(weather.rain);
    weather.snow = o.snow.value_or(weather.snow);
    weather.storm = o.storm.value_or(weather.storm);
    weather.wind_x = o.wind_x.value_or(weather.wind_x);
    weather.wind_y = o.wind_y.value_or(weather.wind_y);
}

void ShotView::apply(render::PrecipitationInput& in) const {
    if (!active()) {
        return;
    }
    const auto& o = overrides_;
    in.rain = o.rain.value_or(in.rain);
    in.snow = o.snow.value_or(in.snow);
    in.wind_x = o.wind_x.value_or(in.wind_x);
    in.wind_y = o.wind_y.value_or(in.wind_y);
}

void ShotView::apply_ground(render::FrameParams& frame) const {
    if (!active()) {
        return;
    }
    const auto& o = overrides_;
    auto& ground = frame.ground;
    ground.rain = o.rain.value_or(ground.rain);
    ground.puddles = o.puddles.value_or(ground.puddles);
    // Both channels share one grid. A uniform value replaces only its own channel.
    if (o.wetness) {
        frame.wetness = std::clamp(*o.wetness, 0.0f, 1.0f);
        ground.wet_all = frame.wetness;
    }
    if (o.snow_cover) ground.snow_all = std::clamp(*o.snow_cover, 0.0f, 1.0f);
    // An explicit wet shot needs at least the basic gloss pass, even on a dry graphics preset.
    if ((o.wetness.value_or(0) > 0 || o.puddles.value_or(false)) && ground.wet_quality == 0) {
        ground.wet_quality = 1;
    }
}

std::optional<float> ShotView::fog() const {
    return active() ? overrides_.fog : std::nullopt;
}

void ShotView::add_lights(render::FrameParams& frame) const {
    if (!active()) {
        return;
    }
    for (const auto& light : overrides_.lights) {
        if (light.on && frame.light_count < render::kMaxLights) {
            frame.lights[frame.light_count++] = light.light;
        }
    }
}

void ShotView::apply_lens(render::FrameParams& frame, float aspect, std::uint32_t height, float dt,
                          bool follow) {
    if (!active()) {
        return;
    }
    const Mat4 now = frame.projection * frame.view;
    if (std::abs(aspect - last_aspect_) > 0.01f) {
        last_view_projection_.reset(); // the picture's shape changed, the camera did not move
    }
    lens_ = render::lens_frame(shot_, aspect, height,
                               last_view_projection_ ? &*last_view_projection_ : nullptr, dt);
    if (taking_) {
        lens_.peaking = false;
    }
    if (follow) {
        last_view_projection_ = now;
        last_aspect_ = aspect;
    }
    frame.lens = lens_.enabled ? &lens_ : nullptr;
}

} // namespace oe::viewer

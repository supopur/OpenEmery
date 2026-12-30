#include "oe/editor/viewport_controller.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>

namespace oe::editor {
namespace {

using render::Camera;
using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kRadiansPerPixel = 0.005f;
constexpr float kLookRadiansPerPixel = 0.003f;
constexpr float kPixelsPerScroll = 10;  // two fingers, as a drag
constexpr float kNotch = 0.88f;         // the distance after one notch of the wheel
constexpr float kScrollZoom = 0.25f;    // notches per unit of two fingers
constexpr float kZoomPerPixel = 0.008f; // of the logarithm of the distance
constexpr double kGestureGap = 0.4;     // seconds without a scroll end a gesture
constexpr float kMaxLookPitch = 1.55f;

constexpr const char* kSides[] = {"front", "back", "right", "left", "top", "bottom"};

render::Quat side_orientation(ViewSide side, bool vehicle) {
    const ViewAngles angles = view_from(side_axis(side, vehicle), vehicle);
    Camera camera;
    camera.look_along(angles.yaw, angles.pitch);
    return camera.orientation;
}

} // namespace

std::optional<ViewSide> side_of(const Camera& camera, bool vehicle) {
    const Vec3 from = camera.forward() * -1.0f;
    for (int i = 0; i < 6; ++i) {
        const auto side = static_cast<ViewSide>(i);
        if (render::length(from - side_axis(side, vehicle)) < 1e-2f) {
            return side;
        }
    }
    return std::nullopt;
}

void pivot_on_ground(Camera& camera, std::optional<Vec3> ground, float max_distance) {
    if (!ground || camera.orthographic) {
        return;
    }
    const float depth = camera.depth_of(*ground);
    if (!(depth >= Camera::kMinDistance && depth <= max_distance)) {
        return;
    }
    camera.pivot = camera.eye() + camera.forward() * depth;
    camera.distance = depth;
}

void ViewportController::note_lens(bool was_orthographic, bool is_orthographic) {
    if (was_orthographic != is_orthographic) {
        message_ = is_orthographic ? "view: orthographic" : "view: perspective";
    }
}

Vec3 ViewportController::orbit_center(const Camera& camera, const ViewportWorld& world,
                                      std::optional<Vec2> pointer) const {
    if (options.orbit_selection && world.selection) {
        return *world.selection;
    }
    if (options.auto_depth && pointer && world.surface_at) {
        if (const auto hit = world.surface_at(*pointer)) {
            return *hit;
        }
    }
    return camera.pivot;
}

void ViewportController::turn(Camera& camera, float yaw, float pitch, Vec3 center) const {
    if (options.trackball) {
        camera.tumble(yaw, pitch, center);
    } else {
        camera.orbit(yaw, pitch, center);
    }
}

void ViewportController::orbit(Camera& camera, Vec2 pixels, const ViewportWorld& world) {
    transition_.stop();
    const bool was = camera.orthographic;
    const Vec3 center = center_ ? *center_ : orbit_center(camera, world, std::nullopt);
    // Upside down, dragging right still turns the picture the same way.
    const bool flipped = !options.trackball && (dragging_ ? flipped_ : camera.up().z < -0.01f);
    turn(camera, (flipped ? -pixels.x : pixels.x) * kRadiansPerPixel, pixels.y * kRadiansPerPixel, center);
    note_lens(was, camera.orthographic);
}

void ViewportController::pan(Camera& camera, Vec2 pixels, float view_height) {
    transition_.stop();
    camera.pan(pixels.x, pixels.y, view_height, depth_ ? *depth_ : camera.distance);
}

void ViewportController::zoom(Camera& camera, float notches, const ViewportWorld& world) {
    transition_.stop();
    if (world.ground_along) {
        pivot_on_ground(camera, world.ground_along(camera.eye(), camera.forward()), world.max_distance);
    }
    const Vec3 about = options.orbit_selection && world.selection ? *world.selection : camera.pivot;
    camera.zoom(std::pow(kNotch, notches), about, world.min_distance, world.max_distance);
}

void ViewportController::zoom_about(Camera& camera, float factor, Vec2 pointer, Vec2 size,
                                    const ViewportWorld& world) const {
    if (world.ground_along) {
        pivot_on_ground(camera, world.ground_along(camera.eye(), camera.forward()), world.max_distance);
    }
    Vec3 about = camera.pivot;
    std::optional<Vec3> hit;
    if (options.auto_depth && world.surface_at) {
        hit = world.surface_at(pointer);
    }
    if (hit) {
        about = *hit;
    } else if (options.zoom_to_pointer) {
        about = camera.point_at(pointer, size, camera.orthographic ? camera.eye_distance() : camera.distance);
        if (world.ground_along && !camera.orthographic) {
            const Vec3 eye = camera.eye();
            const auto ground = world.ground_along(eye, render::normalize(about - eye));
            if (ground && camera.depth_of(*ground) <= world.max_distance) {
                about = *ground;
            }
        }
    }
    camera.zoom(factor, about, world.min_distance, world.max_distance);
}

void ViewportController::input(Camera& camera, const ViewportInput& in, const ViewportWorld& world) {
    if (flying_) {
        return;
    }
    // A gesture begins with the button going down, or a scroll after a pause.
    const bool scrolling = in.scroll.x != 0 || in.scroll.y != 0;
    const bool began = (in.middle && !dragging_) || (scrolling && in.time - scrolled_ > kGestureGap);
    if (began) {
        center_.reset();
        depth_.reset();
        flipped_ = camera.up().z < -0.01f;
        const Vec3 center = orbit_center(camera, world, in.pointer);
        if ((options.orbit_selection && world.selection) || options.auto_depth) {
            center_ = center;
        }
        if (options.auto_depth && world.surface_at) {
            if (const auto hit = world.surface_at(in.pointer)) {
                depth_ = camera.depth_of(*hit);
            }
        }
    } else if (!in.middle && in.time - scrolled_ > kGestureGap) {
        center_.reset();
        depth_.reset();
    }
    dragging_ = in.middle;
    if (scrolling) {
        scrolled_ = in.time;
    }

    if (in.middle && (in.drag.x != 0 || in.drag.y != 0)) {
        if (in.shift) {
            pan(camera, in.drag, in.size.y);
        } else if (in.command) {
            transition_.stop();
            // Down is away, as Blender zooms; about where the button went down.
            zoom_about(camera, std::exp(in.drag.y * kZoomPerPixel), Vec2{in.size.x / 2, in.size.y / 2},
                       in.size, world);
        } else {
            orbit(camera, in.drag, world);
        }
    }
    if (scrolling) {
        const Vec2 pixels{in.scroll.x * kPixelsPerScroll, in.scroll.y * kPixelsPerScroll};
        if (!in.touchpad) {
            transition_.stop();
            zoom_about(camera, std::pow(kNotch, in.scroll.y), in.pointer, in.size, world);
        } else if (in.command) { // fingers up zoom in
            transition_.stop();
            zoom_about(camera, std::pow(kNotch, -in.scroll.y * kScrollZoom), in.pointer, in.size, world);
        } else if (in.shift) {
            pan(camera, pixels, in.size.y);
        } else {
            orbit(camera, pixels, world);
        }
    }
    if (in.pinch != 1 && in.pinch > 0) { // twice as far apart, twice as near
        transition_.stop();
        zoom_about(camera, 1 / in.pinch, in.pointer, in.size, world);
    }
}

void ViewportController::orbit_step(Camera& camera, float yaw, float pitch, const ViewportWorld& world) {
    const bool was = camera.orthographic;
    Camera goal = transition_.goal(camera);
    turn(goal, yaw, pitch, orbit_center(goal, world, std::nullopt));
    transition_.start(camera, goal, options.smooth ? render::CameraTransition::kSeconds : 0);
    note_lens(was, goal.orthographic);
}

void ViewportController::look_from(Camera& camera, ViewSide side, bool vehicle) {
    Camera goal = transition_.goal(camera);
    goal.look_from(side_orientation(side, vehicle));
    transition_.start(camera, goal, options.smooth ? render::CameraTransition::kSeconds : 0);
    message_ = std::string("view: ") + kSides[static_cast<int>(side)];
}

void ViewportController::look_opposite(Camera& camera, bool vehicle) {
    const auto now = side_of(transition_.goal(camera), vehicle);
    look_from(camera, now ? opposite(*now) : ViewSide::Front, vehicle);
}

void ViewportController::toggle_orthographic(Camera& camera) {
    Camera goal = transition_.goal(camera);
    goal.set_orthographic(!goal.orthographic);
    transition_.start(camera, goal, options.smooth ? render::CameraTransition::kSeconds : 0);
    message_ = goal.orthographic ? "view: orthographic" : "view: perspective";
}

void ViewportController::glide(Camera& camera, const Camera& before) {
    if (camera == before) {
        return;
    }
    const Camera goal = camera;
    camera = before;
    transition_.start(camera, goal, options.smooth ? render::CameraTransition::kSeconds : 0);
}

void ViewportController::update(Camera& camera, float dt) {
    transition_.update(camera, dt);
}

void ViewportController::start_flying(Camera& camera) {
    if (flying_) {
        return;
    }
    transition_.stop();
    flying_ = true;
    speed_ = 1;
    before_flight_ = camera;
    note_lens(camera.orthographic, false);
    camera.set_orthographic(false);
}

void ViewportController::fly(Camera& camera, const FlyInput& in, const ViewportWorld& world) {
    if (!flying_) {
        return;
    }
    speed_ = std::clamp(speed_ * std::pow(1.25f, in.wheel), 0.05f, 20.0f);
    const float pitch = camera.pitch();
    const float wanted = std::clamp(pitch + in.look.y * kLookRadiansPerPixel, -kMaxLookPitch, kMaxLookPitch);
    camera.turn(in.look.x * kLookRadiansPerPixel, wanted - pitch);
    // At the pace of what was looked at, and never so slow that a close-up cannot leave.
    const float pace = std::max(before_flight_.distance, world.min_distance * 4) * 0.8f * speed_ *
                       (in.fast ? 3.0f : 1.0f) * (in.slow ? 0.25f : 1.0f) * in.dt;
    camera.move((camera.right() * in.right + camera.forward() * in.forward + Vec3{0, 0, in.up}) * pace);
}

void ViewportController::stop_flying(Camera& camera, bool keep) {
    if (!flying_) {
        return;
    }
    flying_ = false;
    if (!keep) {
        note_lens(camera.orthographic, before_flight_.orthographic);
        camera = before_flight_;
    }
}

} // namespace oe::editor

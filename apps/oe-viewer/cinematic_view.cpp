#include "cinematic_view.hpp"

#include "oe/render/math.hpp"
#include "oe/render/shot.hpp"
#include "oe/sim/snapshot.hpp"
#include "oe/sim/world.hpp"
#include "oe/studio/evaluate.hpp"
#include "oe/studio/shake.hpp"
#include "sim_view.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::viewer {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kMetre = render::kShotUnitsPerMetre;
constexpr float kSmoothing = 0.25f; // seconds: heading, height and speed

struct GameGround final : studio::Ground {
    explicit GameGround(const GameLink& link) : game(link) {}
    float height(float x, float y) const override { return game.ground_height(x, y); }
    const GameLink& game;
};

// The vehicle as this frame shows it, between the two states. Empty: it is gone.
std::optional<studio::VehicleState> shown_state(const GameLink& game, sim::ObjectId id) {
    const auto view = game.view();
    if (!view.latest) {
        return std::nullopt;
    }
    const sim::ObjectState* b = view.latest->find(id);
    if (!b || (b->flags & sim::kHidden) != 0) {
        return std::nullopt;
    }
    Vec3 position = b->position;
    Mat3 rotation = b->rotation;
    if (const sim::ObjectState* a = view.previous ? view.previous->find(id) : nullptr) {
        sim::interpolate(*a, *b, view.alpha, position, rotation);
    }
    studio::VehicleState out;
    out.position = position;
    // A vehicle's +X is its front; the camera's heading is 0 towards +Y.
    out.heading = std::atan2(rotation.m[0][0], rotation.m[1][0]);
    out.speed = std::abs(b->speed);
    return out;
}

sim::ObjectId selected_vehicle(const SimView& sim) {
    for (const sim::ObjectId id : sim.selection()) {
        const SimView::UnitInfo* unit = sim.unit(id);
        if (unit && unit->vehicle) {
            return id;
        }
    }
    return sim::kNoObject;
}

} // namespace

void CinematicView::restore(Scene& scene) {
    if (shown_) {
        scene.camera = player_;
        shown_ = false;
    }
}

void CinematicView::end(Scene& scene) {
    restore(scene);
    camera_.reset();
    vehicle_ = sim::kNoObject;
}

bool CinematicView::frame(bool held, float dt, Scene& scene, const SimView& sim, const MapStream* stream) {
    if (!held) {
        lost_ = false;
        if (camera_) {
            end(scene);
        }
        return false;
    }
    const GameLink* game = sim.game();
    if (lost_ || !game) {
        if (camera_) {
            end(scene);
        }
        return false;
    }
    const bool starting = !camera_;
    const sim::ObjectId id = starting ? selected_vehicle(sim) : vehicle_;
    const auto now = id ? shown_state(*game, id) : std::nullopt;
    if (!now) {
        if (!starting) {
            lost_ = true;
            end(scene);
        }
        return false;
    }
    if (starting) {
        vehicle_ = id;
        state_ = *now;
        camera_.emplace(studio::mix_bits(id.value, ++takes_));
    } else {
        const float blend = 1 - std::exp(-std::max(dt, 0.0f) / kSmoothing);
        state_.position.x = now->position.x;
        state_.position.y = now->position.y;
        state_.position.z += (now->position.z - state_.position.z) * blend;
        constexpr float kTurn = 2 * std::numbers::pi_v<float>;
        state_.heading += std::remainder(now->heading - state_.heading, kTurn) * blend;
        state_.speed += (now->speed - state_.speed) * blend;
    }
    if (!shown_) {
        player_ = scene.camera;
    }
    studio::CinematicPose pose = camera_->update(state_, dt, GameGround(*game));
    if (stream) {
        keep_clear(pose, *stream);
    }
    render::Lens lens;
    lens.focal_mm = pose.focal_mm;
    lens.focus = std::max(render::length(pose.aim - pose.eye), kMetre);
    scene.camera = studio::make_shot(pose.eye, studio::aim_orientation(pose.eye, pose.aim), lens).camera;
    shown_ = true;
    return true;
}

// One ray from what is looked at towards the camera: in front of what stands in the way, or from above
// when that is too near.
void CinematicView::keep_clear(studio::CinematicPose& pose, const MapStream& stream) {
    const Vec3 to = pose.eye - pose.aim;
    const float far = render::length(to);
    if (far < kMetre) {
        return;
    }
    const Vec3 direction = to * (1 / far);
    hits_.clear();
    stream.pick_scenery(pose.aim, direction, hits_);
    float near = far;
    for (const MapStream::PickHit& hit : hits_) {
        if (hit.id != vehicle_.value && hit.distance > 0) {
            near = std::min(near, hit.distance);
        }
    }
    if (near >= far) {
        return;
    }
    if (near > 4 * kMetre) {
        pose.eye = pose.aim + direction * (near - 0.5f * kMetre);
    } else {
        pose.eye = pose.aim + Vec3{-std::sin(state_.heading) * 2 * kMetre,
                                   -std::cos(state_.heading) * 2 * kMetre, 9 * kMetre};
    }
}

} // namespace oe::viewer

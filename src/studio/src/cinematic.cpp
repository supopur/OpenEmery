#include "oe/studio/cinematic.hpp"

#include "oe/render/camera.hpp"
#include "oe/render/shot.hpp"
#include "oe/studio/shake.hpp"

#include <algorithm>
#include <cmath>

namespace oe::studio {
namespace {

constexpr float kMetre = render::kShotUnitsPerMetre;
constexpr float kAboveGround = 0.3f * kMetre;

float duration_of(std::uint64_t bits) { return 3 + 3 * unit_float(mix_bits(bits, 1)); }

} // namespace

CinematicCut first_cut(std::uint64_t seed) {
    CinematicCut cut;
    cut.bits = mix_bits(seed, 0);
    cut.shot = static_cast<CinematicShot>(cut.bits % kCinematicShots);
    cut.duration = duration_of(cut.bits);
    return cut;
}

CinematicCut next_cut(std::uint64_t seed, const CinematicCut& cut) {
    CinematicCut next;
    next.index = cut.index + 1;
    next.bits = mix_bits(seed, next.index);
    // One of the other shots.
    const auto step = 1 + next.bits % (kCinematicShots - 1);
    next.shot = static_cast<CinematicShot>((static_cast<std::uint64_t>(cut.shot) + step) % kCinematicShots);
    next.start = cut.start + cut.duration;
    next.duration = duration_of(next.bits);
    return next;
}

CinematicCut cut_at(std::uint64_t seed, double time) {
    CinematicCut cut = first_cut(seed);
    for (int i = 0; i < 100000 && time >= cut.start + cut.duration; ++i) {
        cut = next_cut(seed, cut);
    }
    return cut;
}

CinematicPose cinematic_pose(const CinematicCut& cut, const VehicleState& anchor, const VehicleState& now,
                             double age, const Ground& ground) {
    const float side = ((cut.bits >> 8) & 1) != 0 ? 1.0f : -1.0f;
    // A point `right`, `ahead` and `up` metres from a vehicle.
    const auto by = [](const VehicleState& v, float right, float ahead, float up) {
        const float s = std::sin(v.heading), c = std::cos(v.heading);
        return Vec3{v.position.x + (c * right + s * ahead) * kMetre,
                    v.position.y + (-s * right + c * ahead) * kMetre, v.position.z + up * kMetre};
    };
    CinematicPose pose;
    pose.aim = by(now, 0, 0, 0.9f);
    switch (cut.shot) {
    case CinematicShot::Passing: {
        // Stands at the roadside where the vehicle will pass half way through the shot.
        const float ahead = std::clamp(anchor.speed / kMetre * cut.duration * 0.5f, 8.0f, 80.0f);
        pose.eye = by(anchor, side * 6, ahead, 1.5f);
        break;
    }
    case CinematicShot::FrontCorner:
        pose.eye = by(now, side * 2.8f, 5.5f, 0.5f);
        pose.focal_mm = 28;
        break;
    case CinematicShot::Wheel:
        pose.eye = by(now, side * 3.2f, 2.8f, 0.6f);
        pose.aim = by(now, side * 1.0f, 1.4f, 0.5f);
        pose.focal_mm = 32;
        break;
    case CinematicShot::HighChase:
        pose.eye = by(now, side * 1.5f, -11, 4.5f);
        break;
    case CinematicShot::SideTrack:
        pose.eye = by(now, side * 10, 0.5f, 1.3f);
        pose.focal_mm = 45;
        break;
    case CinematicShot::Helicopter: {
        const float turn = anchor.heading + side * (2.4f + 0.08f * static_cast<float>(age));
        pose.eye = {now.position.x + std::sin(turn) * 25 * kMetre,
                    now.position.y + std::cos(turn) * 25 * kMetre, now.position.z + 18 * kMetre};
        pose.focal_mm = 50;
        break;
    }
    }
    pose.eye.z = std::max(pose.eye.z, ground.height(pose.eye.x, pose.eye.y) + kAboveGround);
    if (cut.shot == CinematicShot::Passing) {
        // A long lens: a vehicle of 7 m fills about half of the picture's height.
        const float dx = pose.aim.x - pose.eye.x, dy = pose.aim.y - pose.eye.y;
        const float metres = std::hypot(dx, dy) / kMetre;
        pose.focal_mm = std::clamp(metres * render::kSensorHeightMm / 14, 35.0f, 180.0f);
    }
    return pose;
}

render::Quat aim_orientation(Vec3 eye, Vec3 aim) {
    const float dx = aim.x - eye.x, dy = aim.y - eye.y, dz = aim.z - eye.z;
    const float flat = std::hypot(dx, dy);
    render::Camera camera;
    camera.look_along(flat > 1e-4f ? std::atan2(dx, dy) : 0.0f, std::atan2(-dz, flat));
    return camera.orientation;
}

void CinematicCamera::reset(std::uint64_t seed) {
    seed_ = seed;
    cut_ = first_cut(seed);
    time_ = 0;
    anchored_ = false;
    pose_ = {};
}

const CinematicPose& CinematicCamera::update(const VehicleState& vehicle, float dt, const Ground& ground) {
    time_ += std::max(dt, 0.0f);
    while (time_ >= cut_.start + cut_.duration) {
        cut_ = next_cut(seed_, cut_);
        anchored_ = false;
        if (time_ - cut_.start > 60) time_ = cut_.start; // after a long stall: start the shot now
    }
    if (!anchored_) {
        anchor_ = vehicle;
        anchored_ = true;
    }
    pose_ = cinematic_pose(cut_, anchor_, vehicle, time_ - cut_.start, ground);
    return pose_;
}

} // namespace oe::studio

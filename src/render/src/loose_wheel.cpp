#include "oe/render/loose_wheel.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace oe::render {
namespace {

// Choices to tune; 62.5 world units are a metre, 1 g is 613 units/s2.
constexpr float kStep = 1.0f / 120;
constexpr float kLongest = 30;         // seconds advanced at once, more than any wheel rolls
constexpr float kGravity = 613;
constexpr float kRollingDrag = 150;    // units/s2 while it rolls
constexpr float kScrapingDrag = 700;   // and once it lies down
constexpr float kSteady = 170;         // units/s: faster than this it stays upright
constexpr float kTip = 14;             // 1/s2: how fast it falls over once it is slow
constexpr float kBounce = 0.42f;
constexpr float kFlat = std::numbers::pi_v<float> / 2;

} // namespace

LooseWheel::LooseWheel(const LooseWheelStart& start, Ground ground)
    : ground_(std::move(ground)), hub_(start.hub), radius_(std::max(start.radius, 1.0f)),
      half_width_(start.half_width), heading_(start.heading), speed_(std::max(start.speed, 0.0f)) {
    lean_ = (start.seed & 1) != 0 ? 0.12f : -0.12f; // the side it will fall to
    rising_ = 90 + static_cast<float>((start.seed >> 1) & 63);
    hop_ = std::max(hub_.z - ground_(hub_.x, hub_.y) - radius_, 0.0f);
}

void LooseWheel::advance(float seconds) {
    if (!(seconds > 0)) {
        return;
    }
    for (float left = std::min(seconds, kLongest); left > 0 && !resting_; left -= kStep) {
        step(std::min(left, kStep));
    }
}

void LooseWheel::step(float dt) {
    const bool flat = std::abs(lean_) >= kFlat;
    const bool aloft = hop_ > 0 || rising_ > 0;
    if (!aloft) {
        speed_ = std::max(speed_ - (flat ? kScrapingDrag : kRollingDrag) * dt, 0.0f);
    }
    // A leaning wheel rolls in a curve towards the side it leans to, ever tighter as it slows.
    if (!flat && !aloft) {
        const float bend = std::clamp(kGravity * std::tan(std::clamp(lean_, -1.0f, 1.0f)) / std::max(speed_, 60.0f),
                                      -3.5f, 3.5f);
        heading_ -= bend * dt;
        if (speed_ < kSteady) {
            tipping_ += kTip * std::sin(lean_) * (1 - speed_ / kSteady) * dt;
        }
        lean_ += tipping_ * dt;
        if (std::abs(lean_) >= kFlat) {
            // It slaps down and rocks once or twice before it lies.
            const float side = lean_ > 0 ? 1.0f : -1.0f;
            if (std::abs(tipping_) > 1.2f) {
                lean_ = side * (kFlat - 1e-3f);
                tipping_ *= -0.35f;
            } else {
                lean_ = side * kFlat;
                tipping_ = 0;
            }
        }
    }
    hub_.x += std::cos(heading_) * speed_ * dt;
    hub_.y += std::sin(heading_) * speed_ * dt;
    rolled_ = std::remainder(rolled_ + speed_ / radius_ * dt, 2 * std::numbers::pi_v<float>);
    if (aloft) {
        rising_ -= kGravity * dt;
        hop_ += rising_ * dt;
        if (hop_ <= 0) {
            hop_ = 0;
            rising_ = rising_ < -60 ? -rising_ * kBounce : 0;
        }
    }
    const float s = std::abs(std::sin(lean_)), c = std::abs(std::cos(lean_));
    hub_.z = ground_(hub_.x, hub_.y) + radius_ * c + half_width_ * s + hop_;
    resting_ = std::abs(lean_) >= kFlat && speed_ <= 0 && hop_ <= 0 && rising_ <= 0;
}

Mat4 LooseWheel::pose() const {
    const float sh = std::sin(heading_), ch = std::cos(heading_);
    const float sl = std::sin(lean_), cl = std::cos(lean_);
    const float sr = std::sin(rolled_), cr = std::cos(rolled_);
    // Rz(heading) * Rx(lean) * Ry(rolled); a positive lean tips the top to the right.
    const Vec3 forward{ch, sh, 0};
    const Vec3 axle{-sh * cl, ch * cl, sl};
    const Vec3 up = cross(forward, axle);
    const Vec3 x = forward * cr - up * sr;
    const Vec3 z = forward * sr + up * cr;
    Mat3 r;
    r.m = {{{x.x, axle.x, z.x}, {x.y, axle.y, z.y}, {x.z, axle.z, z.z}}};
    return affine(r, hub_);
}

} // namespace oe::render

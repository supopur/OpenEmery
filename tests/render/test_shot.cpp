#include "oe/render/shot.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <numbers>

using namespace oe;
using namespace oe::render;

namespace {

float radius_at(const LensFrame& lens, float distance) {
    return std::clamp(lens.blur_scale * (1 / lens.focus - 1 / distance), -lens.max_blur, lens.max_blur);
}

Shot portrait() {
    Shot shot;
    shot.lens.focal_mm = 50;
    shot.lens.blur = true;
    shot.lens.f_stop = 2;
    shot.lens.focus = 125; // 2 m
    apply_lens(shot);
    return shot;
}

} // namespace

TEST_CASE("shot: focal length and field of view are each other's inverse") {
    CHECK(fov_from_focal(12) == doctest::Approx(std::numbers::pi_v<float> / 2));
    for (const float mm : {14.0f, 35.0f, 50.0f, 200.0f, 400.0f}) {
        CHECK(focal_from_fov(fov_from_focal(mm)) == doctest::Approx(mm));
    }
    Shot shot;
    shot.lens.focal_mm = 1000;
    apply_lens(shot);
    CHECK(shot.camera.fov == doctest::Approx(fov_from_focal(kMaxFocalMm)));
}

TEST_CASE("shot: the blur circle of a 50 mm f/2 lens focused at 2 m") {
    const LensFrame lens = lens_frame(portrait(), 16.0f / 9, 1080, nullptr, 0);
    REQUIRE(lens.enabled);
    CHECK(lens.focus == doctest::Approx(125));
    // Far away: f f / (N (S - f)) = 0.641 mm across on the sensor, 14.42 pixels of radius at 1080.
    CHECK(radius_at(lens, 1e9f) == doctest::Approx(14.42f).epsilon(0.001));
    CHECK(radius_at(lens, 125) == doctest::Approx(0));
    CHECK(radius_at(lens, 62.5f) == doctest::Approx(-14.42f).epsilon(0.001));
    CHECK(radius_at(lens, 250) == doctest::Approx(7.21f).epsilon(0.001));
}

TEST_CASE("shot: nothing to do is off") {
    Shot shot;
    CHECK_FALSE(lens_frame(shot, 1.5f, 720, nullptr, 0).enabled);
    shot.lens.shutter = 0.02f;
    const Mat4 same = shot.camera.projection(1.5f) * shot.camera.view();
    CHECK_FALSE(lens_frame(shot, 1.5f, 720, &same, 0.016f).enabled);
}

TEST_CASE("shot: no depth of field for orthographic cameras or with tilt-shift") {
    Shot shot = portrait();
    shot.camera.orthographic = true;
    CHECK(lens_frame(shot, 1.5f, 720, nullptr, 0).blur_scale == 0);
    shot.camera.orthographic = false;
    shot.lens.tilt_shift = 0.5f;
    const LensFrame tilted = lens_frame(shot, 1.5f, 720, nullptr, 0);
    CHECK(tilted.enabled);
    CHECK(tilted.blur_scale == 0);
    CHECK(tilted.max_blur > 0);
}

TEST_CASE("shot: the reprojection finds where a point was") {
    Shot shot;
    shot.camera.pivot = {4000, 3000, 0};
    shot.camera.distance = 800;
    shot.lens.shutter = 0.01f;
    Camera before = shot.camera;
    before.pivot.x -= 20;
    const Mat4 previous = before.projection(1.5f) * before.view();
    const LensFrame lens = lens_frame(shot, 1.5f, 720, &previous, 0.02f);
    REQUIRE(lens.enabled);
    CHECK(lens.motion == doctest::Approx(0.5f));

    const Vec3 point{4050, 3020, 10};
    const Mat4 current = shot.camera.projection(1.5f) * shot.camera.view();
    const auto clip = [&](const Mat4& m, float x, float y, float z) {
        Vec4 r;
        r.x = m.m[0][0] * x + m.m[0][1] * y + m.m[0][2] * z + m.m[0][3];
        r.y = m.m[1][0] * x + m.m[1][1] * y + m.m[1][2] * z + m.m[1][3];
        r.z = m.m[2][0] * x + m.m[2][1] * y + m.m[2][2] * z + m.m[2][3];
        r.w = m.m[3][0] * x + m.m[3][1] * y + m.m[3][2] * z + m.m[3][3];
        return r;
    };
    const Vec4 now = clip(current, point.x, point.y, point.z);
    const Vec4 then = clip(previous, point.x, point.y, point.z);
    const Vec4 found = clip(lens.reproject, now.x / now.w, now.y / now.w, now.z / now.w);
    CHECK(found.x / found.w == doctest::Approx(then.x / then.w).epsilon(0.01));
    CHECK(found.y / found.w == doctest::Approx(then.y / then.w).epsilon(0.01));
}

TEST_CASE("shot: the pictures of a frame keep what is in focus in place and blur the rest") {
    using namespace oe;
    using render::operator*;
    using render::operator+;
    constexpr std::uint32_t kCount = 32;
    constexpr float kWidth = 1920, kHeight = 1080;
    render::Shot shot;
    shot.lens.blur = true;
    shot.lens.focal_mm = 50;
    shot.lens.f_stop = 2;
    shot.lens.focus = 5 * render::kShotUnitsPerMetre;
    shot.lens.shutter = 0.02f;
    shot.camera.distance = shot.lens.focus;
    render::apply_lens(shot);
    const auto on_screen = [](const render::Camera& camera, Vec3 p) {
        const Mat4 m = camera.projection(kWidth / kHeight) * camera.view();
        const auto row = [&](std::size_t r) { return m.m[r][0] * p.x + m.m[r][1] * p.y + m.m[r][2] * p.z + m.m[r][3]; };
        return Vec2{row(0) / row(3) * kWidth / 2, row(1) / row(3) * kHeight / 2}; // pixels
    };
    const render::Camera& own = shot.camera;
    const Vec3 sharp = own.pivot + own.right() * 60.0f + own.up() * 30.0f; // off the middle, in focus
    const Vec3 behind = own.eye() + own.forward() * (shot.lens.focus * 100);
    float apart = 0;
    for (std::uint32_t i = 0; i < kCount; ++i) {
        render::Shot one = shot;
        render::sample_shot(one, i, kCount, kWidth, kHeight);
        CHECK(one.lens.shutter == 0);
        const Vec2 a = on_screen(own, sharp), b = on_screen(one.camera, sharp);
        CHECK(std::hypot(a.x - b.x, a.y - b.y) < 0.8f); // within the pixel
        const Vec2 c = on_screen(own, behind), d = on_screen(one.camera, behind);
        apart = std::max(apart, std::hypot(c.x - d.x, c.y - d.y));
    }
    const render::LensFrame lens = render::lens_frame(shot, kWidth / kHeight, 1080, nullptr, 0);
    const float expected = lens.blur_scale * 0.99f / lens.focus; // the circle's radius that far away
    CHECK(apart == doctest::Approx(expected).epsilon(0.06));
}

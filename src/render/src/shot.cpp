#include "oe/render/shot.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace oe::render {
namespace {

constexpr float kMaxBlurShare = 0.03f; // of the picture's height; gpu_lens.cpp reads the height back from it
constexpr float kMaxMotion = 8;        // times the last frame's movement

using Matrix = std::array<std::array<double, 4>, 4>;

// Gauss-Jordan with partial pivoting, in double: world coordinates are large. False if singular.
bool invert(const Mat4& source, Matrix& out) {
    Matrix a{};
    out = {};
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t j = 0; j < 4; ++j) {
            a[i][j] = static_cast<double>(source.m[i][j]);
        }
        out[i][i] = 1;
    }
    for (std::size_t col = 0; col < 4; ++col) {
        std::size_t best = col;
        for (std::size_t row = col + 1; row < 4; ++row) {
            if (std::abs(a[row][col]) > std::abs(a[best][col])) {
                best = row;
            }
        }
        if (std::abs(a[best][col]) < 1e-30) {
            return false;
        }
        std::swap(a[col], a[best]);
        std::swap(out[col], out[best]);
        const double scale = 1.0 / a[col][col];
        for (std::size_t j = 0; j < 4; ++j) {
            a[col][j] *= scale;
            out[col][j] *= scale;
        }
        for (std::size_t row = 0; row < 4; ++row) {
            if (row == col) {
                continue;
            }
            const double factor = a[row][col];
            for (std::size_t j = 0; j < 4; ++j) {
                a[row][j] -= factor * a[col][j];
                out[row][j] -= factor * out[col][j];
            }
        }
    }
    return true;
}

} // namespace

float fov_from_focal(float mm) {
    return 2 * std::atan(kSensorHeightMm / (2 * std::max(mm, 0.001f)));
}

float focal_from_fov(float fov) {
    return kSensorHeightMm / (2 * std::tan(std::max(fov, 1e-4f) / 2));
}

void apply_lens(Shot& shot) {
    shot.camera.fov = fov_from_focal(std::clamp(shot.lens.focal_mm, kMinFocalMm, kMaxFocalMm));
}

void sample_shot(Shot& shot, std::uint32_t index, std::uint32_t count, float width, float height) {
    if (count < 2 || width <= 0 || height <= 0) {
        return;
    }
    Lens& lens = shot.lens;
    Camera& camera = shot.camera;
    lens.shutter = 0;
    const auto part = [index](double step) { // spread evenly over -0.5..0.5 for any count
        const double x = 0.5 + step * static_cast<double>(index + 1);
        return static_cast<float>(x - std::floor(x) - 0.5);
    };
    camera.shift = {2 * part(0.7548776662466927) / width, 2 * part(0.5698402909980532) / height};
    if (!lens.blur || camera.orthographic || lens.tilt_shift > 0) {
        return;
    }
    const float f = std::clamp(lens.focal_mm, kMinFocalMm, kMaxFocalMm) * 0.001f * kShotUnitsPerMetre;
    const float stop = std::clamp(lens.f_stop, kMinStop, kMaxStop);
    const float focus = std::max(lens.focus, 2 * f);
    // The spiral of lens_gather.frag, in an order that does not grow with time.
    const std::uint32_t point = static_cast<std::uint32_t>((std::uint64_t{index} * 19 + 7) % count);
    const float r0 = std::sqrt((static_cast<float>(point) + 0.5f) / static_cast<float>(count));
    const float angle = static_cast<float>(point) * 2.39996323f;
    float r = r0;
    if (lens.blades >= 5) {
        const float side = 6.28318531f / static_cast<float>(std::min<int>(lens.blades, 9));
        const float in_side = angle - lens.blade_turn - side * std::floor((angle - lens.blade_turn) / side);
        r *= std::cos(side * 0.5f) / std::cos(in_side - side * 0.5f);
    }
    r *= f / (2 * stop) * focus / (focus - f);
    const float x = -r * std::cos(angle) / std::clamp(lens.squeeze, 1.0f, 3.0f), y = r * std::sin(angle);
    camera.pivot = camera.pivot + camera.right() * x + camera.up() * y;
    const float scale = 1 / std::tan(camera.lens_fov() / 2);
    camera.shift.x += scale * height / width * x / focus;
    camera.shift.y += scale * y / focus;
    lens.f_stop = stop * std::sqrt(static_cast<float>(count)) / 1.3f;
    lens.blur = lens.f_stop <= kMaxStop;
}

LensFrame lens_frame(const Shot& shot, float aspect, std::uint32_t height, const Mat4* previous, float dt) {
    LensFrame out;
    if (height == 0) {
        return out;
    }
    const Lens& lens = shot.lens;
    const float pixels = static_cast<float>(height);
    out.tilt_shift = std::clamp(lens.tilt_shift, 0.0f, 1.0f);
    out.tilt_centre = std::clamp(lens.tilt_centre, 0.0f, 1.0f);
    out.tilt_width = std::clamp(lens.tilt_width, 0.0f, 1.0f);
    out.blades = lens.blades >= 5 ? static_cast<float>(std::min<int>(lens.blades, 9)) : 0.0f;
    out.blade_turn = lens.blade_turn;
    out.squeeze = std::clamp(lens.squeeze, 1.0f, 3.0f);
    out.cat_eye = std::clamp(lens.cat_eye, 0.0f, 1.0f);
    out.aberration = std::clamp(lens.aberration, 0.0f, 1.0f);
    out.distortion = std::clamp(lens.distortion, -1.0f, 1.0f);
    out.flare = std::clamp(lens.flare, 0.0f, 1.0f);
    out.peaking = lens.peaking;
    out.focus = std::max(lens.focus, 1.0f);

    const bool depth = lens.blur && !shot.camera.orthographic && out.tilt_shift <= 0;
    if (depth) {
        // Thin lens: the circle's diameter on the sensor is f f / (N (S - f)) * |D - S| / D.
        const float f = std::clamp(lens.focal_mm, kMinFocalMm, kMaxFocalMm) * 0.001f * kShotUnitsPerMetre;
        const float stop = std::clamp(lens.f_stop, kMinStop, kMaxStop);
        const float sensor = kSensorHeightMm * 0.001f * kShotUnitsPerMetre;
        out.focus = std::max(lens.focus, 2 * f);
        out.blur_scale = f * f * out.focus / (stop * (out.focus - f)) * 0.5f / sensor * pixels;
    }

    if (previous != nullptr && lens.shutter > 0 && dt > 0) {
        const Mat4 current = shot.camera.projection(aspect) * shot.camera.view();
        Matrix inverse;
        if (!(current == *previous) && invert(current, inverse)) {
            for (std::size_t i = 0; i < 4; ++i) {
                for (std::size_t j = 0; j < 4; ++j) {
                    double sum = 0;
                    for (std::size_t k = 0; k < 4; ++k) {
                        sum += static_cast<double>(previous->m[i][k]) * inverse[k][j];
                    }
                    out.reproject.m[i][j] = static_cast<float>(sum);
                }
            }
            out.motion = std::min(lens.shutter / dt, kMaxMotion);
        }
    }

    out.enabled = depth || out.tilt_shift > 0 || out.motion > 0 || out.aberration > 0 || out.distortion != 0 ||
                  out.flare > 0 || out.peaking;
    out.max_blur = out.enabled ? kMaxBlurShare * pixels : 0.0f;
    return out;
}

} // namespace oe::render

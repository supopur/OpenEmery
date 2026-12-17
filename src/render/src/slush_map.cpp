#include "oe/render/slush_map.hpp"

#include <algorithm>
#include <cmath>

namespace oe::render {

void SlushMap::init(float origin_x, float origin_y, float width_units, float height_units,
                    const SlushParams& params) {
    params_ = params;
    origin_x_ = origin_x;
    origin_y_ = origin_y;
    width_ = height_ = 0;
    values_.clear();
    bytes_.clear();
    changed_ = any_ = dirty_ = false;
    if (!(width_units > 0.0f) || !(height_units > 0.0f) || !(params.cell_units > 0.0f) ||
        !std::isfinite(width_units) || !std::isfinite(height_units)) {
        return;
    }
    cell_ = params.cell_units;
    const float longest = std::max(width_units, height_units);
    cell_ = std::max(cell_, longest / static_cast<float>(std::max(params.max_side, 1u))); // fits max_side
    // A hair of slack, so that a rectangle of exactly n texels is not made n + 1 by rounding.
    width_ = std::max(1u, static_cast<std::uint32_t>(std::ceil(width_units / cell_ - 0.001f)));
    height_ = std::max(1u, static_cast<std::uint32_t>(std::ceil(height_units / cell_ - 0.001f)));
    values_.assign(std::size_t{width_} * height_, 0.0f);
    bytes_.assign(values_.size(), 0);
}

void SlushMap::clear() {
    std::fill(values_.begin(), values_.end(), 0.0f);
    if (any_) {
        std::fill(bytes_.begin(), bytes_.end(), std::uint8_t{0});
        changed_ = true;
    }
    any_ = dirty_ = false;
}

float SlushMap::at(float x, float y) const {
    if (width_ == 0) {
        return 0.0f;
    }
    const float fx = (x - origin_x_) / cell_, fy = (y - origin_y_) / cell_;
    if (fx < 0.0f || fy < 0.0f || fx >= static_cast<float>(width_) || fy >= static_cast<float>(height_)) {
        return 0.0f;
    }
    return values_[std::size_t{static_cast<std::uint32_t>(fy)} * width_ + static_cast<std::uint32_t>(fx)];
}

void SlushMap::drive(float x, float y, float speed, float dt) {
    speed = std::abs(speed);
    if (width_ == 0 || speed < params_.least_speed || !(dt > 0.0f)) {
        return;
    }
    const float rate = std::min(speed / params_.full_speed, 1.0f) / std::max(params_.fill_seconds, 0.01f);
    const float add = rate * dt;
    // The texels within `reach` of the vehicle, the centre most.
    const float r = std::max(params_.reach, 0.5f * cell_);
    const auto cx0 = static_cast<std::int32_t>(std::floor((x - r - origin_x_) / cell_));
    const auto cx1 = static_cast<std::int32_t>(std::floor((x + r - origin_x_) / cell_));
    const auto cy0 = static_cast<std::int32_t>(std::floor((y - r - origin_y_) / cell_));
    const auto cy1 = static_cast<std::int32_t>(std::floor((y + r - origin_y_) / cell_));
    for (std::int32_t cy = std::max(cy0, 0); cy <= std::min(cy1, static_cast<std::int32_t>(height_) - 1); ++cy) {
        for (std::int32_t cx = std::max(cx0, 0); cx <= std::min(cx1, static_cast<std::int32_t>(width_) - 1); ++cx) {
            // How far the vehicle is from the nearest point of the texel: 0 inside it.
            const float dx = std::max(std::abs(origin_x_ + (static_cast<float>(cx) + 0.5f) * cell_ - x) - 0.5f * cell_, 0.0f);
            const float dy = std::max(std::abs(origin_y_ + (static_cast<float>(cy) + 0.5f) * cell_ - y) - 0.5f * cell_, 0.0f);
            const float w = 1.0f - std::sqrt(dx * dx + dy * dy) / r;
            if (w > 0.0f) {
                float& v = values_[std::size_t{static_cast<std::uint32_t>(cy)} * width_ + static_cast<std::uint32_t>(cx)];
                v = std::min(1.0f, v + add * w);
                dirty_ = true;
            }
        }
    }
}

void SlushMap::fade(float dt) {
    if (width_ == 0 || !(dt > 0.0f)) {
        return;
    }
    const float step = dt / std::max(params_.fade_seconds, 1.0f);
    if (any_ || dirty_) {
        for (float& v : values_) {
            if (v > 0.0f) {
                v = std::max(0.0f, v - step);
            }
        }
        dirty_ = true;
    }
    // The bytes follow about twice a second: a texture upload is cheap but not free.
    quantise_clock_ += dt;
    if (dirty_ && quantise_clock_ >= 0.5f) {
        quantise_clock_ = 0;
        quantise();
    }
}

void SlushMap::quantise() {
    bool any = false, changed = false;
    for (std::size_t i = 0; i < values_.size(); ++i) {
        const auto b = static_cast<std::uint8_t>(std::lround(std::clamp(values_[i], 0.0f, 1.0f) * 255.0f));
        changed |= b != bytes_[i];
        bytes_[i] = b;
        any |= b != 0;
    }
    changed_ |= changed;
    any_ = any;
    dirty_ = false;
}

} // namespace oe::render

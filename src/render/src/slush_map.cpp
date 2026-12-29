#include "oe/render/slush_map.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace oe::render {

bool SlushMap::matches(float x, float y, float width, float height) const {
    return width_ && x == x_ && y == y_ && width == span_x_ && height == span_y_;
}

void SlushMap::init(float x, float y, float width, float height) {
    *this = {};
    if (!(width >= 1 && height >= 1 && std::isfinite(width) && std::isfinite(height))) return;
    static std::atomic_uint64_t next{1};
    generation_ = next.fetch_add(1, std::memory_order_relaxed);
    x_ = x;
    y_ = y;
    span_x_ = width;
    span_y_ = height;
    // Aim for 6 world units per pixel, at most 16 MiB on the GPU.
    auto extent = [](float span) {
        return side * static_cast<unsigned>(std::min(64.0f, std::ceil(span / (6 * side))));
    };
    width_ = extent(width);
    height_ = extent(height);
    dx_ = width / static_cast<float>(width_);
    dy_ = height / static_cast<float>(height_);
    tiles_.resize(width_ / side * (height_ / side));
    active_.reserve(tiles_.size());
}

std::uint8_t SlushMap::at(float x, float y) const {
    x -= x_;
    y -= y_;
    if (!(x >= 0 && y >= 0 && x < span_x_ && y < span_y_)) return 0;
    const auto i = std::min(width_ - 1, static_cast<unsigned>(x / dx_));
    const auto j = std::min(height_ - 1, static_cast<unsigned>(y / dy_));
    const auto& tile = tiles_[j / side * (width_ / side) + i / side];
    return tile.pixels ? (*tile.pixels)[j % side * side + i % side] : 0;
}

void SlushMap::track(float ax, float ay, float bx, float by, float radius) {
    const float vx = bx - ax, vy = by - ay;
    const float length2 = vx * vx + vy * vy;
    if (!width_ || !(length2 > 0 && length2 < 300 * 300 && radius > 0)) return;
    ax -= x_;
    ay -= y_;
    bx -= x_;
    by -= y_;
    const float pixel = std::max(dx_, dy_);
    const float r = std::max(0.65f * pixel, std::clamp(radius * 0.39f, 6.0f, 14.0f));
    const float reach = r + pixel * 0.5f;
    if (!(bx >= -reach && by >= -reach && bx <= span_x_ + reach && by <= span_y_ + reach)) return;
    auto bound = [](float p, float step, unsigned extent) {
        return static_cast<unsigned>(std::clamp(p / step, 0.0f, static_cast<float>(extent - 1)));
    };
    const unsigned left = bound(std::min(ax, bx) - reach, dx_, width_);
    const unsigned right = bound(std::max(ax, bx) + reach, dx_, width_);
    const unsigned top = bound(std::min(ay, by) - reach, dy_, height_);
    const unsigned bottom = bound(std::max(ay, by) + reach, dy_, height_);
    const float inv = 1 / length2;
    for (unsigned j = top; j <= bottom; ++j) {
        const float y = (static_cast<float>(j) + 0.5f) * dy_ - ay;
        for (unsigned i = left; i <= right; ++i) {
            const float x = (static_cast<float>(i) + 0.5f) * dx_ - ax;
            const float t = std::clamp((x * vx + y * vy) * inv, 0.0f, 1.0f);
            const float u = x - t * vx, v = y - t * vy;
            const float d2 = u * u + v * v;
            if (!(d2 < reach * reach)) continue;
            const auto value = static_cast<std::uint8_t>(255 * std::min(1.0f, (reach - std::sqrt(d2)) / pixel));
            if (!value) continue;
            const unsigned index = j / side * (width_ / side) + i / side;
            auto& tile = tiles_[index];
            if (!tile.pixels) {
                tile.pixels = std::make_unique<Pixels>();
                active_.push_back(index);
            }
            auto& old = (*tile.pixels)[j % side * side + i % side];
            if (value > old) {
                old = value;
                tile.revision = ++revision_;
            }
        }
    }
}

void SlushMap::fade(float seconds) {
    if (!any() || !(seconds > 0)) return;
    // Spread the uploads over 32 groups. Each group loses four levels every
    // 240 * 4 / 255 seconds. A long pause still visits each live tile at most once.
    constexpr unsigned groups = 32;
    constexpr float step = 240.0f * 4 / (255 * groups);
    elapsed_ += std::min(seconds, 245.0f);
    if (elapsed_ < step) return;
    const auto steps = static_cast<unsigned>(elapsed_ / step);
    elapsed_ -= static_cast<float>(steps) * step;
    std::erase_if(active_, [&](unsigned index) {
        const unsigned group = (index * 13 + index / (width_ / side) * 7) % groups;
        const unsigned offset = (group + groups - phase_) % groups;
        if (offset >= steps) return false;
        const int loss = 4 * static_cast<int>(1 + (steps - offset - 1) / groups);
        auto& tile = tiles_[index];
        int peak = 0;
        for (auto& p : *tile.pixels) {
            p = static_cast<std::uint8_t>(std::max(0, p - loss));
            peak |= p;
        }
        tile.revision = ++revision_;
        if (!peak) tile.pixels.reset();
        return !peak;
    });
    phase_ = (phase_ + steps) % groups;
    if (!any()) elapsed_ = 0;
}

} // namespace oe::render

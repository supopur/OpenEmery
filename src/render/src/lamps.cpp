#include "oe/render/lamps.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace oe::render {
namespace {
constexpr std::uint32_t kHeightsPerFrame = 4, kChunksPerFrame = 8;
constexpr double kFadeSeconds = 1.5;
} // namespace

void LampMap::reset(const Aabb& bounds) {
    const std::uint32_t generation = frame_.generation + 1;
    frame_ = {};
    frame_.generation = generation;
    lamps_.clear();
    across_ = down_ = next_height_ = next_light_ = 0;
    ready_ = false;
    const float dx = bounds.max.x - bounds.min.x, dy = bounds.max.y - bounds.min.y;
    if (!(dx > 0 && dy > 0)) {
        return;
    }
    frame_.texel = std::max(kLampTexel, std::max(dx, dy) / static_cast<float>(kLampMaxSize));
    frame_.width = std::min(kLampMaxSize, static_cast<std::uint32_t>(std::ceil(dx / frame_.texel)));
    frame_.height = std::min(kLampMaxSize, static_cast<std::uint32_t>(std::ceil(dy / frame_.texel)));
    frame_.origin[0] = bounds.min.x;
    frame_.origin[1] = bounds.min.y;
    frame_.bottom = bounds.min.z - 1;
    frame_.top = std::max(bounds.max.z, bounds.min.z) + 1;
    across_ = (frame_.width + kLampChunk - 1) / kLampChunk;
    down_ = (frame_.height + kLampChunk - 1) / kLampChunk;
}

void LampMap::set_lamps(std::vector<LampGpu> lamps) {
    if (lamps.size() == lamps_.size() &&
        (lamps.empty() || std::memcmp(lamps.data(), lamps_.data(), lamps.size() * sizeof(LampGpu)) == 0)) {
        return;
    }
    lamps_ = std::move(lamps);
    next_light_ = 0;
}

void LampMap::invalidate() {
    ++frame_.generation; // the renderer starts over with cleared textures
    next_height_ = next_light_ = 0;
    frame_.strength = 0;
    ready_ = false;
}

bool LampMap::baked() const {
    return next_height_ >= chunks() && next_light_ >= chunks();
}

void LampMap::height_render(InstanceSet& instances, std::uint32_t chunk) {
    const std::uint32_t cx = chunk % across_, cy = chunk / across_;
    const std::uint32_t side = kLampChunk * kLampHeightScale;
    if (frame_.renders.size() <= frame_.render_count) {
        frame_.renders.emplace_back();
    }
    ShadowRender& r = frame_.renders[frame_.render_count++];
    r.x = cx * side;
    r.y = cy * side;
    r.width = std::min(side, frame_.width * kLampHeightScale - r.x);
    r.height = std::min(side, frame_.height * kLampHeightScale - r.y);
    // Straight down: x to the right, rows with y, the highest nearest.
    const float unit = frame_.texel / static_cast<float>(kLampHeightScale);
    const float x0 = frame_.origin[0] + static_cast<float>(r.x) * unit;
    const float y0 = frame_.origin[1] + static_cast<float>(r.y) * unit;
    const float a = 2 / (static_cast<float>(r.width) * unit), b = -2 / (static_cast<float>(r.height) * unit);
    const float depth = 1 / (frame_.top - frame_.bottom);
    Mat4 m;
    m.m[0] = {a, 0, 0, -a * x0 - 1};
    m.m[1] = {0, b, 0, -b * y0 + 1};
    m.m[2] = {0, 0, -depth, frame_.top * depth};
    m.m[3] = {0, 0, 0, 1};
    r.view_projection = m;
    CullFilter filter;
    filter.dynamics = false;
    instances.cull(frustum_from(m), r.list, filter);
}

void LampMap::light_chunk(std::uint32_t chunk) {
    const std::uint32_t cx = chunk % across_, cy = chunk / across_;
    LampChunk c;
    c.x = cx * kLampChunk;
    c.y = cy * kLampChunk;
    c.width = std::min(kLampChunk, frame_.width - c.x);
    c.height = std::min(kLampChunk, frame_.height - c.y);
    c.first = static_cast<std::uint32_t>(frame_.lamps.size());
    const float x0 = frame_.origin[0] + static_cast<float>(c.x) * frame_.texel;
    const float y0 = frame_.origin[1] + static_cast<float>(c.y) * frame_.texel;
    const float x1 = x0 + static_cast<float>(c.width) * frame_.texel;
    const float y1 = y0 + static_cast<float>(c.height) * frame_.texel;
    for (const LampGpu& l : lamps_) {
        const float dx = l.position[0] - std::clamp(l.position[0], x0, x1);
        const float dy = l.position[1] - std::clamp(l.position[1], y0, y1);
        if (dx * dx + dy * dy < l.range * l.range) {
            frame_.lamps.push_back(l);
        }
    }
    c.count = static_cast<std::uint32_t>(frame_.lamps.size()) - c.first;
    frame_.chunks.push_back(c);
}

const LampFrame* LampMap::prepare(InstanceSet& instances, bool night, double dt, bool all) {
    if (chunks() == 0) {
        return nullptr;
    }
    frame_.render_count = 0;
    frame_.chunks.clear();
    frame_.lamps.clear();
    if (next_height_ < chunks()) {
        const std::uint32_t end = all ? chunks() : std::min(chunks(), next_height_ + kHeightsPerFrame);
        while (next_height_ < end) {
            height_render(instances, next_height_++);
        }
    }
    if (next_height_ >= chunks() && next_light_ < chunks()) {
        const std::uint32_t end = all ? chunks() : std::min(chunks(), next_light_ + kChunksPerFrame);
        while (next_light_ < end) {
            light_chunk(next_light_++);
        }
    }
    // At dusk the lamps come up over a moment, once their light is worked out.
    ready_ = ready_ || baked();
    const float step = static_cast<float>(dt / kFadeSeconds);
    const float goal = night && ready_ ? 1.0f : 0.0f;
    frame_.strength = all ? goal : std::clamp(goal, frame_.strength - step, frame_.strength + step);
    return &frame_;
}

} // namespace oe::render

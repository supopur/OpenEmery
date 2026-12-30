#include "crane_view.hpp"

#include "oe/render/math.hpp"

#include <algorithm>

namespace oe::viewer {

using render::operator*;

void CraneCables::draw(Scene& scene, GpuAssets& gpu, std::uint32_t crane, const Mat4& world,
                       const sim::CranePose& pose) {
    constexpr float kThick = 5;
    const Vec3 top = pose.tip(), hook = pose.hook();
    const float length = std::max(top.z - hook.z, 1.0f);
    Mat3 size;
    size.m[0][0] = size.m[1][1] = kThick;
    size.m[2][2] = length;
    const Mat4 at = world * render::affine(size, {top.x, top.y, top.z - length * 0.5f});
    const auto [it, fresh] = cables_.try_emplace(crane);
    if (fresh) {
        if (spare_.empty()) {
            const GpuModel box = gpu.cable();
            it->second.id = scene.instances.add(box.mesh, at, box.bounds, 0, render::Mobility::Dynamic);
        } else {
            it->second.id = spare_.back();
            spare_.pop_back();
        }
        scene.instances.set_visible(it->second.id, true);
    }
    it->second.seen = true;
    scene.instances.set_transform(it->second.id, at);
}

void CraneCables::end_frame(Scene& scene) {
    for (auto it = cables_.begin(); it != cables_.end();) {
        if (it->second.seen) {
            it->second.seen = false;
            ++it;
            continue;
        }
        scene.instances.set_visible(it->second.id, false);
        spare_.push_back(it->second.id);
        it = cables_.erase(it);
    }
}

} // namespace oe::viewer

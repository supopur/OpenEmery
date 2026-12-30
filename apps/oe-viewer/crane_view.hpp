#pragma once
// The cables between a crane's boom and its hook (sim::CranePose): thin dark boxes, kept for reuse.

#include "scene.hpp"

#include "oe/sim/crane.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class CraneCables {
public:
    void draw(Scene& scene, GpuAssets& gpu, std::uint32_t crane, const Mat4& world, const sim::CranePose& pose);
    // Hides those of cranes not drawn since the last call.
    void end_frame(Scene& scene);

private:
    struct Cable {
        render::InstanceSet::Id id = 0;
        bool seen = false;
    };
    std::unordered_map<std::uint32_t, Cable> cables_;
    std::vector<render::InstanceSet::Id> spare_;
};

} // namespace oe::viewer

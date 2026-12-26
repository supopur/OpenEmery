#pragma once

#include "oe/model/collision.hpp"

#include <string>
#include <vector>

namespace oe::model {

// Clip lengths in seconds, after playback speed. Defaults for scenes without an asset reader.
struct JumpPadProfile {
    double put_down = 1.099;
    double inflate = 1.333;
    double pack = 2.834;
    double lift = 0.700;
    float person_height = 110;
    float pad_height = 137;
    float pad_radius = 0;
    Vec3 centre{};
    std::string packed_model;
    std::vector<CollisionShape> shapes;
};

} // namespace oe::model

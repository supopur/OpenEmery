#pragma once
#include "oe/model/unit.hpp"
#include "oe/sim/ids.hpp"
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace oe::sim {
struct JointPose {
    std::string channel;
    float phase = 0;
    bool operator==(const JointPose&) const = default;
};
struct AerialPose {
    float yaw = 0, elevation = 0, extension = 0, jib = 0;
    bool operator==(const AerialPose&) const = default;
};
struct AerialGeometry {
    Vec3 shoulder, elbow, wrist, basket, nozzle;
};
struct AerialState {
    model::AerialRig rig;
    AerialPose pose{}, manual{};
    std::vector<AerialPose> route;
    Vec3 basket{}, nozzle{};
    float supports = 0, lift = 0, raised = 0;
    std::array<float, 4> drops{};
    bool slow = false, deploying = false, stowing = false;
    ObjectId fire{}, attendant{};
    PlayerId player{};
    Vec3 inlet{};
    std::string status = "parked";
    bool active() const { return deploying || stowing || supports > 0; }
    bool ready() const { return attendant && supports == 1 && !stowing; }
    std::vector<JointPose> joints() const;
};
AerialGeometry aerial_geometry(const model::AerialRig& r, AerialPose p);
std::optional<AerialPose> aerial_solve(const model::AerialRig& r, AerialPose from, Vec3 point);
} // namespace oe::sim

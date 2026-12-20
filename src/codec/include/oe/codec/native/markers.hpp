#pragma once

#include "oe/core/math.hpp"
#include "oe/core/result.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

// World space for maps, local space for any prototype. No model or collision footprint.
struct PositionMarker {
    std::string name;
    Vec3 position{};
    float yaw = 0; // degrees, counterclockwise from +X
    float roll = 0, tilt = 0;
    Vec3 scale{1, 1, 1}; // marker display axes, independent of the owning object's scale
    std::string door;
    std::map<std::string, int, std::less<>> equipment;
    bool hidden = false, locked = false; // editor flags only
    bool operator==(const PositionMarker&) const = default;
};

using Markers = std::vector<PositionMarker>;
std::string marker_path(std::string asset);
Result<Markers> read_markers(std::string_view text);
std::string write_markers(const Markers& markers);

} // namespace oe::codec::native

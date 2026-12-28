#pragma once
// Small road networks for the tests.
#include "oe/roads/edit.hpp"

#include <doctest/doctest.h>

#include <string>

namespace oe::roads::test {

inline RoadStyle style(const std::string& preset = "") {
    for (const auto& group : presets()) {
        for (const auto& p : group.presets) {
            if (preset.empty() || p.id == preset) return RoadStyle::of(p, 1);
        }
    }
    FAIL("no preset " << preset);
    return {};
}

// As the draw tool does it: snapped to what is there.
inline Drawn stroke(RoadNetwork& roads, Vec2 a, Vec2 b, const RoadStyle& with = style(), float lift = 0) {
    SnapOptions options;
    options.angle = options.guides = false;
    Draw d;
    d.from = snap(roads, a, options);
    d.to = snap(roads, b, options);
    d.curve = straight(d.from.point, d.to.point);
    d.lift_from = d.lift_to = lift;
    d.style = with;
    auto drawn = draw(roads, d);
    REQUIRE_MESSAGE(drawn.ok(), (drawn ? std::string{} : drawn.error().message));
    return *drawn;
}

inline float flat(float, float) { return 0; }

// Two streets that cross at the origin.
inline RoadNetwork cross(const RoadStyle& with = style(), float reach = 4000) {
    RoadNetwork roads;
    stroke(roads, {-reach, 0}, {reach, 0}, with);
    stroke(roads, {0, -reach}, {0, reach}, with);
    return roads;
}
inline std::uint32_t middle_node(const RoadNetwork& roads) {
    const auto id = node_near(roads, {0, 0}, 100);
    REQUIRE(id != 0);
    return id;
}

} // namespace oe::roads::test

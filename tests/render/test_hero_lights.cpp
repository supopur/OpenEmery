// Hero lights (render/hero_lights): which lights get a shadow tile, and where a point lands in it.

#include "oe/render/hero_lights.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

using namespace oe;
using namespace oe::render;

namespace {
LampGpu lamp(float x, float range = 1000) {
    LampGpu l;
    l.position[0] = x;
    l.position[2] = 300;
    l.range = range;
    return l;
}

bool chosen(const HeroFrame& f, float x) {
    return std::any_of(f.lights.begin(), f.lights.begin() + f.count,
                       [&](const HeroLightGpu& l) { return l.position[0] == x; });
}

// Atlas coordinates and depth of a world point.
Vec3 project(const HeroLightGpu& l, Vec3 p) {
    float r[4];
    for (int i = 0; i < 4; ++i) {
        r[i] = l.matrix[i][0] * p.x + l.matrix[i][1] * p.y + l.matrix[i][2] * p.z + l.matrix[i][3];
    }
    return {r[0] / r[3], r[1] / r[3], r[2] / r[3]};
}
} // namespace

TEST_CASE("hero lights: the searchlight, then the nearest lamps, faded and held") {
    InstanceSet instances;
    HeroLights heroes;
    const std::vector<LampGpu> lamps{lamp(100), lamp(200), lamp(300), lamp(400), lamp(500),
                                     lamp(50, 200), lamp(9000)};
    const Searchlight search{7, {1000, 0, 2000}, {1000, 0, 0}};

    // Without a searchlight the four nearest strong lamps; by day none.
    const HeroFrame& f = heroes.prepare(instances, {}, lamps, 1, {0, 0, 0}, 0.1);
    CHECK(f.count == 4);
    CHECK(chosen(f, 100));
    CHECK(chosen(f, 400));
    CHECK_FALSE(chosen(f, 500));
    CHECK_FALSE(chosen(f, 50)); // too weak
    CHECK(f.lights[0].direction[3] == doctest::Approx(0.25f)); // fading in
    CHECK(HeroLights{}.prepare(instances, {}, lamps, 0, {0, 0, 0}, 0.1).count == 0);
    heroes.prepare(instances, {}, lamps, 1, {0, 0, 0}, 1);

    // A lamp that is only a little nearer does not take a held one's place.
    heroes.prepare(instances, {}, lamps, 1, {460, 0, 0}, 1);
    CHECK(chosen(heroes.frame(), 500));
    CHECK_FALSE(chosen(heroes.frame(), 100));

    // The searchlight comes first; the farthest lamp fades out for it.
    heroes.prepare(instances, {&search, 1}, lamps, 1, {460, 0, 0}, 0.1);
    heroes.prepare(instances, {&search, 1}, lamps, 1, {460, 0, 0}, 1);
    heroes.prepare(instances, {&search, 1}, lamps, 1, {460, 0, 0}, 1);
    CHECK(heroes.frame().count == 4);
    CHECK(chosen(heroes.frame(), 1000));
    CHECK_FALSE(chosen(heroes.frame(), 200));
}

TEST_CASE("hero lights: a point on the light's axis lands in the middle of its tile") {
    InstanceSet instances;
    HeroLights heroes;
    const Searchlight search{1, {0, 0, 2000}, {600, 800, 0}};
    const std::vector<LampGpu> lamps{lamp(100)};
    const HeroFrame& f = heroes.prepare(instances, {&search, 1}, lamps, 1, {0, 0, 0}, 1, true);
    REQUIRE(f.count == 2);
    const HeroLightGpu& spot = f.lights[0];
    CHECK(spot.color[3] > 0.9f);
    const Vec3 a = project(spot, {600, 800, 0});
    CHECK(a.x == doctest::Approx(0.25).epsilon(0.001));
    CHECK(a.y == doctest::Approx(0.25).epsilon(0.001));
    CHECK(a.z > 0);
    CHECK(a.z < 1);
    // Nearer to the light: a smaller depth.
    CHECK(project(spot, {300, 400, 1000}).z < a.z);
    // The lamp's tile is the second: below it lands in the middle.
    const HeroLightGpu& l = f.lights[1];
    CHECK(l.color[3] == -2);
    const Vec3 b = project(l, {100, 0, 0});
    CHECK(b.x == doctest::Approx(0.75).epsilon(0.001));
    CHECK(b.y == doctest::Approx(0.25).epsilon(0.001));
    CHECK(f.renders[1].x == kHeroTile);
    CHECK(f.renders[1].y == 0);
}

TEST_CASE("hero lights: with shadows off the searchlight still shines, no lamp is chosen") {
    InstanceSet instances;
    HeroLights heroes;
    const Searchlight search{1, {0, 0, 2000}, {600, 800, 0}};
    const std::vector<LampGpu> lamps{lamp(100)};
    const HeroFrame& f = heroes.prepare(instances, {&search, 1}, lamps, 1, {0, 0, 0}, 1, true, false);
    REQUIRE(f.count == 1);
    CHECK(f.lights[0].color[3] > 0.9f);
    CHECK(f.renders[0].list.instances.empty());
}

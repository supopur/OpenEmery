// The lamp map (render/lamps): chunks of heights first, then of light, and which lamps a chunk gets.

#include "oe/render/lamps.hpp"

#include "oe/render/math.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::render;

TEST_CASE("lamp map: heights, then light, a few chunks a frame") {
    InstanceSet instances;
    instances.add(0, Mat4{}, {{0, 0, 0}, {100, 100, 100}});
    LampMap map;
    CHECK(map.prepare(instances, true, 1) == nullptr);
    // 6 x 3 chunks of 32 texels of 64 units.
    map.reset({{0, 0, 0}, {12000, 6000, 500}});
    REQUIRE(map.chunks() == 6 * 3);
    LampGpu lamp;
    lamp.position[0] = 100;
    lamp.position[1] = 100;
    lamp.position[2] = 200;
    lamp.range = 500;
    map.set_lamps({lamp});

    int frames = 0, height_renders = 0, chunks = 0, lit_chunks = 0;
    while (!map.baked()) {
        const LampFrame* f = map.prepare(instances, true, 0.1);
        REQUIRE(f);
        if (f->render_count > 0 && chunks == 0) {
            CHECK(f->strength == 0); // nothing shows before it is worked out
        }
        height_renders += static_cast<int>(f->render_count);
        for (const LampChunk& c : f->chunks) {
            CHECK(height_renders == 18); // all heights before any light
            ++chunks;
            lit_chunks += c.count > 0 ? 1 : 0;
            CHECK(c.first + c.count <= f->lamps.size());
        }
        REQUIRE(++frames < 100);
    }
    CHECK(height_renders == 18);
    CHECK(chunks == 18);
    CHECK(lit_chunks == 1);

    const LampFrame* f = map.prepare(instances, true, 10);
    CHECK(f->strength == 1);
    CHECK(f->chunks.empty());
    CHECK(map.prepare(instances, false, 10)->strength == 0);

    // New lamps: the light again, not the heights.
    map.prepare(instances, true, 10);
    map.set_lamps({lamp, lamp});
    CHECK_FALSE(map.baked());
    f = map.prepare(instances, true, 0.1);
    CHECK(f->strength == 1); // what was there stays shown while it is baked again
    map.set_lamps({lamp});
    f = map.prepare(instances, true, 0.1, true);
    CHECK(f->render_count == 0);
    CHECK(f->chunks.size() == 18);
    CHECK(f->strength == 1);
    CHECK(map.baked());
    map.set_lamps({lamp}); // the same lamps: nothing to do
    CHECK(map.baked());
}

TEST_CASE("lamp map: a height rectangle looks straight down") {
    InstanceSet instances;
    LampMap map;
    map.reset({{1000, 2000, 0}, {1000 + 4096, 2000 + 4096, 1000}});
    const LampFrame* f = map.prepare(instances, true, 0.1, true);
    REQUIRE(f->render_count == 4);
    const ShadowRender& r = f->renders[3]; // the second chunk each way
    CHECK(r.x == 64);
    CHECK(r.y == 64);
    const auto clip = [&](Vec3 p) { return transform_point(r.view_projection, p); };
    const Vec3 corner = clip({1000 + 2048, 2000 + 2048, f->top});
    CHECK(corner.x == doctest::Approx(-1));
    CHECK(corner.y == doctest::Approx(1));
    CHECK(corner.z == doctest::Approx(0));
    CHECK(clip({1000 + 4096, 2000 + 4096, f->bottom}).z == doctest::Approx(1));
}

// The target highlight (render/target_highlight.hpp, D-131): its pulse and the instances it draws.
#include "oe/render/camera.hpp"
#include "oe/render/culling.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/math.hpp"
#include "oe/render/target_highlight.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

using namespace oe;
using render::InstanceSet;

TEST_CASE("target highlight: the pulse rises and falls about one and a half times a second") {
    using render::kTargetPulseHz;
    const double period = 1.0 / kTargetPulseHz;
    CHECK(kTargetPulseHz >= 1.0f);
    CHECK(kTargetPulseHz <= 2.0f);
    CHECK(render::target_pulse(0.0) == doctest::Approx(0.0f));
    CHECK(render::target_pulse(period * 0.5) == doctest::Approx(1.0f));
    CHECK(render::target_pulse(period * 0.25) == doctest::Approx(0.5f));
    CHECK(render::target_pulse(period) == doctest::Approx(0.0f).epsilon(1e-4));
    // Periodic, smooth (no step bigger than a 60 fps frame's share) and within 0..1, also after
    // a day of running.
    float previous = render::target_pulse(0.0);
    for (int frame = 1; frame <= 600; ++frame) {
        const double t = frame / 60.0;
        const float p = render::target_pulse(t);
        CHECK(p >= 0.0f);
        CHECK(p <= 1.0f);
        CHECK(std::abs(p - previous) < 0.1f);
        CHECK(render::target_pulse(t + 86400.0 * period) == doctest::Approx(p).epsilon(1e-3));
        previous = p;
    }
    // A clock that is no number, or no rate: steady at full.
    CHECK(render::target_pulse(std::numeric_limits<double>::quiet_NaN()) == 1.0f);
    CHECK(render::target_pulse(1.0, 0.0f) == 1.0f);
}

TEST_CASE("target highlight: the strength swings between its dim and bright point, scaled") {
    const double period = 1.0 / render::kTargetPulseHz;
    CHECK(render::target_strength(0.0) == doctest::Approx(render::kTargetMinStrength));
    CHECK(render::target_strength(period * 0.5) == doctest::Approx(render::kTargetMaxStrength));
    CHECK(render::kTargetMinStrength > 0.0f); // never gone: the targets stay marked between pulses
    CHECK(render::target_strength(period * 0.5, 0.5f) == doctest::Approx(render::kTargetMaxStrength * 0.5f));
    CHECK(render::target_strength(period * 0.5, 0.0f) == 0.0f);
    CHECK(render::target_strength(period * 0.5, 100.0f) == 1.0f);
    CHECK(render::target_strength(period * 0.5, -1.0f) == 0.0f);
}

TEST_CASE("target highlight: the frame holds the targets' visible instances, grouped by mesh") {
    InstanceSet set;
    const Aabb unit{{-1, -1, -1}, {1, 1, 1}};
    const InstanceSet::Id a = set.add(7, render::translation({0, 0, 0}), unit);
    const InstanceSet::Id b = set.add(3, render::translation({0, 10, 0}), unit, 40, render::Mobility::Dynamic);
    const InstanceSet::Id behind = set.add(7, render::translation({0, -500, 0}), unit);
    const InstanceSet::Id c = set.add(7, render::translation({1, 5, 0}), unit);
    const InstanceSet::Id hidden = set.add(3, render::translation({2, 5, 0}), unit);
    const InstanceSet::Id other = set.add(9, render::translation({3, 5, 0}), unit); // not a target
    set.set_visible(hidden, false);
    set.set_burn(c, 0.5f);
    (void)other;

    render::Camera cam;
    cam.look_along(0, 0); // towards +Y
    cam.distance = 100;
    const auto view = render::frustum_from(render::operator*(cam.projection(1.0f), cam.view()));

    render::TargetHighlight highlight;
    const InstanceSet::Id parts[] = {c, behind, b, a, hidden, b, 12345}; // a duplicate and an unknown one
    const double bright = 0.5 / render::kTargetPulseHz;
    const render::TargetHighlightFrame* frame = highlight.build(set, parts, view, bright);
    REQUIRE(frame);
    CHECK_FALSE(frame->empty());
    CHECK(frame->strength == doctest::Approx(render::kTargetMaxStrength));
    // Mesh 3 (b), then mesh 7 (a, c): one range each; behind the camera and hidden left out.
    REQUIRE(frame->list.ranges.size() == 2);
    CHECK(frame->list.ranges[0].mesh == 3);
    CHECK(frame->list.ranges[0].count == 1);
    CHECK(frame->list.ranges[1].mesh == 7);
    CHECK(frame->list.ranges[1].count == 2);
    REQUIRE(frame->list.instances.size() == 3);
    // The same GPU data the scene draws (so the depths match): bone base and burn included.
    CHECK(frame->list.instances[0].bone_base == 40);
    CHECK(frame->list.instances[0].rows[1][3] == doctest::Approx(10.0f));
    const auto& last = frame->list.instances[2];
    CHECK(last.rows[0][3] == doctest::Approx(1.0f));
    CHECK(last.burn == doctest::Approx(0.5f));

    // Nothing to draw: no parts, none in view, or no strength.
    CHECK(highlight.build(set, {}, view, bright) == nullptr);
    const InstanceSet::Id unseen[] = {behind, hidden};
    CHECK(highlight.build(set, unseen, view, bright) == nullptr);
    CHECK(highlight.build(set, parts, view, bright, 0.0f) == nullptr);
    // Built again, the frame does not keep what it held.
    const InstanceSet::Id just_a[] = {a};
    frame = highlight.build(set, just_a, view, bright);
    REQUIRE(frame);
    CHECK(frame->list.instances.size() == 1);
}

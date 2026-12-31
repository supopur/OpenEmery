// Speed curves and tracks of Studio's films.
#include "oe/studio/project.hpp"

#include <doctest/doctest.h>

#include <cmath>

using namespace oe::studio;

namespace {

Key key(double time, float value, Ease ease = Ease::Linear) {
    Key k;
    k.time = time;
    k.value = {value, 0, 0, 0};
    k.ease = ease;
    return k;
}

} // namespace

TEST_CASE("studio: a speed curve integrates exactly and inverts") {
    Track speed{"speed", {key(0, 1), key(2, 0), key(4, 0), key(6, 2)}};
    CHECK(speed_integral(speed, 2) == doctest::Approx(1.0));
    CHECK(speed_integral(speed, 4) == doctest::Approx(1.0));
    CHECK(speed_integral(speed, 6) == doctest::Approx(3.0));
    CHECK(speed_integral(speed, 8) == doctest::Approx(7.0));
    const auto frozen = time_of_integral(speed, 1.0);
    REQUIRE(frozen);
    CHECK(*frozen == doctest::Approx(2.0).epsilon(0.001));
    const auto later = time_of_integral(speed, 2.0);
    REQUIRE(later);
    CHECK(speed_integral(speed, *later) == doctest::Approx(2.0));
    CHECK_FALSE(time_of_integral(Track{"speed", {key(0, 0)}}, 1.0));
}

TEST_CASE("studio: an eased speed curve's integral matches its sum") {
    for (const Ease ease : {Ease::In, Ease::Out, Ease::Smooth, Ease::Bezier}) {
        Track speed{"speed", {key(0, 0.25f, ease), key(3, 2)}};
        speed.keys[0].out = {0.8f, 0.1f};
        double sum = 0;
        double previous = 0;
        for (int i = 0; i < 3000; ++i) {
            sum += speed_at(speed, (i + 0.5) * 0.001) * 0.001;
            const double now = speed_integral(speed, (i + 1) * 0.001);
            CHECK(now >= previous);
            previous = now;
        }
        CHECK(previous == doctest::Approx(sum).epsilon(0.001));
    }
}

TEST_CASE("studio: tracks without keys, with one key and with coincident positions") {
    CHECK_FALSE(sample(Track{"roll", {}}, ValueKind::Linear, 1));
    const Track one{"roll", {key(2, 5)}};
    CHECK((*sample(one, ValueKind::Linear, 0))[0] == 5.0f);
    CHECK((*sample(one, ValueKind::Position, 9))[0] == 5.0f);
    const Track same{"position", {key(0, 1), key(1, 1), key(2, 3)}};
    for (int i = 0; i <= 20; ++i) {
        const float x = (*sample(same, ValueKind::Position, i * 0.1))[0];
        CHECK(std::isfinite(x));
        CHECK(x >= 0.999f);
        CHECK(x <= 3.001f);
    }
}

TEST_CASE("studio: a camera path does not overshoot its ends") {
    const Track path{"position", {key(0, 0), key(1, 10), key(2, 100)}};
    for (int i = 0; i <= 200; ++i) {
        const float x = (*sample(path, ValueKind::Position, i * 0.01))[0];
        CHECK(x >= -0.01f);
        CHECK(x <= 100.01f);
    }
    const Track focal{"lens.focal", {key(0, 25), key(2, 100)}};
    CHECK((*sample(focal, ValueKind::Log, 1))[0] == doctest::Approx(50));
}

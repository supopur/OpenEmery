// Dents (oe/model/dents.hpp): what they leave of a door's opening.

#include "oe/model/dents.hpp"

#include <doctest/doctest.h>

#include <vector>

using namespace oe;
using model::Dent;

namespace {

// A car 180 x 83 x 62 with its first door on the right, hinged at x 20.
model::DoorCrush crush(const std::vector<Dent>& dents) {
    return model::door_crush(dents, {20, -40, 30}, 41.5f, 62);
}

// The thresholds a script might call a jammed door (Simulation::door_crush only measures).
bool jammed(const std::vector<Dent>& dents) {
    const model::DoorCrush c = crush(dents);
    return c.push >= 21 || c.shorten >= 8;
}

} // namespace

TEST_CASE("model dents: what jams a door and what does not") {
    CHECK(crush({}).push == 0);
    CHECK(crush({}).shorten == doctest::Approx(0));
    CHECK_FALSE(jammed({{{-10, -41.5f, 25}, {0, 1, 0}, 10}})); // a shallow hit on the door
    CHECK(jammed({{{-10, -41.5f, 25}, {0, 1, 0}, 30}}));       // a deep one
    CHECK_FALSE(jammed({{{-10, 41.5f, 25}, {0, -1, 0}, 30}})); // on the other side
    CHECK_FALSE(jammed({{{-90, 0, 25}, {1, 0, 0}, 30}}));      // in the rear
}

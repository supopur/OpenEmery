// What a left click with Shift, Ctrl / Cmd or no key does to the selection (net/click_selection.hpp).

#include "oe/net/click_selection.hpp"

#include <doctest/doctest.h>

#include <vector>

using namespace oe;
using namespace oe::net;

namespace {

sim::ObjectId id(std::uint32_t v) {
    return sim::ObjectId{v};
}

std::vector<sim::ObjectId> ids(std::initializer_list<std::uint32_t> values) {
    std::vector<sim::ObjectId> out;
    for (const std::uint32_t v : values) {
        out.push_back(id(v));
    }
    return out;
}

// Three fire engines (1 and 2 on screen, 3 off it), two ambulances on screen (4, 5), a
// firefighter (6) and a downed civilian (7, no type).
const std::vector<SelectableUnit> kUnits{
    {id(1), "mod:Prototypes/Vehicles/LF.e4p", true},  {id(2), "mod:Prototypes/Vehicles/lf.e4p", true},
    {id(3), "mod:Prototypes/Vehicles/LF.e4p", false}, {id(4), "mod:Prototypes/Vehicles/RTW.e4p", true},
    {id(5), "mod:Prototypes/Vehicles/RTW.e4p", true}, {id(6), "mod:Prototypes/Persons/FF.e4p", true},
    {id(7), "", true},
};

} // namespace

TEST_CASE("net: click selection: a plain click selects one unit or deselects") {
    CHECK(click_selection({}, id(1), SelectClick::Plain, kUnits) == ids({1}));
    CHECK(click_selection(ids({4, 5}), id(1), SelectClick::Plain, kUnits) == ids({1}));
    CHECK(click_selection(ids({1, 4}), id(4), SelectClick::Plain, kUnits) == ids({1}));
    CHECK(click_selection(ids({1, 4}), sim::kNoObject, SelectClick::Plain, kUnits).empty());
    // What cannot be selected counts as the ground.
    CHECK(click_selection(ids({1}), id(99), SelectClick::Plain, kUnits).empty());
}

TEST_CASE("net: click selection: Ctrl adds or removes one unit and keeps the rest") {
    CHECK(click_selection(ids({1}), id(4), SelectClick::Toggle, kUnits) == ids({1, 4}));
    CHECK(click_selection(ids({1, 4}), id(1), SelectClick::Toggle, kUnits) == ids({4}));
    CHECK(click_selection(ids({1, 4}), sim::kNoObject, SelectClick::Toggle, kUnits) == ids({1, 4}));
    CHECK(click_selection(ids({1}), id(99), SelectClick::Toggle, kUnits) == ids({1}));
}

TEST_CASE("net: click selection: Shift selects the clicked unit's type on screen, replacing") {
    // Prototype names match without case; the engine off screen is left out.
    CHECK(click_selection({}, id(2), SelectClick::SameType, kUnits) == ids({2, 1}));
    CHECK(click_selection(ids({1}), id(1), SelectClick::SameType, kUnits) == ids({1, 2}));
    // The selection held only that type (even one off screen): replaced.
    CHECK(click_selection(ids({3}), id(1), SelectClick::SameType, kUnits) == ids({1, 2}));
    // Units that cannot be selected any more do not make it add.
    CHECK(click_selection(ids({99}), id(4), SelectClick::SameType, kUnits) == ids({4, 5}));
    // On the ground: the selection stays.
    CHECK(click_selection(ids({4}), sim::kNoObject, SelectClick::SameType, kUnits) == ids({4}));
}

TEST_CASE("net: click selection: Shift on a second type adds its units on screen") {
    CHECK(click_selection(ids({1, 2}), id(5), SelectClick::SameType, kUnits) == ids({1, 2, 5, 4}));
    // A third type adds again; nothing is selected twice.
    CHECK(click_selection(ids({1, 2, 5, 4}), id(6), SelectClick::SameType, kUnits) == ids({1, 2, 5, 4, 6}));
    CHECK(click_selection(ids({1, 4}), id(5), SelectClick::SameType, kUnits) == ids({1, 4, 5}));
}

TEST_CASE("net: click selection: a unit without a type is gathered with nothing") {
    CHECK(click_selection({}, id(7), SelectClick::SameType, kUnits) == ids({7}));
    CHECK(click_selection(ids({6}), id(7), SelectClick::SameType, kUnits) == ids({6, 7}));
}

TEST_CASE("net: click selection: in_view tells what the camera's picture holds") {
    // Looking along +Y from the origin, Z up, 90 degrees high (tan 1), twice as wide as high.
    const Vec3 eye{0, 0, 0}, forward{0, 1, 0}, right{1, 0, 0}, up{0, 0, 1};
    CHECK(in_view(eye, forward, right, up, 1.0f, 2.0f, {0, 10, 0}));
    CHECK(in_view(eye, forward, right, up, 1.0f, 2.0f, {19, 10, 9}));
    CHECK_FALSE(in_view(eye, forward, right, up, 1.0f, 2.0f, {21, 10, 0})); // right of the picture
    CHECK_FALSE(in_view(eye, forward, right, up, 1.0f, 2.0f, {0, 10, 11})); // above it
    CHECK_FALSE(in_view(eye, forward, right, up, 1.0f, 2.0f, {0, -10, 0})); // behind the eye
}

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

const std::vector<SelectableUnit> kUnits{
    {id(1), "engine", true, true, 8},
    {id(2), "different_engine", true, true, 8},
    {id(3), "engine", false, true, 8},
    {id(4), "engine", true, true, 24}, // a script changed its type
    {id(5), "Persons/FF1.e4p", true, false, 0, 3},
    {id(6), "persons\\ff2.e4p", true, false, 0, 3},
    {id(7), "Persons/FF1.e4p", true, false, 0, 4},
    {id(8), "Persons/PM1.e4p", true, false, 0, 3},
    {id(9), "", true, false, 0, 0, true},
};
} // namespace

TEST_CASE("net: plain click singles out a selected unit and Ctrl toggles it") {
    CHECK(click_selection({}, id(1), SelectClick::Plain, kUnits) == ids({1}));
    CHECK(click_selection(ids({1}), id(1), SelectClick::Plain, kUnits) == ids({1}));
    CHECK(click_selection(ids({1, 4}), id(4), SelectClick::Plain, kUnits) == ids({4}));
    CHECK(click_selection(ids({1}), id(4), SelectClick::Toggle, kUnits) == ids({1, 4}));
    CHECK(click_selection(ids({1, 4}), id(1), SelectClick::Toggle, kUnits) == ids({4}));
    for (auto mode : {SelectClick::Plain, SelectClick::Toggle, SelectClick::SameType}) {
        CHECK(click_selection(ids({1}), sim::kNoObject, mode, kUnits).empty());
        CHECK(click_selection(ids({1}), id(99), mode, kUnits).empty());
    }
}

TEST_CASE("net: Shift replaces with visible peers by vehicle type or person and equipment") {
    CHECK(click_selection(ids({4}), id(2), SelectClick::SameType, kUnits) == ids({2, 1}));
    CHECK(click_selection(ids({1, 2}), id(4), SelectClick::SameType, kUnits) == ids({4}));
    CHECK(click_selection(ids({1}), id(6), SelectClick::SameType, kUnits) == ids({6, 5}));
    CHECK(click_selection({}, id(7), SelectClick::SameType, kUnits) == ids({7}));
    CHECK(click_selection({}, id(9), SelectClick::SameType, kUnits) == ids({9}));
}

TEST_CASE("net: one projected person wins, overlapping people use the ray hit") {
    PersonHit people;
    CHECK(people.resolve(id(1)) == id(1));
    people.add(id(5));
    CHECK(people.resolve(id(1)) == id(5));
    CHECK(people.resolve({}) == id(5));
    people.add(id(6));
    CHECK(people.resolve(id(1)) == id(1));
    CHECK(people.resolve(id(6)) == id(6));
    CHECK_FALSE(people.resolve({}));
}

TEST_CASE("net: rectangle selection tests projected edges in either drag direction") {
    CHECK_FALSE(SelectionRect::between({4, 3}, {0, 0}).is_drag(5));
    CHECK(SelectionRect::between({6, 0}, {0, 0}).is_drag(5));
    const auto area = SelectionRect::between({7, 7}, {3, 3});
    CHECK(area.contains({3, 7}));
    CHECK_FALSE(area.contains({2, 4}));
    CHECK(area.intersects({0, 5}, {10, 5}));
    CHECK(area.intersects({3, 0}, {3, 9}));
    CHECK_FALSE(area.intersects({0, 5}, {5, 0}));
    std::array<Vec2, 8> corners{};
    corners.fill({0, 0});
    CHECK_FALSE(area.touches_box(corners));
    corners[7] = {10, 10};
    CHECK(area.touches_box(corners));
}

TEST_CASE("net: Ctrl drag adds without duplicates and standing people take priority") {
    CHECK(drag_selection(ids({3}), false, kUnits) == ids({1, 2, 4, 5, 6, 7, 8}));
    CHECK(drag_selection(ids({3, 1}), true, kUnits) == ids({3, 1, 2, 4, 5, 6, 7, 8}));
    CHECK(drag_selection(ids({3}), false, std::span{kUnits}.last(1)) == ids({9}));
    CHECK(drag_selection(ids({3}), false, {}).empty());
    CHECK(drag_selection(ids({3}), true, {}) == ids({3}));
}

TEST_CASE("net: a right-click order behind a firefighter cannot steal the selection highlight") {
    const auto firefighter = id(5), van = id(1);
    PointerHits hits{firefighter, {}}; // waiting for the first answer
    CHECK(hits.highlight(false) == firefighter);
    hits.order = van;
    CHECK(hits.highlight(false) == firefighter);
    CHECK(hits.highlight(true) == van); // a command explicitly activated with the left button
    hits.selection = {};
    CHECK(hits.highlight(false) == van);
}

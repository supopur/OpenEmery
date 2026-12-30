#include "oe/editor/pick_list.hpp"

#include <doctest/doctest.h>

TEST_CASE("pick list matches without case and follows its items and query") {
    oe::editor::PickList list;
    CHECK(list.matches("").empty());
    list.set({"Prototypes/Door.e4p", "Prototypes/Wheel.e4p"});
    CHECK(list.matches("").size() == 2);
    REQUIRE(list.matches("wheel").size() == 1);
    CHECK(list.matches("wheel")[0] == 1);
    CHECK(list.matches("none").empty());
    list.set({"Prototypes/None.e4p"});
    CHECK(list.matches("none").size() == 1);
}

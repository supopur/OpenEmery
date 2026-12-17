// Which children of a prototype a placed map object starts with (model::child_on_at_start,
// docs/formats/e4m.md "Object children").
#include "oe/model/map.hpp"

#include <doctest/doctest.h>

using namespace oe::model;

TEST_CASE("map children: a child the prototype does not instantiate is on only if the map lists it") {
    MapObject hydrant;
    hydrant.kind = MapObjectKind::Object;
    // KH's closed hydrant: its open lid (Children entry 72736, Instantiate 0) is not listed.
    CHECK_FALSE(child_on_at_start(hydrant, 72736, false));
    // A child the prototype instantiates is always there.
    CHECK(child_on_at_start(hydrant, 72736, true));
    // Listed: switched on, others stay off.
    hydrant.children = {5, 72736};
    CHECK(child_on_at_start(hydrant, 72736, false));
    CHECK_FALSE(child_on_at_start(hydrant, 6, false));
    // Persons list none; their children (a shopper's trolley) are always there.
    MapObject person;
    person.kind = MapObjectKind::Person;
    CHECK(child_on_at_start(person, 1, false));
    CHECK(child_on_at_start(MapObjectKind::Vehicle, {}, 1, true));
    CHECK_FALSE(child_on_at_start(MapObjectKind::Vehicle, {}, 1, false));
}

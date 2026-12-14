#include "oe/model/property_tree.hpp"

#include <doctest/doctest.h>

using namespace oe::model;

namespace {
PropertyNode named(std::string name) {
    PropertyNode n;
    n.name = std::move(name);
    return n;
}
} // namespace

TEST_CASE("typed access converts between ints, floats and strings") {
    PropertyNode n;
    n.set("i", 42);
    n.set("f", 2.5f);
    n.set("s_int", std::string(" -7 "));
    n.set("s_float", std::string("10.00000000"));
    n.set("s_bad", std::string("abc"));

    CHECK(*n.get_int("i") == 42);
    CHECK(*n.get_float("i") == 42.0f);
    CHECK(*n.get_float("f") == 2.5f);
    CHECK_FALSE(n.get_int("f").has_value()); // 2.5 is not an integer
    CHECK(*n.get_int("s_int") == -7);
    CHECK(*n.get_float("s_float") == 10.0f);
    CHECK_FALSE(n.get_float("s_bad").has_value());
    CHECK_FALSE(n.get_int("missing").has_value());
    CHECK(*n.get_string("f") == "2.5");
    CHECK(*n.get_string("i") == "42");
}

TEST_CASE("set replaces the first property with the key") {
    PropertyNode n;
    n.set("a", 1);
    n.set("a", 2);
    CHECK(n.properties.size() == 1);
    CHECK(*n.get_int("a") == 2);
}

TEST_CASE("child lookup") {
    PropertyNode root;
    root.children.push_back(PropertyNode{"Prototype", {}, {named("Children")}, {}});
    REQUIRE(root.child("Prototype"));
    CHECK(root.child("Prototype")->child("Children"));
    CHECK_FALSE(root.child("prototype")); // exact match
}

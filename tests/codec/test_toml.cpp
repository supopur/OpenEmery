#include "oe/codec/native/toml.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <string>

using namespace oe::codec::native;

namespace {

Table sample() {
    Table model;
    model.set("file", "mod:Models/a \"b\".glb");
    model.set("scale", 0.1);
    model.set("whole", 2.0);

    Table light_a, light_b;
    light_a.set("id", "roof");
    light_a.set("color", "#2050ff");
    light_a.set("steps", Array{1, 0, 1});
    light_b.set("id", "rear");
    light_b.set("position", Array{Value(1.5), Value(-2.0), Value(1e30)});

    Table over;
    over.set("model", model);
    over.set("light", Array{Value(light_a), Value(light_b)});

    Table root;
    root.set("schema", 1);
    root.set("kind", "prototype.vehicle");
    root.set("name", "Hasi\xc4\x8d\n\tline\x01");
    root.set("key with space", true);
    root.set("big", std::int64_t{-9223372036854775807});
    root.set("empty", Array{});
    root.set("override", over);
    root.set("nothing", Table{});
    return root;
}

} // namespace

TEST_CASE("toml writer: what is written reads back the same, byte for byte") {
    const Table table = sample();
    const std::string text = write_toml(table);
    CHECK(text.find('\r') == std::string::npos);
    CHECK(text.find(" \n") == std::string::npos);
    CHECK(text.find("whole = 2.0\n") != std::string::npos);
    CHECK(text.find("[[override.light]]\n") != std::string::npos);
    CHECK(text.find("[override]\n") == std::string::npos); // it holds only tables

    const auto back = parse_toml(text);
    REQUIRE_MESSAGE(back.ok(), (back.ok() ? std::string() : back.error().message), "\n", text);
    CHECK(*back == table); // values and the order of keys
    CHECK(write_toml(*back) == text);
}

TEST_CASE("toml writer: keys keep the file's order and floats stay exact") {
    const auto read = parse_toml("z = 1\na = 0.30000000000000004\nm = { y = inf, b = -inf }\n");
    REQUIRE(read.ok());
    CHECK(read->entries[0].first == "z");
    CHECK(read->entries[1].first == "a");
    CHECK(write_toml(*read) == "z = 1\na = 0.30000000000000004\n\n[m]\ny = inf\nb = -inf\n");
}

TEST_CASE("toml reader: errors, not crashes") {
    CHECK_FALSE(parse_toml("a = ").ok());
    CHECK_FALSE(parse_toml("a = 2026-12-16\n").ok()); // dates are not used
    CHECK_FALSE(parse_toml("a = 1\na = 2\n").ok());
    CHECK_FALSE(parse_toml(std::string("a = \"\xff\xfe\"\n")).ok()); // not UTF-8
    const auto error = parse_toml("ok = 1\nbad = [\n");
    REQUIRE_FALSE(error.ok());
    CHECK(error.error().message.starts_with("line "));
}

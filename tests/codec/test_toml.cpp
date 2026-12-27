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

TEST_CASE("binary tables: exact round trip, and damaged data is refused") {
    using namespace oe;
    codec::native::Table inner;
    inner.set("text", "Hradec Kr\xc3\xa1lov\xc3\xa9");
    inner.set("on", true);
    codec::native::Table root;
    root.set("number", std::int64_t{-9007199254740993});
    root.set("real", 0.1);
    root.set("list", codec::native::Array{1, 2.5, "x", codec::native::Array{}, inner});
    root.set("table", inner);
    const Bytes data = codec::native::write_table_binary(root);
    CHECK(codec::native::is_table_binary(data));
    const auto back = codec::native::read_table_binary(data);
    REQUIRE(back);
    CHECK(*back == root);
    const auto either = codec::native::read_table(data);
    REQUIRE(either);
    CHECK(*either == root);
    const std::string text = codec::native::write_toml(root);
    const auto from_text = codec::native::read_table(
        ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    REQUIRE(from_text);
    CHECK(*from_text == root);

    for (std::size_t n = 0; n < data.size(); ++n) {
        CHECK_FALSE(codec::native::read_table_binary(ByteView(data).first(n)));
    }
    for (std::size_t i = 0; i < data.size(); ++i) { // any byte may be wrong: an error or a table, no crash
        for (const std::uint8_t wrong : {std::uint8_t{0}, std::uint8_t{0x7f}, std::uint8_t{0xff}}) {
            Bytes bad = data;
            bad[i] = wrong;
            (void)codec::native::read_table_binary(bad);
        }
    }
}

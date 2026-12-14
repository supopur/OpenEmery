#include "oe/core/bytes.hpp"

#include <doctest/doctest.h>

TEST_CASE("ByteReader reads little-endian values and stops at the end") {
    const oe::Bytes data = {0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x80, 0x3F, 0xAA};
    oe::ByteReader r(data);
    CHECK(*r.u32() == 0x04030201u);
    CHECK(*r.f32() == doctest::Approx(1.0f));
    CHECK(r.remaining() == 1);
    CHECK_FALSE(r.u32().has_value());
    CHECK(r.position() == 8); // failed read does not advance
    CHECK(*r.u8() == 0xAA);
    CHECK(r.at_end());
    CHECK_FALSE(r.u8().has_value());
}

TEST_CASE("ByteReader seek and bytes are bounds-checked") {
    const oe::Bytes data = {1, 2, 3};
    oe::ByteReader r(data);
    CHECK_FALSE(r.seek(4));
    CHECK(r.seek(3));
    CHECK(r.seek(1));
    auto b = r.bytes(2);
    REQUIRE(b.has_value());
    CHECK((*b)[0] == 2);
    CHECK_FALSE(r.bytes(1).has_value());
}

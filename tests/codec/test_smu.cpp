#include "oe/codec/legacy/smu.hpp"

#include <doctest/doctest.h>

#include <cstring>
#include <string>

using namespace oe;
using namespace oe::codec::legacy;
using namespace oe::model;

namespace {

DecalMesh sample() {
    DecalMesh mesh;
    mesh.vertices.push_back({{-291.5f, 158.75f, 4.5f}, {-1, 0, 0}, {0, 0}});
    mesh.vertices.push_back({{-286.25f, 255.5f, 44.0f}, {0, 1, 0}, {0.75f, 0}});
    mesh.vertices.push_back({{0, 0, 0}, {0, 0, 0}, {0, 1.7e25f}}); // projection missed: garbage uv
    return mesh;
}

void put_f32(Bytes& out, float f) {
    std::uint32_t bits;
    std::memcpy(&bits, &f, sizeof bits);
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
    }
}

} // namespace

TEST_CASE("smu: an empty file is an empty mesh") {
    auto mesh = read_smu(ByteView{});
    REQUIRE(mesh.ok());
    CHECK(mesh->vertices.empty());
    CHECK(write_smu(*mesh).empty());
}

TEST_CASE("smu: record layout matches the documented format") {
    Bytes expected;
    for (const float f : {1.0f, 2.0f, 3.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.25f, 0.5f}) {
        put_f32(expected, f);
    }
    REQUIRE(expected.size() == kSmuRecordSize);
    DecalMesh mesh;
    mesh.vertices.push_back({{1, 2, 3}, {0, 0, 1}, {0.25f, 0.5f}});
    CHECK(write_smu(mesh) == expected);

    auto back = read_smu(expected);
    REQUIRE(back.ok());
    CHECK(*back == mesh);
    CHECK(back->vertices[0].has_surface());
}

TEST_CASE("smu: write then read gives the same mesh and bytes") {
    const DecalMesh mesh = sample();
    const Bytes bytes = write_smu(mesh);
    CHECK(bytes.size() == 3 * kSmuRecordSize);
    auto back = read_smu(bytes);
    REQUIRE(back.ok());
    CHECK(*back == mesh);
    CHECK_FALSE(back->vertices[2].has_surface());
    CHECK(write_smu(*back) == bytes);
}

TEST_CASE("smu: float bit patterns survive a round trip") {
    // Uninitialized uv floats may hold any bits; NaN payloads and -0 must stay intact.
    Bytes bytes(kSmuRecordSize, 0);
    const std::uint8_t nan_bits[] = {0x01, 0x00, 0x80, 0x7F}; // signalling NaN with payload
    const std::uint8_t neg_zero[] = {0x00, 0x00, 0x00, 0x80};
    std::memcpy(bytes.data() + 32, nan_bits, 4);
    std::memcpy(bytes.data() + 36, neg_zero, 4);
    auto mesh = read_smu(bytes);
    REQUIRE(mesh.ok());
    CHECK(write_smu(*mesh) == bytes);
}

TEST_CASE("smu: malformed input is rejected") {
    const Bytes bytes = write_smu(sample());
    for (std::size_t cut = 1; cut < bytes.size(); ++cut) {
        if (cut % kSmuRecordSize == 0) {
            CHECK(read_smu(ByteView(bytes.data(), cut)).ok());
            continue;
        }
        CHECK_FALSE(read_smu(ByteView(bytes.data(), cut)).ok());
    }

    for (const std::size_t pad_offset : {std::size_t{12}, std::size_t{28}}) {
        Bytes bad = bytes;
        bad[kSmuRecordSize + pad_offset + 3] = 0x80; // -0.0 is not 0x00000000 either
        auto r = read_smu(bad);
        REQUIRE_FALSE(r.ok());
        CHECK(r.error().message.find("non-zero padding in record 1") != std::string::npos);
        CHECK(r.error().message.find("offset " + std::to_string(kSmuRecordSize + pad_offset)) !=
              std::string::npos);
    }
}

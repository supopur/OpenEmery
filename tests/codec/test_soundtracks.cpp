// Legacy soundtracks.xml and the named cameras of maps.
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/soundtracks.hpp"

#include <doctest/doctest.h>

#include <cstring>
#include <string>
#include <string_view>

using namespace oe;

TEST_CASE("codec: read_soundtracks reads pieces, levels and transitions") {
    constexpr std::string_view kXml = R"(<soundtracks>
    <soundtrack name="1">
        <music id="0" file="mod:Audio/Soundtracks/a.ogg" level="0.0" next="0">
            <transition target="0.3" mode="start" />
            <transition target="0.5" mode="fade_sync" />
        </music>
        <music id="1" file="" level="0.1" next="0" />
    </soundtrack>
    <soundtrack name="empty" />
</soundtracks>)";
    const auto parsed = codec::legacy::read_soundtracks(
        {reinterpret_cast<const std::uint8_t*>(kXml.data()), kXml.size()});
    REQUIRE(parsed.ok());
    REQUIRE(parsed->size() == 1);
    REQUIRE((*parsed)[0].pieces.size() == 1);
    const model::MusicPiece& piece = (*parsed)[0].pieces[0];
    CHECK(piece.next == "0");
    REQUIRE(piece.transitions.size() == 2);
    CHECK(!piece.transitions[0].fade_sync);
    CHECK(piece.transitions[1].fade_sync);
    CHECK(piece.transitions[1].level == doctest::Approx(0.5f));
}

TEST_CASE("codec: map_cameras decodes the named cameras a map keeps") {
    const float values[6] = {100.0f, -200.0f, 1500.0f, 44.0f, 47.5f, 0.0f};
    unsigned char bytes[sizeof values];
    std::memcpy(bytes, values, sizeof values);
    std::string hex;
    for (const unsigned char b : bytes) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    model::Map map;
    model::PropertyNode camera;
    camera.name = "camera";
    camera.set("name", std::string("cs1"));
    camera.set("data", hex);
    map.extra.children.push_back(camera);
    const auto cameras = codec::legacy::map_cameras(map);
    REQUIRE(cameras.size() == 1);
    CHECK(cameras[0].name == "cs1");
    CHECK(cameras[0].position.y == doctest::Approx(-200.0f));
    CHECK(cameras[0].yaw == doctest::Approx(44.0f));
    CHECK(cameras[0].pitch == doctest::Approx(47.5f));
}

TEST_CASE("codec: command replies use only bare sample names") {
    constexpr std::string_view xml = R"(<xml><command name="Test">
        <sample file="one.wav"/><sample file="../escape.wav"/><sample file="base:other.wav"/>
        <sample/><sample file="two.wav"/></command></xml>)";
    const auto parsed = codec::legacy::read_command_samples(
        {reinterpret_cast<const std::uint8_t*>(xml.data()), xml.size()});
    REQUIRE(parsed);
    REQUIRE(parsed->size() == 2);
    CHECK(parsed->front().first == "Test");
    CHECK(parsed->front().second == "one.wav");
    CHECK(parsed->back().second == "two.wav");
}

// WAV and Ogg decoding: every sample encoding the game and mods use, odd chunk
// layouts, damaged files (never a crash, always an error or the intact part).

#include "oe/codec/audio/sound.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <string>

using namespace oe::codec::audio;

namespace {

void put(oe::Bytes& b, std::uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}
void id(oe::Bytes& b, const char* s) { b.insert(b.end(), s, s + 4); }

struct WavSpec {
    std::uint16_t tag = 1;
    std::uint16_t channels = 1;
    std::uint32_t rate = 22050;
    std::uint16_t bits = 16;
    bool extensible = false;
    std::uint16_t sub_tag = 1;
};

// A WAV file with the given fmt and raw data bytes, plus optional extra chunks
// before the data chunk.
oe::Bytes make_wav(const WavSpec& s, const oe::Bytes& data, const oe::Bytes& before_data = {}) {
    oe::Bytes b;
    id(b, "RIFF");
    put(b, 0, 4); // patched below
    id(b, "WAVE");
    id(b, "fmt ");
    put(b, s.extensible ? 40 : 16, 4);
    put(b, s.extensible ? 0xFFFE : s.tag, 2);
    put(b, s.channels, 2);
    put(b, s.rate, 4);
    put(b, std::uint64_t{s.rate} * s.channels * s.bits / 8, 4);
    put(b, s.channels * s.bits / 8u, 2);
    put(b, s.bits, 2);
    if (s.extensible) {
        put(b, 22, 2);
        put(b, s.bits, 2);
        put(b, s.channels == 1 ? 4 : 3, 4);
        put(b, s.sub_tag, 2);
        const std::uint8_t guid_rest[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                            0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        b.insert(b.end(), guid_rest, guid_rest + 14);
    }
    b.insert(b.end(), before_data.begin(), before_data.end());
    id(b, "data");
    put(b, data.size(), 4);
    b.insert(b.end(), data.begin(), data.end());
    if (data.size() & 1) {
        b.push_back(0);
    }
    const std::uint32_t riff = static_cast<std::uint32_t>(b.size() - 8);
    std::memcpy(b.data() + 4, &riff, 4);
    return b;
}

} // namespace

TEST_CASE("16-bit PCM WAV round-trips through write_wav") {
    oe::model::SoundClip clip;
    clip.sample_rate = 44100;
    clip.channels = 2;
    for (int i = 0; i < 1000; ++i) {
        clip.samples.push_back(static_cast<std::int16_t>(i * 37 - 18000));
        clip.samples.push_back(static_cast<std::int16_t>(-i * 11));
    }
    const oe::Bytes file = write_wav(clip);
    CHECK(detect_sound_format(file) == SoundFormat::Wav);
    auto back = read_wav(file);
    REQUIRE(back.ok());
    CHECK(*back == clip);
    auto info = probe_sound(file);
    REQUIRE(info.ok());
    CHECK(info->encoding == "PCM 16-bit");
    CHECK(info->frames == 1000);
    CHECK(info->channels == 2);
}

TEST_CASE("WAV sample encodings convert to 16 bits") {
    SUBCASE("8-bit unsigned") {
        auto clip = read_wav(make_wav({.bits = 8}, {0, 128, 255, 64}));
        REQUIRE(clip.ok());
        CHECK(clip->samples == std::vector<std::int16_t>{-32768, 0, 32512, -16384});
    }
    SUBCASE("24-bit keeps the top 16 bits") {
        auto clip = read_wav(make_wav({.bits = 24}, {0x00, 0x34, 0x12, 0xFF, 0xFF, 0xFF}));
        REQUIRE(clip.ok());
        CHECK(clip->samples == std::vector<std::int16_t>{0x1234, -1});
    }
    SUBCASE("32-bit integer") {
        auto clip = read_wav(make_wav({.bits = 32}, {0, 0, 0x00, 0x40, 0, 0, 0, 0x80}));
        REQUIRE(clip.ok());
        CHECK(clip->samples == std::vector<std::int16_t>{0x4000, -32768});
    }
    SUBCASE("32-bit float, clamped, NaN silenced") {
        oe::Bytes d;
        for (float f : {0.5f, -1.0f, 2.0f, NAN}) {
            std::uint32_t u;
            std::memcpy(&u, &f, 4);
            put(d, u, 4);
        }
        auto clip = read_wav(make_wav({.tag = 3, .bits = 32}, d));
        REQUIRE(clip.ok());
        CHECK(clip->samples == std::vector<std::int16_t>{16384, -32767, 32767, 0});
    }
    SUBCASE("64-bit float") {
        oe::Bytes d;
        for (double f : {0.25, -0.25}) {
            std::uint64_t u;
            std::memcpy(&u, &f, 8);
            put(d, u, 8);
        }
        auto clip = read_wav(make_wav({.tag = 3, .bits = 64}, d));
        REQUIRE(clip.ok());
        CHECK(clip->samples == std::vector<std::int16_t>{8192, -8192});
    }
    SUBCASE("WAVE_FORMAT_EXTENSIBLE with 8-bit PCM (as in BFERF and KH)") {
        auto clip = read_wav(make_wav({.rate = 12000, .bits = 8, .extensible = true, .sub_tag = 1}, {128, 192}));
        REQUIRE(clip.ok());
        CHECK(clip->sample_rate == 12000);
        CHECK(clip->samples == std::vector<std::int16_t>{0, 16384});
        CHECK(probe_wav(make_wav({.bits = 8, .extensible = true}, {128}))->encoding == "PCM 8-bit");
    }
}

TEST_CASE("WAV chunk layouts seen in mods") {
    oe::Bytes list;
    id(list, "LIST");
    put(list, 5, 4); // odd size: padded to 6
    list.insert(list.end(), {'I', 'N', 'F', 'O', 'x', 0});
    auto clip = read_wav(make_wav({}, {1, 0, 2, 0}, list));
    REQUIRE(clip.ok());
    CHECK(clip->samples == std::vector<std::int16_t>{1, 2});

    SUBCASE("a wrong RIFF size is ignored") {
        oe::Bytes f = make_wav({}, {1, 0, 2, 0});
        f[4] = 0xFF;
        f[5] = 0xFF;
        CHECK(read_wav(f).ok());
    }
    SUBCASE("a data chunk longer than the file plays what is there") {
        oe::Bytes f = make_wav({}, {1, 0, 2, 0, 3, 0});
        f.resize(f.size() - 1); // cut into the third sample
        auto c = read_wav(f);
        REQUIRE(c.ok());
        CHECK(c->samples == std::vector<std::int16_t>{1, 2});
    }
    SUBCASE("a partial last frame is dropped") {
        auto c = read_wav(make_wav({.channels = 2}, {1, 0, 2, 0, 3, 0}));
        REQUIRE(c.ok());
        CHECK(c->frames() == 1);
    }
}

TEST_CASE("unsupported and damaged WAV files are errors") {
    CHECK(read_wav(make_wav({.tag = 2, .bits = 4}, {1, 2})).error().message.find("MS ADPCM") != std::string::npos);
    CHECK(read_wav(make_wav({.channels = 6}, oe::Bytes(12, 0))).error().message.find("channels") != std::string::npos);
    CHECK_FALSE(read_wav(make_wav({.rate = 10}, {0, 0})).ok());
    CHECK_FALSE(read_wav(make_wav({.bits = 12}, {0, 0})).ok());
    CHECK_FALSE(read_wav(make_wav({.tag = 3, .bits = 16}, {0, 0})).ok());
    CHECK_FALSE(read_sound(oe::Bytes{}).ok());
    CHECK_FALSE(read_sound(oe::Bytes{'R', 'I', 'F', 'F'}).ok());

    oe::Bytes no_data;
    id(no_data, "RIFF");
    put(no_data, 4, 4);
    id(no_data, "WAVE");
    CHECK(read_wav(no_data).error().message == "no fmt chunk");

    // Every truncation of a valid file: an error or fewer samples, never a crash.
    const oe::Bytes full = make_wav({.channels = 2, .bits = 24, .extensible = true}, oe::Bytes(60, 0x55));
    for (std::size_t n = 0; n <= full.size(); ++n) {
        auto c = read_sound(oe::ByteView(full.data(), n));
        if (c.ok()) {
            CHECK(c->frames() <= 10);
        }
    }
}

TEST_CASE("Ogg: damaged streams and Opus are errors") {
    oe::Bytes junk{'O', 'g', 'g', 'S'};
    junk.resize(200, 0x5A);
    CHECK(detect_sound_format(junk) == SoundFormat::OggVorbis);
    CHECK_FALSE(read_sound(junk).ok());
    CHECK_FALSE(probe_sound(junk).ok());
    CHECK_FALSE(open_sound_stream(std::make_shared<const oe::Bytes>(junk)).ok());

    // An Ogg page whose first packet is an Opus header.
    oe::Bytes opus{'O', 'g', 'g', 'S', 0, 2};
    opus.resize(26, 0);
    opus.push_back(1);  // one segment
    opus.push_back(19); // of 19 bytes
    for (char c : std::string("OpusHead")) {
        opus.push_back(static_cast<std::uint8_t>(c));
    }
    opus.resize(opus.size() + 11, 0);
    CHECK(read_sound(opus).error().message.find("Opus") != std::string::npos);
}

TEST_CASE("clip streams read in pieces and rewind") {
    oe::model::SoundClip clip;
    clip.sample_rate = 8000;
    clip.channels = 1;
    for (int i = 0; i < 10; ++i) {
        clip.samples.push_back(static_cast<std::int16_t>(i));
    }
    auto stream = open_sound_stream(std::make_shared<const oe::Bytes>(write_wav(clip)));
    REQUIRE(stream.ok());
    auto& s = **stream;
    CHECK(s.frames() == 10);
    std::int16_t buf[8] = {};
    CHECK(s.read(buf, 6) == 6);
    CHECK(buf[5] == 5);
    CHECK(s.read(buf, 8) == 4);
    CHECK(buf[3] == 9);
    CHECK(s.read(buf, 8) == 0);
    CHECK(s.rewind());
    CHECK(s.read(buf, 1) == 1);
    CHECK(buf[0] == 0);
}

// MPEG-1 clips (oe/codec/video/mpeg.hpp): what is not an MPEG file, or is only its start, gives an
// error, never a crash. The game's own clips are tested in test_mpeg_game_data.cpp.
#include "oe/codec/video/mpeg.hpp"
#include "oe/codec/video/mpeg_player.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <memory>
#include <thread>

using namespace oe;
using namespace oe::codec::video;

TEST_CASE("mpeg: junk and bare headers are refused") {
    const Bytes junk = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'};
    CHECK_FALSE(is_mpeg(junk));
    CHECK_FALSE(probe_mpeg(junk));
    CHECK_FALSE(MpegVideo::open(std::make_shared<const Bytes>(junk)));
    CHECK_FALSE(open_mpeg_audio(std::make_shared<const Bytes>(junk)));
    CHECK_FALSE(read_mpeg_audio(junk));
    CHECK_FALSE(MpegVideo::open(nullptr));
    CHECK_FALSE(open_mpeg_audio(nullptr));

    // A pack header and nothing after it; a sequence header cut short.
    Bytes pack = {0, 0, 1, 0xBA, 0x21, 0, 1, 0, 1, 0x80, 0x1B, 0x91};
    CHECK(is_mpeg(pack));
    CHECK_FALSE(MpegVideo::open(std::make_shared<const Bytes>(pack)));
    CHECK_FALSE(open_mpeg_audio(std::make_shared<const Bytes>(pack)));
    const Bytes sequence = {0, 0, 1, 0xB3, 0x0A, 0x00};
    CHECK(is_mpeg(sequence));
    CHECK_FALSE(MpegVideo::open(std::make_shared<const Bytes>(sequence)));
    pack.resize(4096, 0xFF);
    CHECK_FALSE(MpegVideo::open(std::make_shared<const Bytes>(pack)));
    CHECK_FALSE(read_mpeg_audio(pack));
}

TEST_CASE("mpeg player: a file that cannot be read or decoded fails and is finished") {
    MpegPlayer unreadable([] { return Result<Bytes>(make_error("not found")); }, true);
    MpegPlayer junk([] { return Result<Bytes>(Bytes(1000, 0x47)); }, true);
    for (int i = 0; i < 500 && (unreadable.state() == MpegPlayer::State::Opening ||
                                junk.state() == MpegPlayer::State::Opening);
         ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(unreadable.state() == MpegPlayer::State::Failed);
    CHECK(unreadable.error() == "not found");
    CHECK(junk.state() == MpegPlayer::State::Failed);
    CHECK(junk.finished(0));
    CHECK(junk.picture(0).rgba == nullptr);
    CHECK(junk.take_audio() == nullptr);
}

TEST_CASE("mpeg player: destroyed while it opens") {
    // The worker is still reading: the destructor waits for it and nothing is left running.
    auto player = std::make_unique<MpegPlayer>(
        [] {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            return Result<Bytes>(Bytes(16, 0));
        },
        false);
    player.reset();
    CHECK(player == nullptr);
}

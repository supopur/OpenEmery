// The supervisor window's clips of the original game (docs/formats/mpeg.md): every one of
// Lang/us/Supervisor opens as 160 x 120 video at 25 pictures a second with mono Layer II sound at
// 32 kHz; the vehicle fire's clip decodes whole, as pictures and sound, also on the player's thread; a
// clip cut short decodes as far as it goes. Needs OE_GAME_DIR; skipped otherwise. BFERF's clips with
// Layer III sound are checked when the mod is in reference/mods.
#include "oe/codec/video/mpeg.hpp"
#include "oe/codec/video/mpeg_player.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace oe;
using namespace oe::codec::video;

std::filesystem::path game_data() { return std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data"; }

Bytes read_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::filesystem::path event09() { return game_data() / "Lang" / "us" / "Supervisor" / "ID_SUPERV_EVENT09.mpg"; }

} // namespace

TEST_CASE("mpeg: every base game supervisor clip opens" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const auto folder = game_data() / "Lang" / "us" / "Supervisor";
    REQUIRE(std::filesystem::is_directory(folder));
    std::size_t clips = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        const std::u8string name8 = entry.path().filename().u8string();
        const std::string name(name8.begin(), name8.end());
        const std::string folded = vfs::fold_case(name);
        if (folded.size() < 4 || folded.compare(folded.size() - 4, 4, ".mpg") != 0) {
            continue;
        }
        const Bytes bytes = read_file(entry.path());
        INFO(name);
        auto info = probe_mpeg(bytes);
        REQUIRE(info.ok());
        CHECK(info->width == 160);
        CHECK(info->height == 120);
        CHECK(info->frame_rate == doctest::Approx(25));
        CHECK(info->has_audio);
        CHECK(info->audio_layer == 2);
        CHECK(info->sample_rate == 32000);
        CHECK(info->channels == 1);
        CHECK(info->duration > 1);
        CHECK(info->duration < 60);
        ++clips;
    }
    CHECK(clips == 279);
}

TEST_CASE("mpeg: the vehicle fire's clip decodes whole" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto data = std::make_shared<const Bytes>(read_file(event09()));
    REQUIRE(data->size() > 100000);
    auto video = MpegVideo::open(data);
    REQUIRE(video.ok());
    MpegVideo& v = **video;
    CHECK(v.width() == 160);
    CHECK(v.height() == 120);
    CHECK(v.duration() == doctest::Approx(6.8).epsilon(0.05)); // ffprobe: 6.78 s
    std::vector<std::uint8_t> rgba(v.frame_bytes());
    std::size_t pictures = 0;
    double last = -1;
    bool varied = false;
    while (auto t = v.next(rgba)) {
        CHECK(*t > last);
        last = *t;
        ++pictures;
        if (pictures == 50) {
            // A real picture: not one colour, and opaque.
            for (std::size_t i = 4; i < rgba.size(); i += 4) {
                varied |= rgba[i] != rgba[0];
            }
            CHECK(rgba[3] == 255);
            CHECK(rgba[rgba.size() - 1] == 255);
        }
    }
    CHECK(varied);
    CHECK(pictures >= 165); // ffprobe counts 171
    CHECK(pictures <= 175);
    v.rewind();
    const auto first = v.next(rgba);
    REQUIRE(first);
    CHECK(*first == doctest::Approx(0.0));

    auto sound = read_mpeg_audio(*data);
    REQUIRE(sound.ok());
    CHECK(sound->sample_rate == 32000);
    CHECK(sound->channels == 1);
    CHECK(sound->seconds() == doctest::Approx(6.8).epsilon(0.08));
    std::int32_t peak = 0;
    for (const std::int16_t s : sound->samples) {
        peak = std::max<std::int32_t>(peak, std::abs(static_cast<std::int32_t>(s)));
    }
    CHECK(peak > 1000); // the dispatcher speaks

    // The stream gives the same samples, and again after a rewind.
    auto stream = open_mpeg_audio(data);
    REQUIRE(stream.ok());
    std::vector<std::int16_t> block(1000);
    CHECK((*stream)->read(block.data(), block.size()) == block.size());
    CHECK(std::equal(block.begin(), block.end(), sound->samples.begin()));
    CHECK((*stream)->rewind());
    CHECK((*stream)->read(block.data(), block.size()) == block.size());
    CHECK(std::equal(block.begin(), block.end(), sound->samples.begin()));
}

TEST_CASE("mpeg player: plays the vehicle fire's clip off the caller's thread" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const auto path = event09();
    MpegPlayer player([path] { return Result<Bytes>(read_file(path)); }, true);
    for (int i = 0; i < 500 && player.state() == MpegPlayer::State::Opening; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(player.state() == MpegPlayer::State::Ready);
    CHECK(player.width() == 160);
    CHECK(player.height() == 120);
    auto audio = player.take_audio();
    REQUIRE(audio);
    CHECK(audio->sample_rate() == 32000);
    CHECK(player.take_audio() == nullptr); // once

    // Ask for the pictures as a frame loop would, 50 frames a second, waiting a little for the worker.
    std::uint64_t last = 0;
    bool any = false;
    double t = 0;
    for (; t < 10 && !player.finished(t); t += 0.02) {
        MpegPlayer::Picture p;
        for (int i = 0; i < 200; ++i) {
            p = player.picture(t);
            if (p.rgba && p.number + 2 >= static_cast<std::uint64_t>(t * 25)) {
                break; // caught up (the worker may be a picture or two behind the clock)
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(p.rgba != nullptr);
        CHECK(p.number >= last);
        last = p.number;
        any = true;
    }
    CHECK(any);
    CHECK(player.finished(t));
    CHECK(t == doctest::Approx(6.84).epsilon(0.05));
    CHECK(last >= 165);
}

TEST_CASE("mpeg: a clip cut short decodes as far as it goes" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const Bytes whole = read_file(event09());
    for (const std::size_t size : {std::size_t{64}, std::size_t{2048}, std::size_t{40000}, whole.size() / 2,
                                   whole.size() - 1000}) {
        INFO(size);
        auto data = std::make_shared<const Bytes>(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size));
        if (auto video = MpegVideo::open(data)) {
            std::vector<std::uint8_t> rgba((*video)->frame_bytes());
            std::size_t pictures = 0;
            while ((*video)->next(rgba) && pictures < 1000) {
                ++pictures;
            }
            CHECK(pictures < 1000);
        }
        if (auto sound = read_mpeg_audio(*data)) {
            CHECK(sound->seconds() < 7);
        }
    }
}

TEST_CASE("mpeg: BFERF's clips with Layer III sound decode" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const auto mod = std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods" /
                     "BFERF v1.0.2" / "Supervisor" / "ID_SUPERV_EVENT_D01.mpg";
    if (!std::filesystem::exists(mod)) {
        MESSAGE("BFERF not in reference/mods: skipped");
        return;
    }
    const Bytes bytes = read_file(mod);
    auto info = probe_mpeg(bytes);
    REQUIRE(info.ok());
    CHECK(info->width == 160);
    CHECK(info->height == 90);
    CHECK(info->audio_layer == 3);
    CHECK(info->sample_rate == 44100);
    CHECK(info->channels == 2);
    auto sound = read_mpeg_audio(bytes);
    REQUIRE(sound.ok());
    CHECK(sound->seconds() == doctest::Approx(7.0).epsilon(0.1));
}

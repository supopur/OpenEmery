// Every sound file of the original game decodes, with the formats of the survey
// (tools/audio_survey.py, docs/formats/audio.md), and every map Sound entity names
// a file in Audio/Ambient. Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/audio/sound.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <map>
#include <tuple>

namespace {

bool ends_with(const std::string& rel, const char* ext) {
    const std::string folded = oe::vfs::fold_case(rel);
    const std::string e(ext);
    return folded.size() > e.size() && folded.compare(folded.size() - e.size(), e.size(), e) == 0;
}

oe::vfs::Vfs base_game() {
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    return vfs;
}

} // namespace

TEST_CASE("all base game sounds decode" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::audio;
    auto vfs = base_game();
    std::map<std::tuple<std::uint16_t, std::uint32_t>, std::size_t> wav_formats; // channels, rate
    std::size_t wavs = 0, oggs = 0;
    double seconds = 0;
    for (const auto& rel : vfs.list()) {
        if (ends_with(rel, ".wav")) {
            auto data = vfs.read(rel);
            REQUIRE(data.ok());
            auto clip = read_sound(*data);
            REQUIRE_MESSAGE(clip.ok(), rel << ": " << (clip.ok() ? "" : clip.error().message));
            CHECK(clip->frames() > 0);
            ++wav_formats[{clip->channels, clip->sample_rate}];
            seconds += clip->seconds();
            ++wavs;
        } else if (ends_with(rel, ".ogg")) {
            // Decoding every soundtrack completely is slow in Debug builds: probe
            // each and stream its first seconds.
            auto data = vfs.read(rel);
            REQUIRE(data.ok());
            auto info = probe_sound(*data);
            REQUIRE_MESSAGE(info.ok(), rel);
            CHECK(info->channels == 2);
            CHECK(info->sample_rate == 44100);
            CHECK(info->frames > 44100);
            auto stream = open_sound_stream(std::make_shared<const oe::Bytes>(std::move(*data)));
            REQUIRE(stream.ok());
            std::vector<std::int16_t> buf(2 * 44100 * 2);
            CHECK((*stream)->read(buf.data(), 2 * 44100) == 2 * 44100);
            CHECK((*stream)->error().empty());
            ++oggs;
        }
    }
    CHECK(wavs == 714);
    CHECK(oggs == 31);
    CHECK(wav_formats[{1, 22050}] == 493);
    CHECK(wav_formats[{1, 44100}] == 147);
    CHECK(wav_formats[{2, 22050}] == 64);
    MESSAGE("decoded " << wavs << " WAV files, " << seconds / 60 << " minutes");
}

TEST_CASE("a whole soundtrack decodes" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto vfs = base_game();
    auto data = vfs.read("Audio/Soundtracks/mission_won.ogg");
    REQUIRE(data.ok());
    auto clip = oe::codec::audio::read_sound(*data);
    REQUIRE(clip.ok());
    auto info = oe::codec::audio::probe_sound(*data);
    REQUIRE(info.ok());
    CHECK(clip->frames() == info->frames);
}

TEST_CASE("map Sound entities name files in Audio/Ambient" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using oe::model::MapEntityKind;
    auto vfs = base_game();
    std::size_t sounds = 0, found = 0, unnamed = 0;
    for (const auto& rel : vfs.list()) {
        if (!ends_with(rel, ".e4m")) {
            continue;
        }
        auto data = vfs.read(rel);
        REQUIRE(data.ok());
        auto map = oe::codec::legacy::read_e4m(*data);
        REQUIRE(map.ok());
        for (const auto& e : map->entities) {
            if (e.kind != MapEntityKind::Sound) {
                continue;
            }
            ++sounds;
            CHECK(e.area.has_value());
            CHECK(e.area->points.size() >= 4);
            if (e.reference.empty()) {
                ++unnamed; // m09 "townspeople04"
                continue;
            }
            found += vfs.exists("Audio/Ambient/" + e.reference) ? 1 : 0;
        }
    }
    CHECK(sounds == 225);
    CHECK(unnamed == 1);
    CHECK(found == 224);
}

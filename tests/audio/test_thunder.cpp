// ThunderSounds: delayed by distance, near and far recordings, lookup in the game then the engine's data.
#include "oe/audio/thunder.hpp"
#include "oe/codec/audio/sound.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace oe::audio;
using oe::Vec3;
namespace fs = std::filesystem;

namespace {

EngineConfig offline() {
    EngineConfig c;
    c.max_voices = 64;
    c.max_mixed = 16;
    c.streaming_thread = false;
    c.log = [](const std::string&) {};
    return c;
}

std::shared_ptr<const oe::model::SoundClip> clip(std::int16_t level) {
    auto c = std::make_shared<oe::model::SoundClip>();
    c->sample_rate = 48000;
    c->channels = 1;
    c->samples.assign(48000, level);
    return c;
}

ThunderSoundSet set(int close, int distant) {
    ThunderSoundSet s;
    for (int i = 0; i < close; ++i) {
        s.close.push_back(clip(1000));
    }
    for (int i = 0; i < distant; ++i) {
        s.distant.push_back(clip(2000));
    }
    return s;
}

// A folder with some of the thunder files (WAV data under the engine's names).
struct Folder {
    fs::path root = fs::temp_directory_path() /
                    ("oe_thunder_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    oe::vfs::Vfs vfs;

    explicit Folder(const std::vector<std::string>& files, const std::string& suffix = "") {
        fs::create_directories(root);
        for (const std::string& f : files) {
            const fs::path path = root / (f + suffix);
            fs::create_directories(path.parent_path());
            const auto bytes = oe::codec::audio::write_wav(*clip(500));
            std::ofstream(path, std::ios::binary)
                .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        }
        auto mount = oe::vfs::DirectoryMount::open(root);
        REQUIRE(mount);
        vfs.add_mount("m", std::move(*mount));
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

} // namespace

TEST_CASE("thunder arrives after the sound has travelled, not before") {
    Engine engine(offline());
    ThunderSounds thunder(engine, set(2, 2));
    const float speed = thunder.settings().speed_of_sound;
    thunder.strike({speed * 4, 0, 0}, speed * 4, 1.0f, 0x1234); // four seconds away (still a near one)
    CHECK(thunder.stats().waiting == 1);
    for (int i = 0; i < 39; ++i) {
        thunder.update(0.1f);
    }
    CHECK(engine.voices_playing() == 0);
    thunder.update(0.15f);
    CHECK(engine.voices_playing() == 1);
    CHECK(thunder.stats().played == 1);
    CHECK(thunder.stats().waiting == 0);

    // A bolt whose flash is still to come waits for it too.
    thunder.strike({0, 0, 0}, 0, 1.0f, 1, 2.0f);
    thunder.update(1.0f);
    CHECK(engine.voices_playing() == 1);
    thunder.update(1.1f);
    CHECK(engine.voices_playing() == 2);
}

TEST_CASE("thunder: near bolts crack, far ones rumble lower and softer; a missing kind falls back") {
    Engine engine(offline());
    ThunderSounds thunder(engine, set(1, 1));
    const auto& s = thunder.settings();
    thunder.strike({s.near_distance * 0.5f, 0, 0}, s.near_distance * 0.5f, 1.0f, 7);
    thunder.strike({s.near_distance * 3, 0, 0}, s.near_distance * 3, 1.0f, 7);
    thunder.update(60.0f);
    std::vector<VoiceInfo> voices;
    engine.active_voices(voices);
    REQUIRE(voices.size() == 2);
    const VoiceParams* close = nullptr;
    const VoiceParams* distant = nullptr;
    for (const VoiceInfo& v : voices) {
        (v.params.position.x < s.near_distance ? close : distant) = &v.params;
    }
    REQUIRE(close);
    REQUIRE(distant);
    CHECK(close->positional);
    CHECK(close->bus == Bus::Ambience);
    CHECK(distant->pitch < close->pitch);
    CHECK(distant->volume < close->volume);
    CHECK(distant->spread > close->spread);

    // Only far recordings: a near bolt plays one of them rather than nothing, and the other way round.
    Engine only_far_engine(offline());
    ThunderSounds only_far(only_far_engine, set(0, 2));
    only_far.strike({100, 0, 0}, 100, 1.0f, 3);
    only_far.update(1.0f);
    CHECK(only_far_engine.voices_playing() == 1);
    Engine only_near_engine(offline());
    ThunderSounds only_near(only_near_engine, set(2, 0));
    only_near.strike({s.near_distance * 3, 0, 0}, s.near_distance * 3, 1.0f, 3);
    only_near.update(60.0f);
    CHECK(only_near_engine.voices_playing() == 1);
}

TEST_CASE("thunder: silent without recordings, and out of range; waiting thunder is limited") {
    Engine engine(offline());
    ThunderSounds none(engine, ThunderSoundSet{});
    CHECK(none.silent());
    none.strike({10, 0, 0}, 10, 1.0f, 1);
    none.update(5.0f);
    CHECK(none.stats().silent == 1);
    CHECK(engine.voices_playing() == 0);

    ThunderSounds thunder(engine, set(1, 1));
    const float far_away = thunder.settings().attenuation.max_distance * 1.5f;
    thunder.strike({far_away, 0, 0}, far_away, 1.0f, 1);
    CHECK(thunder.stats().silent == 1);
    CHECK(thunder.stats().waiting == 0);

    ThunderSettings limited;
    limited.max_waiting = 3;
    ThunderSounds few(engine, set(1, 1), limited);
    for (std::uint32_t i = 0; i < 10; ++i) {
        few.strike({1000.0f * static_cast<float>(i + 1), 0, 0}, 1000.0f * static_cast<float>(i + 1), 1.0f, i);
    }
    CHECK(few.stats().waiting == 3);
}

TEST_CASE("thunder recordings come from the game's folders first, then the engine's") {
    const std::string near1 = std::string(kThunderPaths[0]);
    const std::string far1 = std::string(kThunderPaths[kThunderNear]);
    const std::string far2 = std::string(kThunderPaths[kThunderNear + 1]);

    Folder game({near1});                          // a mod replaces one recording
    Folder engine_files({near1, far1, far2});      // the engine ships them all
    SoundLibrary game_library(game.vfs, [](const std::string&) {});
    SoundLibrary engine_library(engine_files.vfs, [](const std::string&) {});
    ThunderSoundSet both =
        load_thunder_sounds(game.vfs, game_library, &engine_files.vfs, &engine_library, [](const std::string&) {});
    CHECK(both.close.size() == 1);
    CHECK(both.distant.size() == 2);
    // The mod's file was read from the game's library, the others from the engine's.
    CHECK(game_library.stats().clips == 1);
    CHECK(engine_library.stats().clips == 2);

    // Neither has anything: silent, with one message.
    Folder empty({});
    SoundLibrary empty_library(empty.vfs, [](const std::string&) {});
    std::vector<std::string> log;
    ThunderSoundSet none = load_thunder_sounds(empty.vfs, empty_library, nullptr, nullptr,
                                               [&](const std::string& m) { log.push_back(m); });
    CHECK(none.empty());
    REQUIRE(log.size() == 1);
    CHECK(log[0].find("thunder") != std::string::npos);

    // A mod may bring a .wav under the same name.
    Folder wav({far1.substr(0, far1.size() - 4)}, ".wav");
    SoundLibrary wav_library(wav.vfs, [](const std::string&) {});
    ThunderSoundSet from_wav = load_thunder_sounds(wav.vfs, wav_library, nullptr, nullptr, [](const std::string&) {});
    CHECK(from_wav.distant.size() == 1);
    CHECK(from_wav.close.empty());
}

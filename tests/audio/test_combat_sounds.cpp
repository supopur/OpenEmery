// CombatSounds: shots delayed by distance, far shots dull, echoes among houses, impacts, fist
// fights one at a time; the original's files win over the engine's, stand-ins fill the rest.
#include "oe/audio/combat.hpp"
#include "oe/codec/audio/sound.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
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

std::shared_ptr<const oe::model::SoundClip> clip(std::int16_t level, std::size_t frames = 4800) {
    auto c = std::make_shared<oe::model::SoundClip>();
    c->sample_rate = 48000;
    c->channels = 1;
    c->samples.assign(frames, level);
    return c;
}

CombatSoundSet stand_ins() {
    CombatSoundSet s;
    synthesize_combat_sounds(s);
    return s;
}

CombatCue shot(Vec3 at, bool rifle = false, float enclosure = 0, std::uint32_t seed = 1) {
    CombatCue c;
    c.kind = CombatCue::Kind::Shot;
    c.position = at;
    c.rifle = rifle;
    c.enclosure = enclosure;
    c.seed = seed;
    return c;
}

// A folder with some files (WAV data) at the given paths.
struct Folder {
    fs::path root = fs::temp_directory_path() /
                    ("oe_combat_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    oe::vfs::Vfs vfs;

    explicit Folder(const std::vector<std::string>& files) {
        fs::create_directories(root);
        for (const std::string& f : files) {
            const fs::path path = root / f;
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

TEST_CASE("combat sounds: a shot is heard after the sound has travelled") {
    Engine engine(offline());
    CombatSounds sounds(engine, stand_ins());
    const float speed = sounds.settings().speed_of_sound;
    const CombatCue cue = shot({speed * 0.5f, 0, 0}); // half a second away
    sounds.play({&cue, 1}, Listener{});
    CHECK(sounds.stats().waiting == 1);
    sounds.update(0.4f);
    CHECK(engine.voices_playing() == 0);
    sounds.update(0.15f);
    CHECK(engine.voices_playing() == 1);
    CHECK(sounds.stats().played == 1);

    // An impact waits for the bullet too.
    CombatCue hit;
    hit.kind = CombatCue::Kind::Impact;
    hit.impact = CombatSlot::Metal;
    hit.delay = 0.3f;
    sounds.play({&hit, 1}, Listener{});
    sounds.update(0.2f);
    CHECK(sounds.stats().played == 1);
    sounds.update(0.2f);
    CHECK(sounds.stats().played == 2);
}

TEST_CASE("combat sounds: far shots play the dull copy, among houses with echoes") {
    Engine engine(offline());
    CombatSounds sounds(engine, stand_ins());
    const float near = sounds.settings().near_distance;
    const CombatCue cues[] = {shot({near * 0.5f, 0, 0}), shot({near * 2, 0, 0}, true)};
    sounds.play(cues, Listener{});
    sounds.update(10);
    std::vector<VoiceInfo> voices;
    engine.active_voices(voices);
    REQUIRE(voices.size() == 2);
    CHECK(sounds.stats().echoes == 0); // open ground

    Engine town_engine(offline());
    CombatSounds town(town_engine, stand_ins());
    const CombatCue in_street = shot({100, 0, 0}, false, 1.0f);
    town.play({&in_street, 1}, Listener{});
    town.update(10);
    CHECK(town.stats().echoes == 2);
    CHECK(town_engine.voices_playing() == 3);
    town_engine.active_voices(voices);
    float loudest = 0, quietest = 10;
    for (const VoiceInfo& v : voices) {
        loudest = std::max(loudest, v.params.volume);
        quietest = std::min(quietest, v.params.volume);
    }
    CHECK(quietest < loudest * 0.6f);

    // Out of range: nothing.
    const CombatCue too_far = shot({sounds.settings().shot_attenuation.max_distance * 2, 0, 0});
    sounds.play({&too_far, 1}, Listener{});
    CHECK(sounds.stats().dropped == 1);
}

TEST_CASE("combat sounds: the far copy is a low-passed clip of the near one") {
    auto square = std::make_shared<oe::model::SoundClip>();
    square->sample_rate = 22050;
    square->channels = 1;
    for (int i = 0; i < 2205; ++i) {
        square->samples.push_back(static_cast<std::int16_t>((i / 2) % 2 ? 12000 : -12000)); // ~5.5 kHz
    }
    const CombatClip dull = low_passed(*square, 800);
    REQUIRE(dull->frames() >= square->frames());
    double a = 0, b = 0;
    for (std::size_t i = 200; i < square->frames(); ++i) {
        a += std::abs(static_cast<double>(square->samples[i]));
        b += std::abs(static_cast<double>(dull->samples[i]));
    }
    CHECK(b < a * 0.3); // the highs are gone
}

TEST_CASE("combat sounds: a fighter's blows sound once a fight, not once a blow") {
    Engine engine(offline());
    CombatSounds sounds(engine, stand_ins());
    CombatCue blow;
    blow.kind = CombatCue::Kind::Fist;
    blow.key = 9;
    sounds.play({&blow, 1}, Listener{});
    sounds.update(0.5f);
    sounds.play({&blow, 1}, Listener{}); // half a second later: still the same scuffle
    sounds.update(1.0f);
    CHECK(sounds.stats().played == 1);
    sounds.play({&blow, 1}, Listener{}); // 1.5 s after the first
    sounds.update(0.1f);
    CHECK(sounds.stats().played == 2);
    // Another fighter is heard at once.
    blow.key = 10;
    sounds.play({&blow, 1}, Listener{});
    sounds.update(0.1f);
    CHECK(sounds.stats().played == 3);
}

TEST_CASE("combat sounds: the original's shot wins over the engine's, stand-ins fill the rest") {
    const std::string pistol = std::string(kCombatFolder) + "pistol_01.ogg";
    const std::string rifle = std::string(kCombatFolder) + "rifle_01.wav";
    const std::string flesh = std::string(kCombatFolder) + "impact_flesh_01.wav";
    Folder game({"Audio/FX/equipment/Shot01.wav"}); // the original game (or a mod replacing it)
    Folder engine_files({pistol, rifle, flesh});
    SoundLibrary game_library(game.vfs, [](const std::string&) {});
    SoundLibrary engine_library(engine_files.vfs, [](const std::string&) {});
    std::vector<std::string> log;
    const CombatSoundSet set = load_combat_sounds(game.vfs, game_library, &engine_files.vfs, &engine_library,
                                                  [&](const std::string& m) { log.push_back(m); });
    CHECK(set.slot(CombatSlot::Pistol).size() == 1);
    CHECK_FALSE(set.synthesized[static_cast<std::size_t>(CombatSlot::Pistol)]);
    CHECK(game_library.stats().clips == 1);   // Shot01.wav, not the engine's pistol
    CHECK(engine_library.stats().clips == 2); // the rifle and the flesh impact
    CHECK_FALSE(set.synthesized[static_cast<std::size_t>(CombatSlot::Rifle)]);
    CHECK_FALSE(set.synthesized[static_cast<std::size_t>(CombatSlot::Flesh)]);
    CHECK(set.synthesized[static_cast<std::size_t>(CombatSlot::Metal)]);
    for (std::size_t s = 0; s < kCombatSlotCount; ++s) {
        CHECK_FALSE(set.near[s].empty()); // never silent
    }
    CHECK(set.far[0].size() == set.near[0].size());
    CHECK(set.far[1].size() == set.near[1].size());
    REQUIRE(log.size() == 1); // one line about the stand-ins
    CHECK(log[0].find("combat") != std::string::npos);

    // A mod's own engine-named sound beats the original's.
    Folder modded({"Audio/FX/equipment/Shot01.wav", pistol.substr(0, pistol.size() - 4) + ".wav"});
    SoundLibrary modded_library(modded.vfs, [](const std::string&) {});
    const CombatSoundSet mod_set =
        load_combat_sounds(modded.vfs, modded_library, nullptr, nullptr, [](const std::string&) {});
    CHECK(mod_set.slot(CombatSlot::Pistol).size() == 1);
    CHECK(modded_library.stats().clips == 1);
}

TEST_CASE("combat sounds: the queue is bounded") {
    Engine engine(offline());
    CombatSoundSettings settings;
    settings.max_waiting = 4;
    CombatSounds sounds(engine, stand_ins(), settings);
    std::vector<CombatCue> cues;
    for (std::uint32_t i = 0; i < 20; ++i) {
        cues.push_back(shot({1000.0f * static_cast<float>(i + 1), 0, 0}, false, 0, i));
    }
    sounds.play(cues, Listener{});
    CHECK(sounds.stats().waiting == 4);
    CHECK(sounds.stats().dropped == 16);
}

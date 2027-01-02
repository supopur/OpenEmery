// ScriptSoundPlayer: voices follow the list of sounds scripts have started.
#include "oe/audio/script_sounds.hpp"
#include "oe/audio/ambience.hpp"
#include "oe/codec/audio/sound.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace oe::audio;
using oe::Vec3;
namespace fs = std::filesystem;

namespace {

struct Sounds {
    fs::path root = fs::temp_directory_path() /
                    ("oe_script_sounds_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    oe::vfs::Vfs vfs;

    Sounds() {
        fs::create_directories(root / "Audio");
        oe::model::SoundClip clip;
        clip.sample_rate = 48000;
        clip.channels = 1;
        clip.samples.assign(48000, 16000);
        const auto bytes = oe::codec::audio::write_wav(clip);
        std::ofstream(root / "Audio" / "siren.wav", std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        fs::create_directories(root / "Audio" / "Ambient");
        fs::copy_file(root / "Audio" / "siren.wav", root / "Audio" / "Ambient" / "shower.wav");
        auto mount = oe::vfs::DirectoryMount::open(root);
        REQUIRE(mount);
        vfs.add_mount("base", std::move(*mount));
    }
    ~Sounds() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

// Loudness of the next tenth of a second, left and right.
std::pair<float, float> level(Engine& e) {
    std::vector<float> out(4800 * 2);
    e.render(out.data(), 4800);
    e.update();
    float l = 0, r = 0;
    for (std::size_t i = 2400; i < 4800; ++i) {
        l += std::abs(out[i * 2]);
        r += std::abs(out[i * 2 + 1]);
    }
    return {l / 2400, r / 2400};
}

} // namespace

TEST_CASE("script sounds: the six base helicopter rotor samples reach the positional mixer" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    auto root = fs::path(std::getenv("OE_GAME_DIR"));
    if (fs::is_directory(root / "Data")) root /= "Data";
    auto mount = oe::vfs::DirectoryMount::open(root);
    REQUIRE(mount);
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    EngineConfig config;
    config.sample_rate = 48000;
    config.streaming_thread = false;
    Engine engine(config);
    SoundLibrary library(vfs, [](const std::string&) {});
    ScriptSoundPlayer player(engine, library);
    engine.set_listener({{}, {}, {0, 1, 0}, {0, 0, 1}});
    ScriptSoundState state;
    state.position = {300, 0, 500};
    for (const std::string prefix : {"Rotor", "Thwrotor"}) {
        for (int i = 1; i <= 3; ++i) {
            const auto path = "mod:Audio/FX/Vehicles/" + prefix + "0" + std::to_string(i) + ".wav";
            CAPTURE(path);
            state.path = path;
            ++state.id;
            state.loop = i == 1;
            player.update({&state, 1});
            REQUIRE(player.playing() == 1);
            float peak = 0;
            for (int n = 0; n < 15; ++n) {
                const auto [left, right] = level(engine);
                peak = std::max(peak, left + right);
            }
            CHECK(peak > 0.0001f);
            player.update({});
            level(engine);
        }
    }
}

TEST_CASE("script sounds: repositioned helpers pan without Doppler spikes") {
    ScriptSoundState sound;
    const float speed = EngineConfig{}.speed_of_sound;
    const auto pitch = [&] { return doppler_factor(sound.position, sound.velocity, {}, speed); };
    sound.follow({0, 2000, 0}, {0, 1950, 0}, 0.5f, 0.05f, true);
    CHECK(pitch() > 1);
    // A helper moves the same distance in a single jump every third tick.
    Vec3 last{0, 2000, 0};
    for (const float y : {2000.f, 2000.f, 1850.f, 1850.f, 1850.f, 1700.f}) {
        sound.follow(last, {0, y, 0}, 0.5f, 0.05f, false);
        CHECK(sound.position.y == (last.y + y) * 0.5f);
        CHECK(pitch() == 1);
        last.y = y;
    }
    sound.follow(last, {0, 1750, 0}, 0.5f, 0.05f, true);
    CHECK(pitch() < 1);
}

TEST_CASE("script sounds: start, follow their position and stop with the list") {
    Sounds files;
    EngineConfig config;
    config.sample_rate = 48000;
    config.streaming_thread = false;
    Engine engine(config);
    SoundLibrary library(files.vfs, [](const std::string&) {});
    ScriptSoundPlayer player(engine, library);
    engine.set_listener({{0, 0, 0}, {0, 0, 0}, {0, 1, 0}, {0, 0, 1}});

    ScriptSoundState s;
    s.id = 1;
    s.path = "mod:Audio/siren.wav";
    s.position = {300, 0, 0}; // on the listener's right (forward +y, up +z)
    s.loop = true;
    std::vector<ScriptSoundState> list{s};
    player.update(list);
    REQUIRE(player.sounds() == 1);
    REQUIRE(player.playing() == 1);
    auto [l, r] = level(engine);
    CHECK(r > l);
    CHECK(r > 0.05f);

    list[0].position = {-300, 0, 0};
    player.update(list);
    level(engine);
    std::tie(l, r) = level(engine);
    CHECK(l > r);

    player.update(list, true); // paused
    level(engine);
    std::tie(l, r) = level(engine);
    CHECK(l + r < 0.001f);

    player.update({});
    CHECK(player.sounds() == 0);
    level(engine);
    std::tie(l, r) = level(engine);
    CHECK(l + r < 0.001f);
}

TEST_CASE("script sounds: ambient weather loops and vehicle effects use separate volume controls") {
    Sounds files;
    EngineConfig config;
    config.streaming_thread = false;
    Engine engine(config);
    SoundLibrary library(files.vfs);
    ScriptSoundPlayer player(engine, library);
    engine.set_listener({{}, {}, {0, 1, 0}, {0, 0, 1}});
    ScriptSoundState rain;
    rain.id = 1;
    rain.loop = true;
    rain.positional = false;
    rain.path = R"(base:Audio\Ambient\shower.wav)";
    ScriptSoundState siren;
    siren.id = 2;
    siren.loop = true;
    siren.position = {300, 0, 0};
    siren.path = "mod:Audio/siren.wav";
    std::vector<ScriptSoundState> list{rain, siren};
    player.update(list);
    REQUIRE(player.playing() == 2);
    const auto voice = player.voice(siren.id);
    level(engine);
    const auto [left, right] = level(engine);
    CHECK(left > 0.05f);
    CHECK(right > left);

    engine.set_bus_volume(Bus::Ambience, 0);
    level(engine);
    const auto [dry_left, dry_right] = level(engine);
    CHECK(dry_left < 0.001f);
    CHECK(dry_right > 0.05f);
    engine.set_bus_volume(Bus::Ambience, 1);
    engine.set_bus_volume(Bus::Effects, 0);
    level(engine);
    const auto [rain_left, rain_right] = level(engine);
    CHECK(rain_left > 0.05f);
    CHECK(rain_left == doctest::Approx(rain_right));

    engine.set_bus_volume(Bus::Effects, 1);
    siren.position = {-300, 0, 0};
    player.update({&siren, 1});
    CHECK(player.voice(siren.id) == voice);
    level(engine);
    const auto [final_left, final_right] = level(engine);
    CHECK(final_left > 0.05f);
    CHECK(final_right < 0.001f);
}

TEST_CASE("script sounds: local ambience survives a camera turn with rain, a siren and a crowd") {
    Sounds files;
    EngineConfig config;
    config.streaming_thread = false;
    config.max_mixed = 4;
    Engine engine(config);
    SoundLibrary library(files.vfs);
    ScriptSoundPlayer player(engine, library);
    engine.set_listener({{}, {}, {0, 1, 0}, {0, 0, 1}});
    oe::model::Map map;
    map.terrain.width = map.terrain.height = 6;
    map.terrain.spacing = 1;
    map.terrain.origin = {};
    map.terrain.heights.resize(36);
    AmbientArea area;
    area.polygon = {{0, 0}, {5, 0}, {5, 5}, {0, 5}};
    area.clip = library.clip("mod:Audio/Ambient/shower.wav");
    AmbienceSettings settings;
    settings.fade_in_seconds = 0;
    AmbientField field(engine, settings);
    field.add_map(AmbientMap::build(map, {area}));
    field.update_map(std::vector<std::uint8_t>(25, 1), oe::Vec2{1, 1});
    const auto bed = level(engine).first;
    REQUIRE(bed > 0.1f);

    std::vector<ScriptSoundState> sounds{
        {1, "mod:Audio/Ambient/shower.wav", {}, {}, false, true, 0.25f},
        {2, "mod:Audio/siren.wav", {300, 0, 0}, {}, true, true, 1},
        {3, "mod:Audio/siren.wav", {300, 0, 0}, {}, true, false, 0.5f},
        {4, "mod:Audio/siren.wav", {8000, 0, 0}, {}, true, true, 1}};
    player.update(sounds);
    const auto [left, right] = level(engine);
    CHECK(engine.stats().mixed == 4);
    CHECK(left > bed); // non-positional rain plus the map area
    const float effect = 16000.f / 32768 * ScriptSoundSettings{}.positional_effect_gain;
    CHECK(right - left == doctest::Approx(1.5f * effect).epsilon(0.002));
    field.update_map(std::vector<std::uint8_t>(25, 0), oe::Vec2{4.9f, 4.9f});
    sounds[1].volume = 0.5f;
    player.update(sounds);
    const auto [after_left, after_right] = level(engine);
    CHECK(after_left == doctest::Approx(left).epsilon(0.002));
    CHECK(after_right - after_left == doctest::Approx(effect).epsilon(0.002));
    player.update(sounds, true);
    CHECK(level(engine).first == doctest::Approx(bed).epsilon(0.002));
}

TEST_CASE("script sounds: releasing a loop finishes the current pass on the same voice") {
    Sounds files;
    EngineConfig config;
    config.sample_rate = 48000;
    config.streaming_thread = false;
    Engine engine(config);
    SoundLibrary library(files.vfs, [](const std::string&) {});
    ScriptSoundPlayer player(engine, library);
    ScriptSoundState sound;
    sound.id = 7;
    sound.path = "mod:Audio/siren.wav";
    sound.loop = true;
    player.update({&sound, 1});
    const auto voice = player.voice(7);
    REQUIRE(voice.valid());
    for (int i = 0; i < 16; ++i) level(engine);
    sound.loop = false;
    player.update({&sound, 1});
    CHECK(player.voice(7) == voice);
    level(engine);
    CHECK(player.playing() == 1);
    for (int i = 0; i < 5; ++i) level(engine);
    CHECK(player.playing() == 0);
}

TEST_CASE("script sounds: a missing file plays nothing and is asked for once") {
    Sounds files;
    EngineConfig config;
    config.streaming_thread = false;
    Engine engine(config);
    std::size_t logged = 0;
    SoundLibrary library(files.vfs, [&](const std::string&) { ++logged; });
    ScriptSoundPlayer player(engine, library);
    ScriptSoundState s;
    s.id = 1;
    s.path = "mod:Audio/none.wav";
    const std::vector<ScriptSoundState> list{s};
    player.update(list);
    player.update(list);
    CHECK(player.sounds() == 1);
    CHECK(player.playing() == 0);
    CHECK(logged == 1);
}

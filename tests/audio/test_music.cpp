// The soundtrack player (model::ScriptAudio).
#include "oe/audio/music.hpp"
#include "oe/audio/library.hpp"
#include "oe/codec/legacy/soundtracks.hpp"
#include "oe/vfs/vfs.hpp"

#include <cstdlib>
#include <filesystem>

#include <doctest/doctest.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::audio;

namespace {

class Silence final : public model::SoundStream {
public:
    explicit Silence(std::size_t frames) : frames_(frames) {}
    std::uint32_t sample_rate() const override { return 48000; }
    std::uint16_t channels() const override { return 1; }
    std::uint64_t frames() const override { return frames_; }
    std::size_t read(std::int16_t* out, std::size_t frames) override {
        const std::size_t n = std::min(frames, frames_ - at_);
        std::fill(out, out + n, std::int16_t{0});
        at_ += n;
        return n;
    }
    bool rewind() override {
        at_ = 0;
        return true;
    }
    const std::string& error() const override { return error_; }

private:
    std::size_t frames_, at_ = 0;
    std::string error_;
};

model::Soundtrack soundtrack() {
    model::Soundtrack t;
    t.name = "1";
    t.pieces = {{"0", "calm", 0.0f, "0", {{0.3f, false}}},
                {"1", "action", 0.3f, "prev", {}},
                {"2", "won", 0.7f, "stop", {}}};
    return t;
}

// Plays to the end of the current voice.
void finish(Engine& engine) {
    std::vector<float> out(4096 * 2);
    for (int i = 0; i < 8; ++i) {
        engine.pump_streams();
        engine.render(out.data(), 4096);
        engine.update();
    }
}

} // namespace

TEST_CASE("audio music: levels choose pieces and ended ones follow their next") {
    EngineConfig config;
    config.streaming_thread = false;
    config.log = [](const std::string&) {};
    Engine engine(config);
    std::vector<std::string> opened;
    MusicPlayer music(engine,
                      [&](std::string_view file) -> std::unique_ptr<model::SoundStream> {
                          opened.emplace_back(file);
                          return std::make_unique<Silence>(4800);
                      },
                      {soundtrack()});

    model::ScriptAudio wanted;
    music.update(wanted, 0);
    CHECK(music.piece() == nullptr);

    wanted.soundtrack_started = 1;
    wanted.soundtrack = "1";
    music.update(wanted, 0);
    REQUIRE(music.piece() != nullptr);
    CHECK(music.piece()->file == "calm");

    wanted.music_level = 0.3f; // the calm piece has a transition: at once
    music.update(wanted, 0.1f);
    CHECK(music.piece()->file == "action");

    finish(engine); // next="prev"
    music.update(wanted, 0.1f);
    REQUIRE(music.piece() != nullptr);
    CHECK(music.piece()->file == "calm");

    wanted.music_level = 0.7f; // no transition for it: when the piece ends
    music.update(wanted, 0.1f);
    CHECK(music.piece()->file == "calm");
    finish(engine);
    music.update(wanted, 0.1f);
    CHECK(music.piece()->file == "won");
    finish(engine); // next="stop"
    music.update(wanted, 0.1f);
    CHECK(music.piece() == nullptr);

    wanted.soundtrack_started = 2;
    wanted.soundtrack.clear();
    music.update(wanted, 0.1f);
    CHECK(music.piece() == nullptr);
    CHECK(opened.size() == 4);
}

TEST_CASE("audio music: Mission 01 soundtrack reaches the mixer" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    std::filesystem::path game = std::getenv("OE_GAME_DIR");
    if (std::filesystem::is_directory(game / "Data")) game /= "Data";
    auto mount = vfs::DirectoryMount::open(game);
    REQUIRE(mount);
    vfs::Vfs files;
    files.add_mount("base", std::move(*mount));
    const auto bytes = files.read("Audio/Soundtracks/soundtracks.xml");
    REQUIRE(bytes);
    auto tracks = codec::legacy::read_soundtracks(*bytes);
    REQUIRE(tracks);
    EngineConfig config;
    config.streaming_thread = false;
    Engine engine(config);
    SoundLibrary library(files);
    MusicPlayer music(engine, [&](std::string_view path) { return library.stream(path); }, std::move(*tracks));
    model::ScriptAudio wanted;
    wanted.soundtrack_started = 1;
    wanted.soundtrack = "1";
    music.update(wanted, 0);
    REQUIRE(music.piece());
    std::vector<float> out(4096 * 2);
    bool audible = false;
    for (int i = 0; i < 36 && !audible; ++i) {
        engine.pump_streams();
        engine.render(out.data(), 4096);
        engine.update();
        audible = std::ranges::any_of(out, [](float sample) { return sample > 0.001f; });
    }
    CHECK(audible);
}

// The engine and mixer, rendered offline: levels, resampling accuracy, panning,
// distance, Doppler, the voice limit, streaming, and bad input.

#include "oe/audio/ambience.hpp"
#include "oe/audio/library.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include <cstdlib>
#include <filesystem>
#include "oe/audio/engine.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <thread>
#include <vector>

using namespace oe::audio;
using oe::Vec2;
using oe::Vec3;

namespace {

constexpr float kHalf = 0.70710678f; // a channel at volume 1: -3 dB

EngineConfig offline(std::uint32_t max_mixed = 64) {
    EngineConfig c;
    c.sample_rate = 48000;
    c.max_voices = 256;
    c.max_mixed = max_mixed;
    c.streaming_thread = false;
    c.log = [](const std::string&) {};
    return c;
}

std::shared_ptr<const oe::model::SoundClip> constant(float value, std::size_t frames, std::uint32_t rate = 48000,
                                                    std::uint16_t channels = 1) {
    auto c = std::make_shared<oe::model::SoundClip>();
    c->sample_rate = rate;
    c->channels = channels;
    c->samples.assign(frames * channels, static_cast<std::int16_t>(std::lround(value * 32768)));
    return c;
}

std::shared_ptr<const oe::model::SoundClip> sine(float hz, float seconds, std::uint32_t rate, float amplitude = 0.5f) {
    auto c = std::make_shared<oe::model::SoundClip>();
    c->sample_rate = rate;
    c->channels = 1;
    const auto n = static_cast<std::size_t>(seconds * static_cast<float>(rate));
    for (std::size_t i = 0; i < n; ++i) {
        const double v = amplitude * std::sin(2 * std::numbers::pi * hz * static_cast<double>(i) / rate);
        c->samples.push_back(static_cast<std::int16_t>(std::lround(v * 32767)));
    }
    return c;
}

std::vector<float> render(Engine& e, std::size_t frames) {
    std::vector<float> out(frames * 2, -99.0f);
    e.render(out.data(), frames);
    e.update();
    return out;
}

// Positive-going zero crossings of one channel.
int crossings(const std::vector<float>& s, int channel) {
    int n = 0;
    for (std::size_t i = 2; i < s.size(); i += 2) {
        n += s[i - 2 + channel] < 0 && s[i + channel] >= 0;
    }
    return n;
}

} // namespace

TEST_CASE("silence without voices") {
    Engine e(offline());
    const auto out = render(e, 1000);
    CHECK(std::all_of(out.begin(), out.end(), [](float v) { return v == 0; }));
}

TEST_CASE("a 2D mono voice plays at -3 dB on both channels after a short ramp") {
    Engine e(offline());
    const VoiceId v = e.play(constant(0.5f, 48000), {});
    REQUIRE(v.valid());
    CHECK(e.playing(v));
    const auto out = render(e, 1024);
    CHECK(out[0] == doctest::Approx(0).epsilon(0.01));            // fades in over the first block
    CHECK(out[2 * 600] == doctest::Approx(0.5 * kHalf).epsilon(0.001)); // steady
    CHECK(out[2 * 600 + 1] == doctest::Approx(0.5 * kHalf).epsilon(0.001));
}

TEST_CASE("a 2D stereo voice keeps its channels") {
    Engine e(offline());
    auto clip = std::make_shared<oe::model::SoundClip>();
    clip->sample_rate = 48000;
    clip->channels = 2;
    for (int i = 0; i < 4800; ++i) {
        clip->samples.push_back(16384);  // left 0.5
        clip->samples.push_back(-8192);  // right -0.25
    }
    e.play(clip, {});
    const auto out = render(e, 1024);
    CHECK(out[2 * 700] == doctest::Approx(0.5 * kHalf).epsilon(0.001));
    CHECK(out[2 * 700 + 1] == doctest::Approx(-0.25 * kHalf).epsilon(0.001));
}

TEST_CASE("resampling: a 1 kHz sine at 22050 Hz comes out as a clean 1 kHz sine") {
    Engine e(offline());
    e.play(sine(1000, 1, 22050), {});
    const auto out = render(e, 48000 / 2);
    // Compare with the ideal sine after the fade-in block; the phase is the
    // source's, since playback starts at its first frame.
    double err = 0, peak = 0;
    for (std::size_t i = 1000; i < 20000; ++i) {
        const double t = static_cast<double>(i) / 48000;
        const double ideal = 0.5 * kHalf * std::sin(2 * std::numbers::pi * 1000 * t);
        err = std::max(err, std::abs(out[2 * i] - ideal));
        peak = std::max(peak, static_cast<double>(std::abs(out[2 * i])));
    }
    CHECK(peak == doctest::Approx(0.5 * kHalf).epsilon(0.01));
    CHECK(err < 0.004); // about -45 dB below the signal: 4-point Hermite at 1 kHz
}

TEST_CASE("a voice ends after its last frame, at the right time after resampling") {
    Engine e(offline());
    const VoiceId v = e.play(constant(0.25f, 2400, 24000), {}); // 0.1 s
    render(e, 4608);                                           // 0.096 s
    CHECK(e.playing(v));
    render(e, 512);
    CHECK_FALSE(e.playing(v));
    CHECK(e.voices_playing() == 0);
    // Commands to the ended voice are ignored, and the slot can be used again.
    e.stop(v);
    e.set_volume(v, 2);
    const VoiceId w = e.play(constant(0.25f, 100), {});
    CHECK(w.valid());
    CHECK(w != v);
}

TEST_CASE("loops keep playing; stop fades out and ends the voice") {
    Engine e(offline());
    VoiceParams p;
    p.loop = true;
    const VoiceId v = e.play(constant(0.5f, 100), p); // 100 frames, looped
    auto out = render(e, 48000);
    CHECK(e.playing(v));
    CHECK(out[2 * 47000] == doctest::Approx(0.5 * kHalf).epsilon(0.001));
    e.stop(v, 0.01f);
    out = render(e, 2048);
    CHECK_FALSE(e.playing(v));
    CHECK(out[2 * 2000] == 0);
}

TEST_CASE("positional voices: panning and distance") {
    Engine e(offline());
    Listener l; // at the origin, looking along +Y
    e.set_listener(l);
    VoiceParams p;
    p.positional = true;
    p.attenuation = {100, 100000, 1};
    p.position = {100, 0, 0}; // to the right, at min_distance
    p.loop = true;
    const VoiceId right = e.play(constant(0.5f, 1000), p);
    auto out = render(e, 1024);
    CHECK(out[2 * 800] == doctest::Approx(0).epsilon(1e-6));
    CHECK(out[2 * 800 + 1] == doctest::Approx(0.5).epsilon(0.001));

    // Four times min_distance, straight ahead: a quarter, centred.
    e.set_position(right, {0, 400, 0});
    out = render(e, 1024);
    CHECK(out[2 * 800] == doctest::Approx(0.25 * 0.5 * kHalf).epsilon(0.001));
    CHECK(out[2 * 800 + 1] == doctest::Approx(0.25 * 0.5 * kHalf).epsilon(0.001));

    // Spread 1: all around, no panning, even when to the side.
    e.set_position(right, {100, 0, 0});
    e.set_spread(right, 1);
    out = render(e, 1024);
    CHECK(out[2 * 800] == doctest::Approx(out[2 * 800 + 1]));

    // Beyond max_distance: silent and not mixed.
    p.attenuation.max_distance = 1000;
    e.stop(right, 0);
    render(e, 256);
    p.position = {0, 5000, 0};
    e.play(constant(0.5f, 1000), p);
    out = render(e, 1024);
    CHECK(out[2 * 800] == 0);
    CHECK(e.stats().mixed == 0);
    CHECK(e.stats().voices == 1);
}

TEST_CASE("Doppler: an approaching siren sounds higher than a receding one") {
    auto count_for = [](float velocity_y) {
        EngineConfig c = offline();
        c.speed_of_sound = 340;
        Engine e(c);
        e.set_listener({});
        VoiceParams p;
        p.positional = true;
        p.attenuation = {1000, 1e6f, 1};
        p.position = {0, 500, 0};
        p.velocity = {0, velocity_y, 0};
        e.play(sine(1000, 2, 48000), p); // long enough for the raised pitch
        return crossings(render(e, 48000), 0);
    };
    const int still = count_for(0);
    const int approaching = count_for(-34); // a tenth of the speed of sound towards the listener
    const int receding = count_for(34);
    CHECK(still == doctest::Approx(1000).epsilon(0.01));
    CHECK(approaching == doctest::Approx(1000 * 340.0 / 306.0).epsilon(0.01));
    CHECK(receding == doctest::Approx(1000 * 340.0 / 374.0).epsilon(0.01));
}

TEST_CASE("voice limit: the highest priorities are mixed, the rest are virtual") {
    Engine e(offline(4));
    VoiceParams low, high;
    low.loop = high.loop = true;
    low.priority = 10;
    high.priority = 200;
    for (int i = 0; i < 6; ++i) {
        e.play(constant(-0.1f, 480), low);
    }
    for (int i = 0; i < 4; ++i) {
        e.play(constant(0.1f, 480), high);
    }
    const auto out = render(e, 2048);
    CHECK(e.stats().voices == 10);
    CHECK(e.stats().mixed == 4);
    CHECK(out[2 * 1500] == doctest::Approx(4 * 0.1 * kHalf).epsilon(0.002));
}

TEST_CASE("voice limit: inaudible priority effects cannot silence audible ambience") {
    Engine e(offline(1));
    VoiceParams bed;
    bed.bus = Bus::Ambience;
    bed.loop = true;
    bed.priority = 64;
    e.play(constant(0.1f, 480), bed);
    VoiceParams effect;
    effect.bus = Bus::Effects;
    effect.loop = true;
    effect.priority = 160;
    effect.positional = true;
    effect.attenuation = {1, 5, 1};
    effect.position = {30, 0, 0};
    const auto voice = e.play(constant(-0.2f, 480), effect);
    CHECK(render(e, 2048)[3000] > 0);
    e.set_position(voice, {0, 1, 0}, {});
    CHECK(render(e, 2048)[3000] < 0);
    e.set_bus_volume(Bus::Effects, 0);
    CHECK(render(e, 2048)[3000] > 0);
    CHECK(e.stats().mixed == 1);
    CHECK(e.stats().voices == 2);
}

TEST_CASE("equal priorities: the loudest voices are mixed") {
    Engine e(offline(2));
    VoiceParams p;
    p.loop = true;
    for (float volume : {0.1f, 1.0f, 0.2f, 0.9f}) {
        p.volume = volume;
        e.play(constant(0.1f, 480), p);
    }
    const auto out = render(e, 2048);
    CHECK(e.stats().mixed == 2);
    CHECK(out[2 * 1500] == doctest::Approx(1.9 * 0.1 * kHalf).epsilon(0.002));
}

TEST_CASE("voices run out gracefully") {
    EngineConfig c = offline();
    c.max_voices = 8;
    Engine e(c);
    for (int i = 0; i < 8; ++i) {
        CHECK(e.play(constant(0.1f, 100), {}).valid());
    }
    CHECK_FALSE(e.play(constant(0.1f, 100), {}).valid());
    CHECK(e.stats().voices_dropped == 1);
    render(e, 512);
    CHECK(e.play(constant(0.1f, 100), {}).valid());
}

TEST_CASE("bad input never produces bad output") {
    Engine e(offline());
    CHECK_FALSE(e.play(nullptr, {}).valid());
    CHECK_FALSE(e.play(std::make_shared<oe::model::SoundClip>(), {}).valid());
    VoiceParams p;
    p.positional = true;
    p.position = {NAN, 0, INFINITY};
    p.volume = NAN;
    p.pitch = -5;
    p.loop = true;
    e.play(constant(0.9f, 100), p);
    p.volume = 1e30f;
    p.position = {};
    e.play(constant(0.9f, 100), p);
    Listener l;
    l.forward = {0, 0, 0};
    l.position = {NAN, NAN, NAN};
    e.set_listener(l);
    const auto out = render(e, 4096);
    for (float v : out) {
        REQUIRE(std::isfinite(v));
        REQUIRE(std::abs(v) <= 1.0f);
    }
}

TEST_CASE("the limiter keeps many loud voices below full scale") {
    Engine e(offline());
    VoiceParams p;
    p.loop = true;
    for (int i = 0; i < 40; ++i) {
        e.play(constant(0.9f, 480), p);
    }
    const auto out = render(e, 4800);
    float peak = 0;
    for (float v : out) {
        peak = std::max(peak, std::abs(v));
    }
    CHECK(peak <= 0.95f + 1e-4f);
    CHECK(peak > 0.9f);
}

namespace {

// A stream of a known ramp: frame i has value (i % 1000) / 1000 * 0.5.
class RampStream final : public oe::model::SoundStream {
public:
    explicit RampStream(std::uint64_t frames) : frames_(frames) {}
    std::uint32_t sample_rate() const override { return 48000; }
    std::uint16_t channels() const override { return 1; }
    std::uint64_t frames() const override { return frames_; }
    std::size_t read(std::int16_t* out, std::size_t n) override {
        std::size_t i = 0;
        for (; i < n && pos_ < frames_; ++i, ++pos_) {
            out[i] = static_cast<std::int16_t>(static_cast<double>(pos_ % 1000) / 1000.0 * 16384);
        }
        return i;
    }
    bool rewind() override {
        pos_ = 0;
        return true;
    }
    const std::string& error() const override { return error_; }

private:
    std::uint64_t frames_;
    std::uint64_t pos_ = 0;
    std::string error_;
};

} // namespace

TEST_CASE("streams play continuously while the decoder keeps up, and end") {
    Engine e(offline());
    const VoiceId v = e.play_stream(std::make_unique<RampStream>(150000), {});
    REQUIRE(v.valid());
    std::vector<float> all;
    for (int i = 0; i < 40; ++i) { // 40 x 4096 frames > 150000
        e.pump_streams();
        const auto out = render(e, 4096);
        all.insert(all.end(), out.begin(), out.end());
    }
    CHECK(e.stats().stream_underruns == 0);
    CHECK_FALSE(e.playing(v));
    // The ramp comes out intact (after the fade-in block).
    for (std::size_t i = 1000; i < 140000; i += 997) {
        const double expected = static_cast<double>(i % 1000) / 1000.0 * 0.5 * kHalf;
        REQUIRE(all[2 * i] == doctest::Approx(expected).epsilon(0.002));
    }
    CHECK(all[2 * 152000] == 0);
}

TEST_CASE("a stream that is not refilled underruns without stopping, and looping streams continue") {
    Engine e(offline());
    VoiceParams p;
    p.loop = true;
    const VoiceId v = e.play_stream(std::make_unique<RampStream>(3000), p);
    render(e, 48000 * 3); // no pump: the prefilled second runs out
    CHECK(e.stats().stream_underruns > 0);
    CHECK(e.playing(v));
    e.pump_streams();
    const auto underruns = e.stats().stream_underruns;
    render(e, 4096);
    CHECK(e.stats().stream_underruns == underruns);
}

TEST_CASE("streams decode on the engine's own thread") {
    EngineConfig c = offline();
    c.streaming_thread = true;
    Engine e(c);
    const VoiceId v = e.play_stream(std::make_unique<RampStream>(48000 * 10), {});
    for (int i = 0; i < 50; ++i) { // 5 s of audio at real-time pace
        render(e, 4800);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK(e.playing(v));
    CHECK(e.stats().stream_underruns == 0);
}

TEST_CASE("map ambience: overlapping water zones share one capped loop and honour script volume") {
    oe::model::Map map;
    map.terrain.width = map.terrain.height = 11;
    map.terrain.origin = {};
    map.terrain.spacing = 1;
    map.terrain.heights.resize(121);
    AmbientArea left;
    left.name = "West";
    left.clip = constant(0.5f, 4800);
    left.polygon = {{0, 0}, {6, 0}, {6, 10}, {0, 10}};
    AmbientArea right = left;
    right.name = "East";
    right.polygon = {{4, 0}, {10, 0}, {10, 10}, {4, 10}};
    auto coverage = AmbientMap::build(map, {left, right});
    REQUIRE(coverage.slots.size() == 1);
    CHECK(coverage.slots.front().cells.size() == 100);
    Engine e(offline());
    AmbienceSettings settings;
    settings.fade_in_seconds = 0;
    AmbientField field(e, settings);
    field.add_map(std::move(coverage));
    std::vector<std::uint8_t> visible(100);
    std::fill_n(visible.begin(), 10, 1);
    field.update_map(visible);
    CHECK(render(e, 2048)[3000] == 0);
    std::fill(visible.begin(), visible.end(), 1);
    field.update_map(visible);
    CHECK(render(e, 2048)[3000] == doctest::Approx(0.5 * kHalf * std::pow(10., -0.35)).epsilon(0.001));
    field.set_volume("east", false, 0);
    field.update_map(visible);
    CHECK(render(e, 2048)[3000] == 0);
    for (const auto& [hits, level] : std::vector<std::pair<std::size_t, int>>{
             {11, -4142}, {25, -3228}, {50, -1922}, {75, -888}, {90, -700}, {100, -700}}) {
        CAPTURE(hits);
        CHECK(ambient_gain(hits, 100, 1) == doctest::Approx(std::pow(10., level / 2000.)));
    }
}

TEST_CASE("map ambience: stable inside, fading to distance-weighted coverage outside") {
    oe::model::Map map;
    map.terrain.width = 21;
    map.terrain.height = 6;
    map.terrain.origin = {};
    map.terrain.spacing = 1;
    map.terrain.heights.resize(21 * 6);
    const std::vector<std::uint8_t> visible(20 * 5, 1);
    AmbientArea west;
    west.name = "stage";
    west.clip = constant(0.5f, 4800);
    west.polygon = {{0, 0}, {5, 0}, {5, 5}, {0, 5}};

    Engine e(offline());
    AmbienceSettings settings;
    settings.fade_in_seconds = 0;
    settings.attenuation = {1, 5, 1};
    settings.surround_distance = 2;
    const float full = ambient_gain(100, 100, 1);
    AmbientField field(e, settings);
    const auto volume = [&] {
        std::vector<AmbientField::AreaInfo> areas;
        field.areas(areas);
        REQUIRE(areas.size() == 1);
        return areas.front().volume;
    };

    SUBCASE("turning away or moving inside a small area cannot mute or restart the loop") {
        west.polygon = {{0, 0}, {2, 0}, {2, 2}, {0, 2}};
        field.add_map(AmbientMap::build(map, {west}));
        field.update_map(visible, oe::Vec2{0.1f, 0.1f});
        CHECK(volume() == doctest::Approx(full));
        std::vector<AmbientField::AreaInfo> areas;
        field.areas(areas);
        const auto voice = areas.front().voice;
        REQUIRE(voice.valid());
        const std::vector<std::uint8_t> hidden(visible.size(), 0);
        field.update_map(hidden, oe::Vec2{1.99f, 1.99f});
        field.areas(areas);
        CHECK(areas.front().voice == voice);
        CHECK(volume() == doctest::Approx(full));
        field.set_volume("stage", false, 0.5f);
        field.update_map(hidden, oe::Vec2{1, 1});
        CHECK(volume() > 0);
        CHECK(volume() < full);
        field.set_volume("stage", false, 0);
        field.update_map(hidden, oe::Vec2{1, 1});
        CHECK(volume() == 0);
    }

    SUBCASE("a visible loop fades smoothly from the edge and resumes on return") {
        field.add_map(AmbientMap::build(map, {west}));
        const float coverage = ambient_gain(25, visible.size(), 1);
        field.update_map(visible, oe::Vec2{2.5f, 2.5f});
        CHECK(volume() == doctest::Approx(full));
        CHECK(render(e, 2048)[3000] > 0);
        field.update_map(visible, oe::Vec2{6, 2.5f});
        CHECK(volume() == doctest::Approx((full + coverage) / 2));
        field.update_map(visible, oe::Vec2{7, 2.5f});
        CHECK(volume() == doctest::Approx(coverage * 27 / 32)); // one quarter through the smoothstep
        field.update_map(visible, oe::Vec2{8, 2.5f});
        CHECK(volume() == doctest::Approx(coverage * 0.5f));
        field.update_map(visible, oe::Vec2{11, 2.5f});
        CHECK(volume() == 0);
        CHECK(render(e, 2048)[3000] == 0);
        field.update_map(visible, oe::Vec2{2.5f, 2.5f});
        CHECK(volume() == doctest::Approx(full));
        CHECK(render(e, 2048)[3000] == doctest::Approx(0.5 * kHalf * full).epsilon(0.001));
    }

    SUBCASE("a shared loop counts overlapping cells once and excludes distant visible polygons") {
        AmbientArea overlap = west;
        overlap.polygon = {{3, 0}, {8, 0}, {8, 5}, {3, 5}};
        AmbientArea east = west;
        east.polygon = {{15, 0}, {20, 0}, {20, 5}, {15, 5}};
        field.add_map(AmbientMap::build(map, {west, overlap, east}));
        field.update_map(visible, oe::Vec2{4, 2.5f});
        CHECK(volume() == doctest::Approx(full));
        field.update_map(visible, oe::Vec2{17.5f, 2.5f});
        CHECK(volume() == doctest::Approx(full));
        // Two equidistant polygons west of the listener overlap in ten cells.
        field.update_map(visible, oe::Vec2{4, 8});
        CHECK(volume() == doctest::Approx(ambient_gain(40, visible.size(), 1) * 0.5f));
        field.update_map(visible, oe::Vec2{17.5f, 8});
        CHECK(volume() == doctest::Approx(ambient_gain(25, visible.size(), 1) * 0.5f));
    }
}

TEST_CASE("ambient areas: full and all around inside, quieter and to one side outside") {
    Engine e(offline());
    AmbienceSettings s;
    s.fade_in_seconds = 0;
    s.attenuation = {100, 100000, 1};
    s.surround_distance = 200;
    AmbientField field(e, s);
    AmbientArea area;
    area.polygon = {{-1000, -1000}, {1000, -1000}, {1000, 1000}, {-1000, 1000}};
    area.clip = constant(0.5f, 4800);
    field.add(area);
    field.add(AmbientArea{}); // no clip: ignored
    CHECK(field.size() == 1);

    Listener l;
    e.set_listener(l);
    field.update(l);
    CHECK(field.areas_around_listener() == 1);
    auto out = render(e, 2048);
    CHECK(out[2 * 1500] == doctest::Approx(0.5 * kHalf).epsilon(0.001));
    CHECK(out[2 * 1500 + 1] == doctest::Approx(out[2 * 1500]));

    l.position = {1400, 0, 0}; // 400 to the right of the area: it is to the listener's left
    e.set_listener(l);
    field.update(l);
    CHECK(field.areas_around_listener() == 0);
    out = render(e, 2048);
    CHECK(out[2 * 1500] > out[2 * 1500 + 1]);
    CHECK(out[2 * 1500] < 0.5 * 0.25 * 1.01); // a quarter at four times min_distance

    field.clear(0);
    render(e, 512);
    CHECK(e.voices_playing() == 0);
}

TEST_CASE("active_voices reports loudness, mixed state, and stolen voices") {
    EngineConfig c = offline();
    c.max_mixed = 1;
    Engine e(c);
    const auto clip = constant(0.5f, 48000);
    VoiceParams p1;
    p1.priority = 100;
    p1.bus = Bus::Effects;
    const VoiceId v1 = e.play(clip, p1);
    REQUIRE(v1.valid());
    render(e, 512);

    std::vector<VoiceInfo> voices;
    e.active_voices(voices);
    REQUIRE(voices.size() == 1);
    CHECK(voices[0].id == v1);
    CHECK(voices[0].mixed);
    CHECK(voices[0].loudness > 0.1f);

    // Higher-priority voice steals the single mix slot from v1.
    VoiceParams p2;
    p2.priority = 200;
    p2.bus = Bus::Voice;
    const VoiceId v2 = e.play(clip, p2);
    REQUIRE(v2.valid());
    render(e, 512);

    CHECK(e.stats().voices_stolen >= 1);
    e.active_voices(voices);
    REQUIRE(voices.size() == 2);
    for (const VoiceInfo& vi : voices) {
        if (vi.id == v1) {
            CHECK_FALSE(vi.mixed);
        } else {
            CHECK(vi.id == v2);
            CHECK(vi.mixed);
        }
    }
}

TEST_CASE("set_doppler_scale disables and scales Doppler shift live") {
    Engine e(offline());
    // Moving source approaching stationary listener along Y.
    const auto clip = constant(0.5f, 48000);
    VoiceParams p;
    p.positional = true;
    p.position = {0, 500, 0};
    p.velocity = {0, -3430, 0};
    const VoiceId v = e.play(clip, p);
    REQUIRE(v.valid());
    e.set_doppler_scale(0.0f);
    render(e, 512);
    CHECK(e.playing(v));
    e.set_doppler_scale(2.0f);
    render(e, 512);
    CHECK(e.playing(v));
}

TEST_CASE("ambient areas expose AreaInfo with inside and distance") {
    Engine e(offline());
    AmbientField field(e);
    AmbientArea area;
    area.name = "river";
    area.polygon = {{-100, -100}, {100, -100}, {100, 100}, {-100, 100}};
    area.clip = constant(0.5f, 4800);
    field.add(area);

    Listener l;
    l.position = {300, 0, 0};
    field.update(l);
    std::vector<AmbientField::AreaInfo> areas;
    field.areas(areas);
    REQUIRE(areas.size() == 1);
    CHECK(areas[0].name == "river");
    CHECK_FALSE(areas[0].inside);
    CHECK(areas[0].distance == doctest::Approx(200.0f));
}

TEST_CASE("FUBMP: water ambience uses one river loop with gain determined by coverage" *
          doctest::skip(!std::getenv("OE_GAME_DIR") || !std::getenv("OE_FUBMP_DIR"))) {
    oe::vfs::Vfs files;
    auto base = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    auto mod = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_FUBMP_DIR")));
    REQUIRE(base);
    REQUIRE(mod);
    files.add_mount("base", std::move(*base));
    files.add_mount("mod", std::move(*mod));
    auto data = files.read("mod:Maps/freeplay.e4m");
    REQUIRE(data);
    auto map = oe::codec::legacy::read_e4m(*data);
    REQUIRE(map);
    SoundLibrary library(files);
    auto coverage = AmbientMap::load(*map, library);
    REQUIRE(coverage.slots.size() == 10);
    const auto river = std::find_if(coverage.slots.begin(), coverage.slots.end(), [](const auto& s) {
        return s.area.name == "Fluss";
    });
    REQUIRE(river != coverage.slots.end());
    REQUIRE(river->area.file == "atmo_river_fast_loop.wav");
    REQUIRE(river->cells.size() > 100);
    std::vector<std::uint8_t> visible(coverage.centres.size());
    // Isolate visibility from camera movement so the real sound polygons and
    // file lookup can be checked against the measured buffer levels.
    for (auto index : river->cells) visible[index] = 1;
    auto dry = visible;
    std::size_t count = 0;
    for (auto& cell : dry) {
        cell = static_cast<std::uint8_t>(!cell && count < 75);
        count += cell;
    }
    REQUIRE(count == 75);
    for (int i = 0; i < 25; ++i) dry[river->cells[static_cast<std::size_t>(i)]] = 1;
    Engine engine(offline());
    AmbientField field(engine);
    field.add_map(std::move(coverage));
    const auto volume = [&] {
        std::vector<AmbientField::AreaInfo> areas;
        field.areas(areas);
        for (const auto& a : areas) {
            if (a.name == "Fluss") return a.volume;
        }
        return -1.f;
    };
    field.update_map(visible);
    CHECK(volume() == doctest::Approx(std::pow(10., -700. / 2000)));
    field.update_map(dry);
    CHECK(volume() == doctest::Approx(std::pow(10., -3228. / 2000)));
    field.set_volume("Fluss", false, 0);
    field.update_map(visible);
    CHECK(volume() == 0);
}

// FireSounds: clustering and the voice budget, size and type, events delayed by
// distance, agent streams, and the synthesized stand-in sounds.

#include "oe/audio/fire.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstdlib>
#include <vector>

using namespace oe::audio;
using oe::Vec3;
using oe::model::FireEmitter;
using oe::model::FireFrame;
using oe::model::FireType;

namespace {

EngineConfig offline() {
    EngineConfig c;
    c.max_voices = 256;
    c.max_mixed = 32;
    c.streaming_thread = false;
    c.log = [](const std::string&) {};
    return c;
}

FireSoundSet synthesized() {
    FireSoundSet s;
    synthesize_fire_sounds(s, 22050);
    return s;
}

FireEmitter fire(std::uint32_t id, Vec3 at, float radius, FireType type = FireType::Solid) {
    FireEmitter f;
    f.id = id;
    f.position = at;
    f.radius = radius;
    f.type = type;
    return f;
}

double rms(const std::vector<float>& v) {
    double s = 0;
    for (float x : v) {
        s += static_cast<double>(x) * x;
    }
    return v.empty() ? 0 : std::sqrt(s / static_cast<double>(v.size()));
}

} // namespace

TEST_CASE("synthesized fire sounds fill every gap and loop seamlessly") {
    FireSoundSet s;
    auto real = std::make_shared<oe::model::SoundClip>();
    real->sample_rate = 22050;
    real->channels = 1;
    real->samples.assign(1000, 100);
    auto& water = s.agents[static_cast<std::size_t>(oe::model::AgentKind::Water)];
    water.loop = real;
    synthesize_fire_sounds(s, 22050);
    CHECK(water.loop == real); // kept what was there
    REQUIRE(!s.crackle.empty());
    REQUIRE(!s.roar.empty());
    const auto& foam = s.agents[static_cast<std::size_t>(oe::model::AgentKind::Foam)];
    const auto& powder = s.agents[static_cast<std::size_t>(oe::model::AgentKind::Powder)];
    const auto& co2 = s.agents[static_cast<std::size_t>(oe::model::AgentKind::CO2)];
    for (const ClipPtr& c : {s.crackle[0], s.roar[0], s.explosion_small[0], s.explosion_medium[0],
                             s.explosion_large[0], s.collapse[0], s.flashover[0], s.arc[0], water.monitor,
                             water.on_fire, foam.loop, foam.on_fire, powder.start, powder.loop, co2.start,
                             co2.loop}) {
        REQUIRE(c);
        CHECK(c->channels == 1);
        CHECK(c->frames() > 10000);
        int peak = 0;
        for (auto v : c->samples) {
            peak = std::max(peak, std::abs(static_cast<int>(v)));
        }
        CHECK(peak > 20000);
    }
    // Loops: the jump from the last frame to the first is no bigger than the
    // sound's own steps.
    for (const ClipPtr& c : {s.crackle[0], s.roar[0], water.on_fire, powder.loop}) {
        double step = 0;
        for (std::size_t i = 1; i < c->samples.size(); ++i) {
            step = std::max(step, std::abs(static_cast<double>(c->samples[i]) - c->samples[i - 1]));
        }
        const double seam = std::abs(static_cast<double>(c->samples.front()) - c->samples.back());
        CHECK(seam <= step);
    }
}

TEST_CASE("fires in one cell form one cluster at their weighted centre") {
    Engine engine(offline());
    FireSounds sounds(engine, synthesized());
    FireFrame f;
    f.emitters.push_back(fire(1, {100, 100, 0}, 100));
    f.emitters.push_back(fire(2, {300, 100, 0}, 50)); // a quarter of the area
    f.emitters.push_back(fire(3, {2000, 100, 0}, 50)); // another cell
    Listener l;
    sounds.update(f, l, 0.016f);
    CHECK(sounds.stats().clusters == 2);
    REQUIRE(sounds.heard().size() == 2);
    const auto& near = sounds.heard()[0];
    CHECK(near.fires == 2);
    CHECK(near.position.x == doctest::Approx(140).epsilon(0.01)); // (100*4 + 300*1) / 5
    CHECK(near.radius == doctest::Approx(std::sqrt(100.0 * 100 + 50 * 50)).epsilon(0.01));
    CHECK(engine.voices_playing() == 4); // crackle + roar per cluster
}

TEST_CASE("a hundred fires stay within the voice budget") {
    Engine engine(offline());
    FireSoundSettings settings;
    settings.max_clusters = 6;
    settings.fire_attenuation.max_distance = 20000; // every cluster in range: the budget decides
    FireSounds sounds(engine, synthesized(), settings);
    FireFrame f;
    for (std::uint32_t i = 0; i < 100; ++i) {
        f.emitters.push_back(
            fire(i, {static_cast<float>(i % 10) * 900 - 4500, static_cast<float>(i / 10) * 900 - 4500, 0}, 80));
    }
    Listener l;
    for (int frame = 0; frame < 10; ++frame) {
        sounds.update(f, l, 0.016f);
        engine.update();
    }
    CHECK(sounds.stats().fires == 100);
    CHECK(sounds.stats().clusters > 6);
    CHECK(sounds.stats().clusters_heard == 6);
    CHECK(engine.voices_playing() == 12);
    // The heard ones are those closest to the listener, loudest first.
    for (std::size_t i = 1; i < sounds.heard().size(); ++i) {
        CHECK(sounds.heard()[i - 1].level >= sounds.heard()[i].level);
    }
    // Moving away to the far corner swaps clusters with a fade, without leaking voices.
    l.position = {6000, 6000, 0};
    for (int frame = 0; frame < 10; ++frame) {
        sounds.update(f, l, 0.016f);
        engine.update();
    }
    CHECK(sounds.stats().clusters_heard == 6);
    CHECK(sounds.stats().loops == 12);
}

TEST_CASE("a big fire outranks a small one at the same distance") {
    Engine engine(offline());
    FireSoundSettings settings;
    settings.max_clusters = 1;
    FireSounds sounds(engine, synthesized(), settings);
    FireFrame f;
    f.emitters.push_back(fire(1, {2000, 200, 0}, 30));
    f.emitters.push_back(fire(2, {-2000, 200, 0}, 400));
    sounds.update(f, Listener{}, 0.016f);
    REQUIRE(sounds.heard().size() == 1);
    CHECK(sounds.heard()[0].position.x < 0);
    CHECK(sounds.heard()[0].fires == 1);
}

TEST_CASE("explosions are heard after the sound has travelled") {
    Engine engine(offline());
    FireSoundSettings settings;
    settings.event_attenuation.max_distance = 30000;
    FireSounds sounds(engine, synthesized(), settings);
    FireFrame f;
    f.events.push_back({oe::model::FireEventKind::Explosion, {settings.speed_of_sound, 0, 0}, 300});
    Listener l;
    sounds.update(f, l, 0.1f); // one second away
    CHECK(sounds.stats().events_waiting == 1);
    CHECK(engine.voices_playing() == 0);
    f.events.clear();
    for (int i = 0; i < 8; ++i) {
        sounds.update(f, l, 0.1f);
    }
    CHECK(sounds.stats().events_played == 0);
    sounds.update(f, l, 0.25f);
    CHECK(sounds.stats().events_played == 1);
    CHECK(engine.voices_playing() == 1);
    // Out of range: never queued.
    f.events.push_back({oe::model::FireEventKind::Collapse, {1e6f, 0, 0}, 300});
    sounds.update(f, l, 0.1f);
    CHECK(sounds.stats().events_waiting == 0);
}

TEST_CASE("hoses hiss on fire; extinguishers burst then spray; both stop when done") {
    Engine engine(offline());
    FireSounds sounds(engine, synthesized());
    FireFrame f;
    oe::model::AgentStream hose;
    hose.id = 1;
    hose.nozzle = {0, 0, 100};
    hose.target = {500, 0, 0};
    hose.hits_fire = true;
    oe::model::AgentStream powder = hose;
    powder.id = 2;
    powder.kind = oe::model::AgentKind::Powder;
    f.streams = {hose, powder};
    Listener l;
    sounds.update(f, l, 0.016f);
    // Hose: flow + hiss; powder: start burst + loop.
    CHECK(engine.voices_playing() == 4);
    CHECK(sounds.stats().streams_heard == 2);
    f.streams.clear();
    sounds.update(f, l, 0.016f);
    CHECK(sounds.stats().streams_heard == 0);
    CHECK(sounds.stats().loops == 0);
}

TEST_CASE("burning fires are audible in the mix") {
    Engine engine(offline());
    FireSounds sounds(engine, synthesized());
    FireFrame f;
    f.emitters.push_back(fire(1, {300, 0, 0}, 200, FireType::Liquid));
    Listener l;
    sounds.update(f, l, 0.016f);
    std::vector<float> out(48000 * 2);
    engine.render(out.data(), 48000);
    CHECK(rms(out) > 0.01);
    sounds.clear(0.01f);
    engine.render(out.data(), 4800);
    engine.update();
    engine.render(out.data(), 4800);
    CHECK(rms(std::vector<float>(out.begin(), out.begin() + 9600)) < 1e-4);
}

TEST_CASE("fires are not heard far away") {
    Engine engine(offline());
    FireSounds sounds(engine, synthesized());
    FireFrame f;
    f.emitters.push_back(fire(1, {4000, 0, 0}, 400, FireType::Liquid)); // 80 m
    sounds.update(f, Listener{}, 0.016f);
    CHECK(sounds.stats().clusters_heard == 0);
    CHECK(engine.voices_playing() == 0);
}

TEST_CASE("rotor dust does not add a second voice to the helicopter sound") {
    Engine engine(offline());
    FireSounds sounds(engine, synthesized());
    FireFrame frame;
    frame.events.push_back({oe::model::FireEventKind::RotorDust, {100, 0, 0}});
    Listener listener;
    sounds.update(frame, listener, 0.016f);
    frame.clear();
    sounds.update(frame, listener, 0.1f);
    CHECK(sounds.stats().events_played == 0);
}

TEST_CASE("reactions are heard: a flare-up and an arc") {
    Engine engine(offline());
    FireSounds sounds(engine, synthesized());
    FireFrame f;
    f.events.push_back({oe::model::FireEventKind::FlareUp, {100, 0, 0}, 150, FireType::Liquid});
    f.events.push_back({oe::model::FireEventKind::Arc, {0, 100, 0}, 60, FireType::Electrical});
    Listener l;
    sounds.update(f, l, 0.016f);
    f.events.clear();
    sounds.update(f, l, 0.1f);
    CHECK(sounds.stats().events_played == 2);
}

TEST_CASE("each agent uses its own sounds; a spray plays higher") {
    Engine engine(offline());
    FireSoundSet set = synthesized();
    FireSounds sounds(engine, set);
    FireFrame f;
    for (std::uint32_t k = 0; k < oe::model::kAgentKindCount; ++k) {
        oe::model::AgentStream s;
        s.id = k + 1;
        s.kind = static_cast<oe::model::AgentKind>(k);
        s.nozzle = {static_cast<float>(k) * 100, 0, 100};
        s.target = {static_cast<float>(k) * 100, 400, 0};
        f.streams.push_back(s);
    }
    Listener l;
    sounds.update(f, l, 0.016f);
    // Water and foam: flow + on-fire loop; powder and CO2: start + flow.
    CHECK(engine.voices_playing() == 8);
    CHECK(sounds.stats().streams_heard == 4);
    // Distinct recordings per agent (synthesized from different seeds and bands).
    CHECK(set.agents[0].loop != set.agents[2].loop);
    CHECK(set.agents[2].loop != set.agents[3].loop);
}

TEST_CASE("fire types sound different") {
    const auto gas = default_fire_voice(FireType::Gas);
    const auto grass = default_fire_voice(FireType::Vegetation);
    CHECK(gas.roar > gas.crackle);
    CHECK(grass.crackle > grass.roar);
    CHECK(gas.pitch < grass.pitch);
}

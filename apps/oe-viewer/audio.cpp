// --audio: the map's ambient sound areas, heard from the camera.
//
// Legacy lookup rule (kept here until an assets layer exists): a map Sound
// entity names a file in Audio/Ambient/, the mod's own first, then the base
// game's (docs/formats/audio.md). The fire sounds are the files the original
// engine names itself (docs/formats/fire-sounds.md); synthesized stand-ins fill
// in for missing ones.

#include "audio.hpp"

#include "oe/audio/ambience.hpp"
#include "oe/render/culling.hpp"
#include "oe/audio/engine.hpp"
#include "oe/audio/fire.hpp"
#include "oe/audio/library.hpp"
#include "oe/audio/music.hpp"
#include "oe/server/map_source.hpp"
#include "oe/codec/legacy/soundtracks.hpp"
#include "oe/drivers/audio_device.hpp"
#include "oe/audio/thunder.hpp"
#include "oe/audio/combat.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace oe::viewer {
namespace {

class Impl final : public ViewerAudio {
public:
    Impl(const vfs::Vfs& vfs, const std::filesystem::path& engine_data, audio::EngineConfig config = {})
        : vfs_(vfs), engine_(std::move(config)), library_(vfs), field_(engine_) {
        if (!engine_data.empty()) {
            if (auto mount = vfs::DirectoryMount::open(engine_data)) {
                engine_vfs_ = std::make_unique<vfs::Vfs>();
                engine_vfs_->add_mount("engine", std::move(*mount));
                engine_library_ = std::make_unique<audio::SoundLibrary>(*engine_vfs_);
            }
        }
        std::vector<model::Soundtrack> soundtracks;
        if (const auto bytes = vfs.read("Audio/Soundtracks/soundtracks.xml")) {
            if (auto read = codec::legacy::read_soundtracks(*bytes)) {
                soundtracks = std::move(*read);
            }
        }
        music_ = std::make_unique<audio::MusicPlayer>(
            engine_, [this](std::string_view file) { return library_.stream(file); }, std::move(soundtracks));
    }

    ~Impl() override {
        if (loader_.joinable()) {
            loader_.join();
        }
        if (fire_) {
            const auto& f = fire_->stats();
            std::fprintf(stderr,
                         "audio: fire: %u fires in %u clusters, %u heard, %llu events played; update %.1f us per "
                         "frame\n",
                         f.fires, f.clusters, f.clusters_heard, static_cast<unsigned long long>(f.events_played),
                         fire_updates_ ? static_cast<double>(fire_ns_) / 1e3 / static_cast<double>(fire_updates_) : 0.0);
        }
        device_.reset(); // no more callbacks into the engine
        const auto s = engine_.stats();
        if (s.frames_rendered > 0) {
            const double seconds = static_cast<double>(s.frames_rendered) / engine_.sample_rate();
            std::fprintf(stderr, "audio: %.1f s played, mixer %.2f%% of one core, at most %u voices mixed of %u\n",
                         seconds, 100.0 * static_cast<double>(s.render_ns) / 1e9 / seconds, s.peak_mixed, s.voices);
        }
    }

    bool open() {
        auto device = drivers::AudioDevice::open(
            {engine_.sample_rate(), 512}, [this](float* out, std::size_t frames) { engine_.render(out, frames); });
        if (!device) {
            std::fprintf(stderr, "audio: no audio device: %s\n", device.error().message.c_str());
            return false;
        }
        device_ = std::move(*device);
        std::fprintf(stderr, "audio: playing on %s\n", device_->name().c_str());
        return true;
    }

    // The original's fire, explosion, collapse and extinguishing sounds.
    audio::FireSoundSet load_fire_sounds() {
        audio::FireSoundSet set;
        auto add = [this](std::vector<audio::ClipPtr>& to, const char* path) {
            if (auto c = library_.clip(path)) {
                to.push_back(std::move(c));
            }
        };
        // Fire01 is a small bright crackle; Fire02 and 03 are large roaring fires.
        add(set.crackle, "mod:Audio/Ambient/Fire01.wav");
        add(set.roar, "mod:Audio/Ambient/Fire02.wav");
        add(set.roar, "mod:Audio/Ambient/Fire03.wav");
        // Sizes as the missions name them: small 01, medium 04, great 05.
        add(set.explosion_small, "mod:Audio/FX/destruction/Explosion01.wav");
        add(set.explosion_small, "mod:Audio/FX/destruction/Explosion02.wav");
        add(set.explosion_medium, "mod:Audio/FX/destruction/explosion03.wav");
        add(set.explosion_medium, "mod:Audio/FX/destruction/explosion04.wav");
        add(set.explosion_large, "mod:Audio/FX/destruction/Explosion05.wav");
        add(set.explosion_large, "mod:Audio/FX/destruction/Explosion06.wav");
        add(set.collapse, "mod:Audio/FX/destruction/mission_building_breakdown.wav");
        add(set.collapse, "mod:Audio/FX/destruction/mission_building_breakdown2.wav");
        add(set.flashover, "mod:Audio/FX/destruction/molotov01.wav");
        add(set.arc, "mod:Audio/FX/misc/electricity01.wav");
        // The original has water sounds and one extinguisher pair (no foam, powder or
        // CO2 of their own): foam reuses water lower, CO2 the extinguisher higher.
        auto& water = set.agents[static_cast<std::size_t>(model::AgentKind::Water)];
        water.loop = library_.clip("mod:Audio/FX/equipment/Hose01.wav");
        water.monitor = library_.clip("mod:Audio/FX/Vehicles/extinguish03.wav");
        water.on_fire = library_.clip("mod:Audio/FX/Vehicles/extinguish01.wav"); // a bright hiss
        auto& foam = set.agents[static_cast<std::size_t>(model::AgentKind::Foam)];
        foam = water;
        foam.pitch = 0.88f;
        foam.on_fire_volume = 0.4f;
        auto& powder = set.agents[static_cast<std::size_t>(model::AgentKind::Powder)];
        powder.start = library_.clip("mod:Audio/FX/equipment/fireextinguisher01.wav");
        powder.loop = library_.clip("mod:Audio/FX/equipment/fireextinguisher02.wav");
        powder.on_fire_volume = 0;
        auto& co2 = set.agents[static_cast<std::size_t>(model::AgentKind::CO2)];
        co2 = powder;
        co2.pitch = 1.2f;
        audio::synthesize_fire_sounds(set);
        return set;
    }

    void load(const vfs::Vfs& vfs, const std::string& map_path) {
        loader_ = std::thread([this, &vfs, map_path] { load_now(vfs, map_path); });
    }

    void load_now(const vfs::Vfs& vfs, const std::string& map_path) {
        {
            auto fire = load_fire_sounds();
            std::lock_guard lock(mutex_);
            fire_set_ = std::move(fire);
            fire_ready_ = true;
        }
        {
            // Thunder: the game's and mods' own files first, then the engine's (D-123).
            auto thunder = audio::load_thunder_sounds(vfs_, library_, engine_vfs_.get(), engine_library_.get());
            std::lock_guard lock(mutex_);
            thunder_set_ = std::move(thunder);
            thunder_ready_ = true;
        }
        {
            // Shots, impacts, fist fights: the game's and mods' files first, then the engine's,
            // then stand-ins (docs/presentation.md "Combat").
            auto combat = audio::load_combat_sounds(vfs_, library_, engine_vfs_.get(), engine_library_.get());
            std::lock_guard lock(mutex_);
            combat_set_ = std::move(combat);
            combat_ready_ = true;
        }
        auto map = server::read_map(vfs, map_path);
        if (!map) {
            return;
        }
        auto coverage = audio::AmbientMap::load(*map, library_);
        const auto st = library_.stats();
        std::fprintf(stderr,
                     "audio: %zu distinct map loops, %zu missing or broken files, %zu decoded (%.1f MB)\n",
                     coverage.slots.size(), st.failed, st.clips, static_cast<double>(st.bytes) / 1e6);
        std::lock_guard lock(mutex_);
        pending_ = std::move(coverage);
        ready_ = true;
    }

    // Starts using what has been loaded since the last call.
    void take_loaded() {
        std::lock_guard lock(mutex_);
        if (fire_ready_) {
            fire_ = std::make_unique<audio::FireSounds>(engine_, std::move(fire_set_));
            fire_ready_ = false;
        }
        if (thunder_ready_) {
            thunder_ = std::make_unique<audio::ThunderSounds>(engine_, std::move(thunder_set_));
            thunder_ready_ = false;
        }
        if (combat_ready_) {
            combat_ = std::make_unique<audio::CombatSounds>(engine_, std::move(combat_set_));
            combat_ready_ = false;
        }
        if (ready_) {
            field_.add_map(std::move(pending_));
            visible_.resize(field_.map_cells().size());
            last_view_.reset();
            ready_ = false;
        }
    }

    void render(std::span<float> stereo) override {
        std::fill(stereo.begin(), stereo.end(), 0.0f);
        if (device_) {
            return;
        }
        const std::size_t frames = stereo.size() / 2;
        for (std::size_t done = 0; done < frames;) {
            const std::size_t n = std::min<std::size_t>(frames - done, 4096); // less than a stream holds
            engine_.pump_streams();
            engine_.render(stereo.data() + 2 * done, n);
            done += n;
        }
    }

    void set_rate(float rate) override {
        const float to = std::clamp(rate, 0.25f, 2.0f);
        if (to == rate_) {
            return;
        }
        rate_ = to;
        for (const auto bus : {audio::Bus::Effects, audio::Bus::Ambience, audio::Bus::Voice}) {
            engine_.set_bus_rate(bus, to);
        }
    }

    void restart() override {
        scripted_.clear();
        if (fire_) {
            fire_->clear(0.02f);
        }
        if (thunder_) {
            thunder_->clear();
        }
        if (combat_) {
            combat_->clear();
        }
        std::vector<audio::VoiceInfo> voices;
        engine_.active_voices(voices);
        for (const audio::VoiceInfo& v : voices) {
            if (!v.params.loop && v.params.bus != audio::Bus::Music && v.params.bus != audio::Bus::Interface) {
                engine_.stop(v.id);
            }
        }
    }

    void script_sounds(const GameLink::View& view, bool paused,
                       std::span<const audio::ScriptSoundState> extra) override {
        if (!view.latest) {
            return;
        }
        const sim::Snapshot& latest = *view.latest;
        if (script_audio_.ambient != latest.script_audio.ambient) volume_changed_ = true;
        script_audio_ = latest.script_audio;
        for (const model::AmbientVolume& v : script_audio_.ambient) {
            field_.set_volume(v.name, v.by_file, v.volume);
        }
        const sim::Snapshot& previous = view.previous ? *view.previous : latest;
        const auto between = static_cast<float>(latest.time - previous.time);
        sound_states_.clear();
        for (const sim::ScriptSound& s : latest.sounds) {
            audio::ScriptSoundState out;
            out.id = s.id;
            out.path = s.path;
            if (s.path.find("/Audio/FX/voices/") != std::string::npos) out.bus = audio::Bus::Voice;
            out.position = s.position;
            out.positional = s.positional;
            out.loop = s.loop;
            out.volume = s.volume;
            // Where it was a tick ago: its object's place, or the sound's own.
            const Vec3* from = nullptr;
            const Vec3* to = nullptr;
            const sim::ObjectState* a = s.object ? previous.find(s.object) : nullptr;
            const sim::ObjectState* b = s.object ? latest.find(s.object) : nullptr;
            if (a && b) {
                from = &a->position;
                to = &b->position;
            } else if (!s.object) {
                const auto it = std::find_if(previous.sounds.begin(), previous.sounds.end(),
                                             [&](const sim::ScriptSound& p) { return p.id == s.id; });
                if (it != previous.sounds.end()) {
                    from = &it->position;
                    to = &s.position;
                }
            }
            if (from && to && between > 0) {
                // Some mods move a hidden siren helper every few ticks. Its jumps
                // are not the vehicle's velocity and would pulse the pitch.
                const bool helper = a && b && ((a->flags | b->flags) & sim::kHidden);
                out.follow(*from, *to, view.alpha, between, !helper);
            }
            sound_states_.push_back(out);
        }
        sound_states_.insert(sound_states_.end(), extra.begin(), extra.end());
        scripted_.update(sound_states_, paused || latest.game_speed <= 0);
    }
    const audio::ScriptSoundPlayer& script_sound_player() const override { return scripted_; }

    void update(const render::Camera& camera, const model::FireFrame* fire, float dt, float aspect,
                bool from_camera) override {
        take_loaded();
        // The listener hovers above the point the camera looks at, rising as the
        // camera zooms out, so a map overview sounds farther away than a close-up.
        const Vec3 eye = camera.eye();
        const Vec3 t = camera.pivot;
        Vec3 dir{t.x - eye.x, t.y - eye.y, t.z - eye.z};
        const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        const float lift = std::min(camera.distance * 0.25f, 2000.0f);
        audio::Listener l;
        if (from_camera) {
            l.position = eye;
            l.forward = camera.forward();
            l.up = camera.up();
        } else if (len > 1e-3f) {
            l.position = {t.x - dir.x / len * lift, t.y - dir.y / len * lift, t.z - dir.z / len * lift};
            l.forward = {dir.x / len, dir.y / len, dir.z / len};
        } else {
            l.position = t;
        }
        // No listener velocity: camera jumps would make every sound warble (Doppler).
        last_listener_ = l;
        engine_.set_listener(l);
        // The script can change the multiplier even while the camera stands still.
        if (!visible_.empty()) {
            if (!last_view_ || camera != *last_view_ || aspect != last_aspect_) {
                using namespace render;
                const auto f = frustum_from(camera.projection(aspect) * camera.view());
                const auto cells = field_.map_cells();
                std::transform(cells.begin(), cells.end(), visible_.begin(),
                               [&](Vec3 p) { return sphere_visible(f, p, 0); });
                last_view_ = camera;
                last_aspect_ = aspect;
                volume_changed_ = true;
            }
            if (volume_changed_ || from_camera != last_from_camera_) {
                const Vec3 focus = from_camera ? eye : t;
                field_.update_map(visible_, Vec2{focus.x, focus.y});
                last_from_camera_ = from_camera;
                volume_changed_ = false;
            }
        }
        field_.update(l);
        if (fire_) {
            const auto t0 = std::chrono::steady_clock::now();
            fire_->update(fire ? *fire : no_fire_, l, dt);
            fire_ns_ += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            ++fire_updates_;
        }
        if (thunder_) {
            thunder_->update(dt);
        }
        if (combat_) {
            combat_->update(dt);
        }
        engine_.update();
        music_->update(script_audio_, dt);
    }

    void thunder(Vec3 position, float distance, float loudness, std::uint32_t seed, float delay) override {
        if (thunder_) {
            thunder_->strike(position, distance, loudness, seed, delay);
        }
    }
    const audio::ThunderSounds* thunder_sounds() const override { return thunder_.get(); }

    void combat(std::span<const audio::CombatCue> cues) override {
        if (combat_ && !cues.empty()) {
            combat_->play(cues, last_listener_);
        }
    }
    const audio::CombatSounds* combat_sounds() const override { return combat_.get(); }

    std::string device_name() const override { return device_ ? device_->name() : "none"; }
    std::uint32_t device_sample_rate() const override { return device_ ? device_->device_sample_rate() : 0; }
    std::uint32_t device_buffer_frames() const override { return device_ ? device_->device_buffer_frames() : 0; }
    audio::Listener last_listener() const override { return last_listener_; }

    float master_volume() const override { return master_volume_; }
    void set_master_volume(float volume) override {
        master_volume_ = std::max(0.0f, volume);
        engine_.set_master_volume(master_muted_ ? 0.0f : master_volume_);
    }
    bool master_muted() const override { return master_muted_; }
    void set_master_muted(bool muted) override {
        master_muted_ = muted;
        engine_.set_master_volume(master_muted_ ? 0.0f : master_volume_);
    }

    float bus_volume(audio::Bus bus) const override {
        const auto idx = static_cast<std::size_t>(bus);
        return idx < audio::kBusCount ? bus_volumes_[idx] : 1.0f;
    }
    void set_bus_volume(audio::Bus bus, float volume) override {
        const auto idx = static_cast<std::size_t>(bus);
        if (idx >= audio::kBusCount) {
            return;
        }
        bus_volumes_[idx] = std::max(0.0f, volume);
        engine_.set_bus_volume(bus, bus_muted_[idx] ? 0.0f : bus_volumes_[idx]);
    }
    bool bus_muted(audio::Bus bus) const override {
        const auto idx = static_cast<std::size_t>(bus);
        return idx < audio::kBusCount ? bus_muted_[idx] : false;
    }
    void set_bus_muted(audio::Bus bus, bool muted) override {
        const auto idx = static_cast<std::size_t>(bus);
        if (idx >= audio::kBusCount) {
            return;
        }
        bus_muted_[idx] = muted;
        engine_.set_bus_volume(bus, bus_muted_[idx] ? 0.0f : bus_volumes_[idx]);
    }

    bool doppler_enabled() const override { return doppler_enabled_; }
    void set_doppler_enabled(bool enabled) override {
        doppler_enabled_ = enabled;
        engine_.set_doppler_scale(doppler_enabled_ ? doppler_scale_ : 0.0f);
    }
    float doppler_scale() const override { return doppler_scale_; }
    void set_doppler_scale(float scale) override {
        doppler_scale_ = std::max(0.0f, scale);
        engine_.set_doppler_scale(doppler_enabled_ ? doppler_scale_ : 0.0f);
    }

    audio::Engine& engine() override { return engine_; }
    const audio::Engine& engine() const override { return engine_; }
    audio::AmbientField& ambience() override { return field_; }
    const audio::AmbientField& ambience() const override { return field_; }
    audio::FireSounds* fire_sounds() override { return fire_.get(); }
    double fire_update_us() const override {
        return fire_updates_ ? static_cast<double>(fire_ns_) / 1e3 / static_cast<double>(fire_updates_) : 0.0;
    }
    const audio::SoundLibrary& library() const override { return library_; }

private:
    const vfs::Vfs& vfs_;
    std::unique_ptr<vfs::Vfs> engine_vfs_;                     // the engine's data folder, if there is one
    audio::Engine engine_;
    audio::SoundLibrary library_;
    std::unique_ptr<audio::SoundLibrary> engine_library_;      // over engine_vfs_
    audio::AmbientField field_;
    audio::ScriptSoundPlayer scripted_{engine_, library_}; // after both: destroyed before them
    std::vector<audio::ScriptSoundState> sound_states_;    // reused every frame
    model::ScriptAudio script_audio_;                      // as the last view had it
    std::unique_ptr<audio::MusicPlayer> music_;            // after engine_ and library_
    std::unique_ptr<drivers::AudioDevice> device_;
    std::thread loader_;
    std::mutex mutex_;
    audio::AmbientMap pending_;
    std::vector<std::uint8_t> visible_;
    std::optional<render::Camera> last_view_;
    bool last_from_camera_ = false;
    float last_aspect_ = 0;
    bool volume_changed_ = false;
    bool ready_ = false;
    audio::FireSoundSet fire_set_;
    bool fire_ready_ = false;
    std::unique_ptr<audio::FireSounds> fire_; // declared after engine_: destroyed before it
    audio::ThunderSoundSet thunder_set_;
    bool thunder_ready_ = false;
    std::unique_ptr<audio::ThunderSounds> thunder_;
    audio::CombatSoundSet combat_set_;
    bool combat_ready_ = false;
    std::unique_ptr<audio::CombatSounds> combat_; // declared after engine_: destroyed before it
    model::FireFrame no_fire_;
    std::uint64_t fire_ns_ = 0, fire_updates_ = 0;
    audio::Listener last_listener_;
    float master_volume_ = 1.0f;
    bool master_muted_ = false;
    float rate_ = 1; // set_rate()
    std::array<float, audio::kBusCount> bus_volumes_{1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    std::array<bool, audio::kBusCount> bus_muted_{};
    bool doppler_enabled_ = true;
    float doppler_scale_ = 1.0f;
};

} // namespace

std::unique_ptr<ViewerAudio> ViewerAudio::start(const vfs::Vfs& vfs, const std::string& map_path,
                                                const std::filesystem::path& engine_data) {
    auto audio = std::make_unique<Impl>(vfs, engine_data);
    if (!audio->open()) {
        return nullptr;
    }
    audio->load(vfs, map_path);
    return audio;
}

std::unique_ptr<ViewerAudio> ViewerAudio::offline(const vfs::Vfs& vfs, const std::string& map_path,
                                                  const std::filesystem::path& engine_data) {
    audio::EngineConfig config;
    config.streaming_thread = false;
    auto audio = std::make_unique<Impl>(vfs, engine_data, std::move(config));
    audio->load_now(vfs, map_path);
    audio->take_loaded(); // now, so that the first frame's cues are heard
    return audio;
}

} // namespace oe::viewer

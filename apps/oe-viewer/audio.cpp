// --audio: the map's ambient sound areas, heard from the camera.
//
// Legacy lookup rule (kept here until an assets layer exists): a map Sound
// entity names a file in Audio/Ambient/, the mod's own first, then the base
// game's (docs/formats/audio.md). The fire sounds are the files the original
// engine names itself (docs/formats/fire-sounds.md); synthesized stand-ins fill
// in for missing ones.

#include "audio.hpp"

#include "oe/audio/ambience.hpp"
#include "oe/audio/engine.hpp"
#include "oe/audio/fire.hpp"
#include "oe/audio/library.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/drivers/audio_device.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

namespace oe::viewer {
namespace {

class Impl final : public ViewerAudio {
public:
    explicit Impl(const vfs::Vfs& vfs) : library_(vfs), field_(engine_) {}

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
        loader_ = std::thread([this, &vfs, map_path] {
            {
                auto fire = load_fire_sounds();
                std::lock_guard lock(mutex_);
                fire_set_ = std::move(fire);
                fire_ready_ = true;
            }
            auto bytes = vfs.read(map_path);
            if (!bytes) {
                return;
            }
            auto map = codec::legacy::read_e4m(*bytes);
            if (!map) {
                return;
            }
            std::vector<audio::AmbientArea> areas;
            std::size_t entities = 0, unnamed = 0;
            for (const auto& e : map->entities) {
                if (e.kind != model::MapEntityKind::Sound) {
                    continue;
                }
                ++entities;
                if (e.reference.empty() || !e.area) {
                    ++unnamed;
                    continue;
                }
                audio::AmbientArea a;
                a.name = e.name;
                float z = 0;
                for (const Vec3& p : e.area->points) {
                    a.polygon.push_back({p.x, p.y});
                    z += p.z;
                }
                a.height = e.area->points.empty() ? 0 : z / static_cast<float>(e.area->points.size());
                a.clip = library_.clip("mod:Audio/Ambient/" + e.reference); // null if missing: logged once
                if (a.clip) {
                    areas.push_back(std::move(a));
                }
            }
            const auto st = library_.stats();
            std::fprintf(stderr,
                         "audio: %zu sound areas in the map, %zu playing (%zu without a sound name, %zu files "
                         "missing or broken), %zu sounds decoded (%.1f MB)\n",
                         entities, areas.size(), unnamed, st.failed, st.clips, static_cast<double>(st.bytes) / 1e6);
            std::lock_guard lock(mutex_);
            pending_ = std::move(areas);
            ready_ = true;
        });
    }

    void update(const render::OrbitCamera& camera, const model::FireFrame* fire, float dt) override {
        {
            std::lock_guard lock(mutex_);
            if (fire_ready_) {
                fire_ = std::make_unique<audio::FireSounds>(engine_, std::move(fire_set_));
                fire_ready_ = false;
            }
            if (ready_) {
                for (auto& a : pending_) {
                    field_.add(std::move(a));
                }
                pending_.clear();
                ready_ = false;
            }
        }
        // The listener hovers above the point the camera looks at, rising as the
        // camera zooms out, so a map overview sounds farther away than a close-up.
        const Vec3 eye = camera.eye();
        const Vec3 t = camera.target;
        Vec3 dir{t.x - eye.x, t.y - eye.y, t.z - eye.z};
        const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        const float lift = std::min(camera.distance * 0.25f, 2000.0f);
        audio::Listener l;
        if (len > 1e-3f) {
            l.position = {t.x - dir.x / len * lift, t.y - dir.y / len * lift, t.z - dir.z / len * lift};
            l.forward = {dir.x / len, dir.y / len, dir.z / len};
        } else {
            l.position = t;
        }
        // No listener velocity: camera jumps would make every sound warble (Doppler).
        engine_.set_listener(l);
        field_.update(l);
        if (fire_) {
            const auto t0 = std::chrono::steady_clock::now();
            fire_->update(fire ? *fire : no_fire_, l, dt);
            fire_ns_ += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            ++fire_updates_;
        }
        engine_.update();
    }

private:
    audio::Engine engine_;
    audio::SoundLibrary library_;
    audio::AmbientField field_;
    std::unique_ptr<drivers::AudioDevice> device_;
    std::thread loader_;
    std::mutex mutex_;
    std::vector<audio::AmbientArea> pending_;
    bool ready_ = false;
    audio::FireSoundSet fire_set_;
    bool fire_ready_ = false;
    std::unique_ptr<audio::FireSounds> fire_; // declared after engine_: destroyed before it
    model::FireFrame no_fire_;
    std::uint64_t fire_ns_ = 0, fire_updates_ = 0;
};

} // namespace

std::unique_ptr<ViewerAudio> ViewerAudio::start(const vfs::Vfs& vfs, const std::string& map_path) {
    auto audio = std::make_unique<Impl>(vfs);
    if (!audio->open()) {
        return nullptr;
    }
    audio->load(vfs, map_path);
    return audio;
}

} // namespace oe::viewer

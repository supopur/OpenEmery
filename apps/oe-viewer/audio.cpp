// --audio: the map's ambient sound areas, heard from the camera.
//
// Legacy lookup rule (kept here until an assets layer exists): a map Sound
// entity names a file in Audio/Ambient/, the mod's own first, then the base
// game's (docs/formats/audio.md).

#include "audio.hpp"

#include "oe/audio/ambience.hpp"
#include "oe/audio/engine.hpp"
#include "oe/audio/library.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/drivers/audio_device.hpp"

#include <algorithm>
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

    void load(const vfs::Vfs& vfs, const std::string& map_path) {
        loader_ = std::thread([this, &vfs, map_path] {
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

    void update(const render::OrbitCamera& camera) override {
        {
            std::lock_guard lock(mutex_);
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

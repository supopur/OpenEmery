#include "oe/sim/runner.hpp"

#include "oe/sim/vec.hpp"

#include <algorithm>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace oe::sim {

using Clock = std::chrono::steady_clock;

namespace {
// The simulation thread runs the mods' scripts, and CINT recurses deeply: a KH dispatch
// overflowed the 512 KB macOS gives a secondary thread. std::thread cannot choose the size.
constexpr std::size_t kStackBytes = 16 * 1024 * 1024;
} // namespace

struct SimRunner::Worker {
#if defined(_WIN32)
    HANDLE handle = nullptr;
#else
    pthread_t handle{};
#endif
};

SimRunner::SimRunner(std::unique_ptr<Simulation> simulation) : sim_(std::move(simulation)) {
    latest_ = std::make_shared<Snapshot>();
    sim_->write_snapshot(*latest_);
    previous_ = latest_;
    latest_time_ = Clock::now();
}

SimRunner::~SimRunner() {
    stop();
}

void SimRunner::start() {
    if (running_.exchange(true)) {
        return;
    }
    auto worker = std::make_unique<Worker>();
#if defined(_WIN32)
    const auto entry = [](void* self) -> unsigned {
        static_cast<SimRunner*>(self)->run();
        return 0;
    };
    worker->handle = reinterpret_cast<HANDLE>(::_beginthreadex(
        nullptr, static_cast<unsigned>(kStackBytes), entry, this, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    const bool started = worker->handle != nullptr;
#else
    const auto entry = [](void* self) -> void* {
        static_cast<SimRunner*>(self)->run();
        return nullptr;
    };
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, kStackBytes);
    const bool started = pthread_create(&worker->handle, &attributes, entry, this) == 0;
    pthread_attr_destroy(&attributes);
#endif
    if (started) {
        worker_ = std::move(worker);
    } else {
        running_ = false;
    }
}

void SimRunner::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    wake_.notify_all();
    if (worker_) {
#if defined(_WIN32)
        ::WaitForSingleObject(worker_->handle, INFINITE);
        ::CloseHandle(worker_->handle);
#else
        pthread_join(worker_->handle, nullptr);
#endif
        worker_.reset();
    }
}

void SimRunner::submit(CommandMessage message) {
    std::lock_guard lock(mutex_);
    inbox_.push_back({std::move(message), {}});
}

void SimRunner::post(std::function<void(Simulation&)> task) {
    std::lock_guard lock(mutex_);
    inbox_.push_back({{}, std::move(task)});
}

SimRunner::View SimRunner::view() const {
    std::lock_guard lock(mutex_);
    View v;
    v.previous = previous_;
    v.latest = latest_;
    const float speed = game_speed_.load();
    const double period = static_cast<double>(sim_->dt()) / (time_scale_.load() * std::max(speed, 0.01f));
    const double since = std::chrono::duration<double>(Clock::now() - latest_time_).count();
    v.alpha = paused_.load() || speed <= 0 ? 1.0f : static_cast<float>(std::clamp(since / period, 0.0, 1.0));
    return v;
}

TickStats SimRunner::last_stats() const {
    std::lock_guard lock(mutex_);
    return stats_;
}

std::shared_ptr<Snapshot> SimRunner::free_snapshot() {
    // A pooled snapshot nobody else holds (not the latest two, not a reader's copy).
    for (auto& s : pool_) {
        if (s.use_count() == 1) {
            return s;
        }
    }
    pool_.push_back(std::make_shared<Snapshot>());
    return pool_.back();
}

void SimRunner::run() {
    std::vector<Inbox> commands;
    auto next = Clock::now();
    while (running_.load()) {
        bool stepping = false;
        if (paused_.load()) {
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock, std::chrono::milliseconds(10), [this] {
                return !running_.load() || !paused_.load() || step_requests_.load() > 0;
            });
            if (!running_.load()) {
                break;
            }
            if (paused_.load()) {
                std::uint32_t s = step_requests_.load();
                if (s > 0 && step_requests_.compare_exchange_strong(s, s - 1)) {
                    stepping = true;
                } else {
                    next = Clock::now();
                    continue;
                }
            }
        }
        // Game speed 0 (paused in game) still ticks at the normal rate so commands apply.
        const float speed = game_speed_.load();
        const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(
            static_cast<double>(sim_->dt()) / (time_scale_.load() * (speed > 0 ? speed : 1.0f))));
        {
            std::unique_lock lock(mutex_);
            if (!stepping) {
                wake_.wait_until(lock, next, [this] { return !running_.load(); });
                if (!running_.load()) {
                    break;
                }
            }
            commands.swap(inbox_);
        }
        for (auto& c : commands) {
            if (c.task) {
                c.task(*sim_);
            } else {
                sim_->submit(std::move(c.message));
            }
        }
        commands.clear();
        sim_->watch(ObjectId{watched_.load()});
        if (fire_params_requested_.exchange(false)) {
            sim_->request_fire_params();
        }
        sim_->tick();
        std::shared_ptr<Snapshot> snap;
        {
            std::lock_guard lock(mutex_);
            snap = free_snapshot();
        }
        sim_->write_snapshot(*snap);
        {
            std::lock_guard lock(mutex_);
            previous_ = std::move(latest_);
            latest_ = std::move(snap);
            latest_time_ = Clock::now();
            stats_ = sim_->stats();
            game_speed_.store(sim_->game_speed());
        }
        const auto now = Clock::now();
        if (stepping) {
            next = now;
        } else {
            next += period;
            if (now - next > period * 5) {
                next = now; // too far behind (a slow tick, a debugger): do not try to catch up
            }
        }
    }
}

void interpolate(const ObjectState& a, const ObjectState& b, float t, Vec3& position, Mat3& rotation) {
    position = lerp(a.position, b.position, t);
    if ((a.flags & kUpright) && (b.flags & kUpright)) {
        rotation = rotation_z(a.heading + wrap_angle(b.heading - a.heading) * t);
    } else {
        rotation = t < 0.5f ? a.rotation : b.rotation;
    }
}

} // namespace oe::sim

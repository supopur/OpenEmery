#pragma once
// SimRunner: runs a Simulation at its fixed tick rate on a thread of its own.
//
// Other threads submit commands (queued, applied at the next tick) and read the
// two latest snapshots plus how far real time has moved between them, to
// interpolate what they draw. Snapshots come from a small pool and are reused,
// so the steady state does not allocate.

#include "oe/sim/simulation.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace oe::sim {

class SimRunner {
  public:
    explicit SimRunner(std::unique_ptr<Simulation> simulation);
    ~SimRunner();
    SimRunner(const SimRunner&) = delete;
    SimRunner& operator=(const SimRunner&) = delete;

    void start();
    void stop();

    void submit(CommandMessage message);
    void submit(Command command) { submit({kSystemPlayer, std::move(command)}); }
    // Runs `task` on the simulation thread before the next tick (commands it executes
    // apply at once; submitted ones wait for the tick). For hosts that must call into the simulation directly,
    // such as the legacy script host; the task changes state only through commands
    // (Simulation::execute).
    void post(std::function<void(Simulation&)> task);
    void watch(ObjectId id) { watched_.store(id.value); }
    void request_fire_params() { fire_params_requested_.store(true); }
    void set_paused(bool paused) { paused_.store(paused); }
    bool paused() const { return paused_.load(); }
    void step() {
        step_requests_.fetch_add(1);
        wake_.notify_one();
    }
    void set_time_scale(double scale) { time_scale_.store(std::max(scale, 0.01)); }
    double time_scale() const { return time_scale_.load(); }

    struct View {
        std::shared_ptr<const Snapshot> previous, latest;
        float alpha = 1; // 0: show `previous`, 1: show `latest`
    };
    View view() const;
    TickStats last_stats() const;

    // Read-only data that does not change while the simulation runs.
    const RoadGraph& roads() const { return sim_->roads(); }
    const NavGrid& grid() const { return sim_->grid(); }
    float dt() const { return sim_->dt(); }
    float ground_height(float x, float y) const { return sim_->ground_height(x, y); }

  private:
    void run();
    std::shared_ptr<Snapshot> free_snapshot();

    std::unique_ptr<Simulation> sim_;
    struct Worker; // an OS thread with a stack big enough for the mods' scripts
    std::unique_ptr<Worker> worker_;
    std::atomic<bool> running_{false}, paused_{false};
    std::atomic<std::uint32_t> step_requests_{0};
    std::atomic<double> time_scale_{1.0};
    std::atomic<float> game_speed_{1.0f}; // the simulation's own speed (cmd::SetGameSpeed)
    std::atomic<std::uint32_t> watched_{0};
    std::atomic<bool> fire_params_requested_{false};

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    struct Inbox {
        CommandMessage message;
        std::function<void(Simulation&)> task; // set: run this instead of the message
    };
    std::vector<Inbox> inbox_;
    std::vector<std::shared_ptr<Snapshot>> pool_;
    std::shared_ptr<Snapshot> previous_, latest_;
    std::chrono::steady_clock::time_point latest_time_{};
    TickStats stats_;
};

// Position and rotation between two states of an object, t from 0 (a) to 1 (b).
void interpolate(const ObjectState& a, const ObjectState& b, float t, Vec3& position, Mat3& rotation);

} // namespace oe::sim

#include "oe/sim/water.hpp"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <numbers>
#include <thread>

namespace oe::sim {
void solve_water(PumpWork& pump) {
    if (!(pump.seconds > 0))
        return;
    constexpr float seconds_per_minute = 60, pascals_per_bar = 100000;
    constexpr float density = 1000, gravity = 9.81f, friction_factor = 0.025f;
    const float minutes = pump.seconds / seconds_per_minute;
    float total = 0;
    for (auto& r : pump.requests) {
        if (!(r.diameter > 0) || !(r.nozzle.litres_per_minute > 0)) {
            r.delivered = 0;
            r.pressure = 0;
            continue;
        }
        // Darcy-Weisbach loss at rated flow. Both friction and nozzle head scale with Q².
        const float area = std::numbers::pi_v<float> * r.diameter * r.diameter / 4;
        const float velocity = r.nozzle.litres_per_minute / (seconds_per_minute * density * area);
        const float friction =
            friction_factor * r.length / r.diameter * density * velocity * velocity / (2 * pascals_per_bar);
        const float head = pump.bar - density * gravity * r.elevation / pascals_per_bar;
        const float denom = r.nozzle.bar + friction;
        const float fraction = (denom > 0 && head > 0) ? std::clamp(head / denom, 0.f, 1.f) : 0.f;
        r.delivered = r.nozzle.litres_per_minute * std::sqrt(fraction);
        r.pressure = r.nozzle.bar * fraction;
        total += r.delivered;
    }
    // Incoming water is available directly, even with an empty tank.
    const float available = std::max(0.f, std::min(pump.pump_flow, pump.intake + pump.litres / minutes));
    const float share = (total > 0 && total > available) ? available / total : 1;
    for (auto& r : pump.requests) {
        r.delivered *= share;
        r.pressure *= share * share;
    }
    pump.delivered = total * share;
    pump.litres = std::clamp(pump.litres + (pump.intake - pump.delivered) * minutes, 0.f, pump.capacity);
}

// One in-flight fixed step. The worker has no world pointers or script callbacks.
struct WaterWorker::State {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<PumpWork> work;
    bool pending = false, quit = false;
    std::jthread worker{[this] {
        std::unique_lock lock(mutex);
        for (;;) {
            changed.wait(lock, [&] { return pending || quit; });
            if (quit)
                return;
            lock.unlock();
            for (auto& pump : work)
                solve_water(pump);
            lock.lock();
            pending = false;
            changed.notify_one();
        }
    }};
    ~State() {
        std::lock_guard lock(mutex);
        quit = true;
        changed.notify_one();
    }
};
WaterWorker::WaterWorker() : state_(std::make_unique<State>()) {}
WaterWorker::~WaterWorker() = default;
void WaterWorker::submit(std::vector<PumpWork> work) {
    std::lock_guard lock(state_->mutex);
    state_->work = std::move(work);
    state_->pending = true;
    state_->changed.notify_one();
}
std::vector<PumpWork> WaterWorker::collect() {
    std::unique_lock lock(state_->mutex);
    state_->changed.wait(lock, [&] { return !state_->pending; });
    return std::move(state_->work);
}
} // namespace oe::sim

#include "oe/sim/water.hpp"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <numbers>
#include <ranges>
#include <set>
#include <thread>

namespace oe::sim {
namespace {
float discharge(WaterDemand& r, float bar) {
    constexpr float seconds_per_minute = 60, pascals_per_bar = 100000;
    constexpr float density = 1000, gravity = 9.81f, friction_factor = 0.025f;
    if (!(r.diameter > 0) || !(r.nozzle.litres_per_minute > 0)) {
        r.delivered = 0;
        r.pressure = 0;
        return 0;
    }
    // Darcy-Weisbach loss at rated flow. Both friction and nozzle head scale with Q².
    const float area = std::numbers::pi_v<float> * r.diameter * r.diameter / 4;
    const double velocity = static_cast<double>(r.nozzle.litres_per_minute) /
                            (seconds_per_minute * density * area);
    const double friction =
        friction_factor * r.length / r.diameter * density * velocity * velocity / (2 * pascals_per_bar);
    const float head = bar - r.loss - density * gravity * r.elevation / pascals_per_bar;
    const double denom = r.nozzle.bar + friction;
    const double fraction = (denom > 0 && head > 0) ? std::min(head / denom, 1.0) : 0;
    r.delivered = static_cast<float>(r.nozzle.litres_per_minute * std::sqrt(fraction));
    r.pressure = static_cast<float>(r.nozzle.bar * fraction);
    return bar - head + static_cast<float>(friction * fraction);
}
} // namespace
void solve_water(PumpWork& pump) {
    if (!(pump.seconds > 0))
        return;
    const float minutes = pump.seconds / 60;
    float total = 0;
    for (auto& r : pump.requests) {
        discharge(r, pump.bar);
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

bool WaterNetwork::link(ObjectId source, ObjectId receiver, float rating) {
    if (!nodes.contains(source) || !nodes.contains(receiver) || source == receiver || !(rating > 0))
        return false;
    auto& inputs = nodes.at(receiver).inputs;
    if (auto i = std::ranges::find(inputs, source, &FeedLine::source); i != inputs.end()) {
        i->rating = rating;
        ++feed_revision;
        return true;
    }
    // A feed must have a real upstream end. Never count returning water as new supply.
    std::vector<ObjectId> stack{source};
    std::set<ObjectId> seen;
    while (!stack.empty()) {
        auto id = stack.back();
        stack.pop_back();
        if (id == receiver)
            return false;
        if (seen.insert(id).second)
            for (auto& f : nodes.at(id).inputs)
                stack.push_back(f.source);
    }
    inputs.push_back({source, rating});
    ++feed_revision;
    order.clear();
    return true;
}

void WaterNetwork::unlink(ObjectId a, ObjectId b) {
    auto drop = [&](ObjectId src, ObjectId out) {
        if (auto it = streams.find(out); it != streams.end() && it->second.source == src)
            streams.erase(it);
        if (nodes.contains(out))
            std::erase_if(nodes.at(out).inputs, [&](auto& f) { return f.source == src; });
    };
    drop(a, b);
    drop(b, a);
}

void WaterNetwork::remove(ObjectId id) {
    nodes.erase(id);
    for (auto& [_, n] : nodes)
        std::erase_if(n.inputs, [&](auto& f) { return f.source == id; });
    std::erase_if(streams, [&](auto& p) { return p.first == id || p.second.source == id; });
    order.clear();
}

namespace {
float portion(float available, float demand) {
    return demand > available && demand > 0 ? available / demand : 1;
}
// Retain fractions below one float ULP over many small fixed steps on large tanks.
void store_level(float& level, float capacity, double delta, double& carry) {
    const double value = std::clamp(level + delta + carry, 0., double(capacity));
    // Sharing and converting the last draw back from L/min can leave a
    // rounding residue. Bound the tolerance by the draw, not the tank size.
    if (delta < 0 && value <= -delta * 8 * std::numeric_limits<float>::epsilon()) {
        level = 0;
        carry = 0;
        return;
    }
    level = static_cast<float>(value);
    carry = value - level;
}
} // namespace

void WaterNetwork::solve(std::map<ObjectId, WaterTank>& tanks, float seconds) {
    if (!(seconds > 0) || nodes.empty())
        return;
    if (order.size() != nodes.size()) {
        order.clear();
        std::map<ObjectId, size_t> pending;
        std::map<ObjectId, std::vector<ObjectId>> outputs;
        for (auto& [id, n] : nodes) {
            pending[id] = n.inputs.size();
            if (n.inputs.empty())
                order.push_back(id);
            for (auto& f : n.inputs)
                outputs[f.source].push_back(id);
        }
        for (size_t i = 0; i < order.size(); ++i)
            for (auto id : outputs[order[i]])
                if (!--pending[id])
                    order.push_back(id);
    }
    const float minutes = seconds / 60;
    // Propagate available head first. A distributor cannot boost incoming pressure.
    for (auto id : order) {
        auto& n = nodes.at(id);
        auto& t = tanks.at(id);
        t.flow = n.intake = n.demand = n.foam = n.head = 0;
        const bool active = n.enabled && !n.blocked;
        n.available = active ? n.feed : 0;
        for (auto& f : n.inputs) {
            f.requested = f.sent = 0;
            auto& src = nodes.at(f.source);
            if (!active || !src.charged)
                continue;
            WaterDemand line{};
            line.diameter = .075f;
            line.length = f.length;
            line.elevation = f.rise;
            line.nozzle = {f.rating, 1, 0, false};
            const float loss = discharge(line, src.head);
            f.requested = std::min(src.available, line.delivered);
            if (f.requested > 0)
                n.head = std::max(n.head, src.head - loss);
            n.available += f.requested;
        }
        if (n.type != SupplyType::Distributor)
            n.head = t.pressure;
        if (n.type == SupplyType::External && active)
            n.available = t.rated_flow;
        n.available = active ? std::min(t.rated_flow, n.available + t.litres / minutes) : 0;
        n.charged = n.available > 0 && n.head > 0;
    }
    for (auto& [_, s] : streams) {
        auto& n = nodes.at(s.source);
        auto& r = s.demand;
        discharge(r, n.charged ? n.head : 0);
        n.foam += r.delivered * s.mixture;
    }
    for (auto& [_, s] : streams) {
        auto& n = nodes.at(s.source);
        auto& t = tanks.at(s.source);
        auto& r = s.demand;
        if (s.mixture > 0) {
            float ratio = portion(t.foam / minutes, n.foam);
            r.delivered *= ratio;
            r.pressure *= ratio * ratio;
        }
        n.demand += r.delivered;
    }
    // Ask only for current consumption plus free tank space. Share requests across inlets.
    for (auto id : std::views::reverse(order)) {
        auto& n = nodes.at(id);
        auto& t = tanks.at(id);
        // The pump rating limits mixed flow, but only the water fraction
        // has to come from the tank and upstream feeds.
        n.foam = std::min(n.foam, t.foam / minutes);
        const float water = std::max(0.f, n.demand - n.foam);
        const float wanted = water * portion(t.rated_flow, n.demand) + (t.capacity - t.litres) / minutes;
        float offered = 0;
        for (auto& f : n.inputs)
            offered += f.requested;
        float ratio = portion(std::max(0.f, wanted - n.feed), offered);
        for (auto& f : n.inputs) {
            f.requested *= ratio;
            nodes.at(f.source).demand += f.requested;
        }
    }
    for (auto id : order) {
        auto& n = nodes.at(id);
        auto& t = tanks.at(id);
        float available = n.feed + t.litres / minutes;
        for (auto& f : n.inputs) {
            f.sent = f.requested * nodes.at(f.source).share;
            available += f.sent;
        }
        if (n.type == SupplyType::External)
            available = t.rated_flow;
        n.share = n.charged ? std::min(portion(t.rated_flow, n.demand), portion(available, n.demand - n.foam))
                            : 0;
        n.foam = 0;
    }
    for (auto& [_, s] : streams) {
        auto& n = nodes.at(s.source);
        auto& r = s.demand;
        r.delivered *= n.share;
        r.pressure *= n.share * n.share;
        tanks.at(s.source).flow += r.delivered;
        n.foam += r.delivered * s.mixture;
    }
    // Settle downstream first. Unused offers never leave an upstream tank.
    for (auto id : std::views::reverse(order)) {
        auto& n = nodes.at(id);
        auto& t = tanks.at(id);
        // Delivered flow is finished solution. Concentrate comes out of its own tank.
        const float water = std::max(0.f, t.flow - n.foam);
        float room = water + (t.capacity - t.litres) / minutes;
        n.intake = n.enabled && !n.blocked ? std::min(room, n.feed) : 0;
        float offered = 0;
        for (auto& f : n.inputs)
            offered += f.sent;
        const float ratio = portion(room - n.intake, offered);
        for (auto& f : n.inputs) {
            f.sent *= ratio;
            n.intake += f.sent;
            tanks.at(f.source).flow += f.sent;
        }
        store_level(t.litres, t.capacity, (n.intake - water) * minutes, n.water_error);
        store_level(t.foam, t.foam_capacity, -n.foam * minutes, n.foam_error);
    }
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

#pragma once
#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace oe::sim {
// Native equipment only. A reversible connector is a single physical port.
enum class HoseSize : std::uint8_t { None, B, C, D };
enum class PortDirection : std::uint8_t { Input, Output, Reversible };
enum class WaterOperation : std::uint8_t {
    Configure,
    AddPort,
    Operate,
    Connect,
    Disconnect,
    Valve,
    Nozzle,
    Refill,
    Supply,
    RunPump,
    SetLevels,
    Feed,
    Stream,
    Unlink,
    RemoveSupply
};
struct WaterPort {
    std::string name;
    Vec3 local;
    HoseSize size{};
    PortDirection direction{};
    bool open = true;
    ObjectId pending{}, holder{};
    float flow = 0, pressure = 0;
    bool operator==(const WaterPort&) const = default;
};
struct WaterTank {
    ObjectId vehicle{}, attendant{};
    float capacity = 0, litres = 0, foam_capacity = 0, foam = 0;
    float rated_flow = 0, pressure = 0, flow = 0;
    Vec3 station{};
    std::vector<WaterPort> ports;
    bool operator==(const WaterTank&) const = default;
};
struct Nozzle {
    float litres_per_minute = 0, bar = 0, spread = 0;
    bool automatic = true;
};
struct WaterDemand {
    ObjectId vehicle, holder, target;
    FireId fire;
    Vec3 point;
    bool cooling = false;
    float length = 0, elevation = 0, diameter = 0;
    Nozzle nozzle{};
    float delivered = 0, pressure = 0;
    float loss = 0; // bar, in valves and kinks (hose.hpp)
};
struct PumpWork {
    ObjectId vehicle;
    float litres, capacity, intake, pump_flow, bar, seconds;
    std::vector<WaterDemand> requests;
    float delivered = 0;
};
// Pure solver. Requests are in L/min, storage is in litres, pressure in bar and distances in metres.
void solve_water(PumpWork& pump);
// Server-side graph for mods that own the physical connection actions.
// Stored volumes and total flow still use the replicated WaterTank.
enum class SupplyType { Pump, Distributor, External };
enum class StreamType { Hand = 1, Monitor, Continuous };
struct FeedLine {
    ObjectId source;
    float rating = 0;
    float length = 0, rise = 0, requested = 0, sent = 0;
};
struct WaterStream {
    ObjectId source;
    StreamType type{};
    float rating = 0, mixture = 0;
    bool class_b = false;
    WaterDemand demand{};
};
struct SupplyNode {
    SupplyType type{};
    bool enabled = false, charged = false;
    float feed = 0, intake = 0;
    std::vector<FeedLine> inputs;
    // Intermediate values for one fixed step.
    float head = 0, available = 0, demand = 0, foam = 0, share = 0;
    double water_error = 0, foam_error = 0;
    bool blocked = false;
};
struct WaterNetwork {
    std::uint64_t feed_revision = 0;
    std::map<ObjectId, SupplyNode> nodes;
    std::map<ObjectId, WaterStream> streams;
    std::vector<ObjectId> order;
    bool link(ObjectId source, ObjectId receiver, float rating);
    void unlink(ObjectId a, ObjectId b);
    void remove(ObjectId id);
    void solve(std::map<ObjectId, WaterTank>& tanks, float seconds);
};
class WaterWorker {
  public:
    WaterWorker();
    ~WaterWorker();
    void submit(std::vector<PumpWork> work);
    std::vector<PumpWork> collect();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace oe::sim

#pragma once
#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"
#include <cstdint>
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
    Refill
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
};
struct PumpWork {
    ObjectId vehicle;
    float litres, capacity, intake, pump_flow, bar, seconds;
    std::vector<WaterDemand> requests;
    float delivered = 0;
};
// Pure solver. Requests are in L/min, storage is in litres, pressure in bar and distances in metres.
void solve_water(PumpWork& pump);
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

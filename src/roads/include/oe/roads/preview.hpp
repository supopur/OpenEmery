#pragma once
// Live traffic in the editor: light vehicles and people on the network's lanes, by the same rules the
// game goes by (who gives way, signals, bus lanes, overtaking). It is not the simulation: nothing here
// is saved or sent.

#include "oe/roads/layout.hpp"

#include <cstdint>
#include <vector>

namespace oe::roads {

class Preview {
  public:
    // `density`: vehicles for each kilometre of lane.
    explicit Preview(const model::RoadNetwork& roads, const Layout& layout, float density = 14);

    // After an edit: whoever is still on a lane that is there goes on.
    void rebuild(const model::RoadNetwork& roads, const Layout& layout);
    void set_density(float density) { density_ = density; }
    void step(float seconds);

    enum class Kind : std::uint8_t { Car, Bus, Truck, Emergency };
    // Vehicles that can be shown, by kind and real length: the traffic starts afresh
    // with some of these.
    struct Model {
        Kind kind = Kind::Car;
        float length = 0;
    };
    void set_fleet(std::vector<Model> fleet);
    const std::vector<Model>& fleet() const { return fleet_; }
    struct Vehicle {
        Kind kind = Kind::Car;
        std::uint32_t lane = 0, next = kNone;
        float s = 0, speed = 0, length = 0;
        float side = 0;            // beside its lane: overtaking or changing lanes
        float side_to = 0;
        float eager = 1;           // how fast it likes to be
        float waited = 0;
        float queued = 0; // `waited` when the step began: the same for everyone who compares
        std::uint32_t overtakes = kNone;
        std::uint32_t id = 0;
        std::uint32_t model = kNone; // of the fleet
        Vec3 position;               // its middle, on the road
        float heading = 0, pitch = 0;
        std::uint8_t tint = 0;
        bool braking = false;
    };
    struct Walker {
        std::uint32_t way = 0;
        bool back = false;
        float s = 0, speed = 0;
        Vec3 position;
        bool waits = false;
    };
    const std::vector<Vehicle>& vehicles() const { return vehicles_; }
    const std::vector<Walker>& walkers() const { return walkers_; }

    enum class Light : std::uint8_t { None, Green, Yellow, Red };
    Light light(std::uint32_t junction, std::uint32_t arm) const;
    bool may_walk(std::uint32_t junction, std::uint32_t arm) const;

  private:
    struct Clock {
        int phase = 0, step = 0; // green, yellow, all red
        float left = 0;
    };
    struct LaneState {
        std::vector<std::uint32_t> on; // vehicles, the first in front
    };
    float random();
    void dress(Vehicle& v);
    void spawn();
    void advance_clocks(float dt);
    std::uint32_t choose(const Vehicle& v, std::uint32_t lane);
    bool usable(const Vehicle& v, std::uint32_t lane) const;
    bool gives_way(const Vehicle& v, float to_line) const;
    float green_of(const Junction& j, int phase) const;
    void place(Vehicle& v) const;

    // Copies: an edit may change the network while this runs.
    model::RoadNetwork roads_;
    Layout layout_;
    float density_ = 14;
    float metres_ = 0; // of lanes
    std::vector<Vehicle> vehicles_;
    std::vector<Model> fleet_;
    std::vector<Walker> walkers_;
    std::vector<Clock> clocks_;
    std::vector<LaneState> lanes_;
    std::vector<std::vector<std::uint32_t>> ways_at_; // walkways by walk node
    std::vector<std::uint32_t> entries_;
    std::uint64_t rng_ = 0x9e3779b97f4a7c15ull;
    std::uint32_t ids_ = 0;
    float spawn_wait_ = 0;
};

} // namespace oe::roads

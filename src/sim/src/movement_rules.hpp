#pragma once

#include "oe/sim/simulation.hpp"
#include "oe/model/vehicle_type.hpp"

namespace oe::sim::detail {

inline constexpr float kPhaseTime = 15;         // seconds before a stuck player vehicle drives through others
inline constexpr float kReverseReach = 1200;   // a point at most this far behind is driven to backwards
inline constexpr float kVehicleTurnRate = 1.5f; // radians/s for turning at a waypoint
inline constexpr float kTurnRadius = 180;      // every vehicle's turning circle (ours: good enough for all sizes)
inline constexpr float kGiveUpTime = 4;         // seconds hardly moving near the goal before giving up there
inline constexpr float kGiveUpMin = 400;        // "near the goal": 1.5 vehicle lengths, at least this
inline constexpr float kGiveUpMax = 800;        // and at most this
inline constexpr std::uint8_t kEntryLane = 1; // Move action mode for the map's approach lane
inline constexpr std::uint32_t kGridBudget = 150000; // cells a walk search may expand
inline constexpr float kPersonSpacing = 45;     // people getting out stand at least this far apart
inline constexpr float kPersonReach = 150;      // treating or lifting a person: from at most this far
inline constexpr float kPickUpReach = 600;      // largest gap between a carrier and its pickup
inline constexpr float kPutDown = 60;           // a carried person is put down this far in front
inline void reset_route(Mover& m) {
    m.parking = {};
    m.route.clear();
    m.next = 0;
    m.planning = 0;
    m.avoiding = false;
    m.avoid_time = 0;
}

// A script can turn an ordinary traffic car into a getaway before police give chase.
// After the occupants bail out, the marker belongs to the fleeing people instead.
inline bool occupied_getaway(const Simulation& sim, const Mover& m) {
    return (!m.passengers.empty() || !m.transports.empty()) &&
           sim.vehicle_type(m.id) == model::vehicle_type::kGangsterGetaway;
}

} // namespace oe::sim::detail

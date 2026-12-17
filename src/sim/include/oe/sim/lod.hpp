#pragma once
// Simulation level of detail (docs/sim.md "Simulation LOD", D-115).
//
// Everything keeps simulating, wherever it is; what changes is how exactly. Each object
// has a tier by its distance to the nearest *interest*: a player's camera or a unit a player
// owns. Near an interest the simulation is exact (Full); further out movement, persons and
// fire run at a lower rate with a longer step (Reduced); beyond that, vehicles follow their
// route as a flow, without lanes, collisions or junctions, and the rest runs at a still lower
// rate (Coarse). Nothing is ever paused, so a callout, a fire or a car under way far from every
// player goes on and arrives.
//
// LodMap only decides tiers (pure geometry, no world state); the systems decide what a tier
// does. Tiers are recomputed every `refresh_ticks`, with a margin so an object on a border does
// not flap between tiers. Deterministic: depends only on the world and the cameras the players
// reported (a command).

#include "oe/sim/vec.hpp"

#include <cstdint>
#include <vector>

namespace oe::sim {

enum class LodTier : std::uint8_t { Full = 0, Reduced = 1, Coarse = 2 };

inline constexpr std::size_t kLodTierCount = 3;

struct LodSettings {
    // Off: every object is Full (the old behaviour).
    bool enabled = true;
    // Radii (world units) around a camera's ground focus. The default camera sees about
    // 5,000 units around its focus; Full has a margin on top, and is larger for a camera that
    // is further away (see `view_scale`).
    float view_full = 8000;
    float view_reduced = 20000;
    // Radii around a unit a player owns: a squad driving across the map keeps the traffic and
    // fires around it exact, wherever the camera is.
    float unit_full = 3500;
    float unit_reduced = 9000;
    // Full radius of a camera = max(view_full, view_scale * its distance to the focus point).
    float view_scale = 1.6f;
    // A tier changes towards less detail only when the distance exceeds the radius by this
    // fraction of it.
    float hysteresis = 0.15f;
    // Ticks between recomputing the tiers (20 ticks = 1 s).
    std::uint32_t refresh_ticks = 10;
    // Ticks between two steps of an object of this tier, and so the multiple of the tick its
    // step covers. Persons and movers; fire has its own because it is dearer per step.
    std::uint32_t reduced_period = 2;
    std::uint32_t coarse_period = 10;
    std::uint32_t fire_reduced_period = 2;
    std::uint32_t fire_coarse_period = 10;
    // Coarse fires send their heat and smoke to the fires around once in this many spread passes
    // (a pass is 0.25 s), and the others keep what they last sent.
    std::uint32_t fire_spread_cycles = 4;
    // Vehicles in the flow drive at this share of their top speed (a stand-in for corners,
    // queues and junctions).
    float flow_speed = 0.8f;

    std::uint32_t period(LodTier t) const {
        return t == LodTier::Full ? 1 : t == LodTier::Reduced ? reduced_period : coarse_period;
    }
    std::uint32_t fire_period(LodTier t) const {
        return t == LodTier::Full ? 1 : t == LodTier::Reduced ? fire_reduced_period : fire_coarse_period;
    }
};

// A place players care about.
struct LodInterest {
    Vec3 position;
    float full = 0, reduced = 0; // radii
};

class LodMap {
  public:
    void clear() {
        interests_.clear();
        unit_cells_.clear();
    }
    void add(const LodInterest& i) { interests_.push_back(i); }
    // Interests in units' cells only once (a squad on one spot is one interest).
    void add_unit(Vec3 position, float full, float reduced);
    bool empty() const { return interests_.empty(); }
    std::size_t size() const { return interests_.size(); }

    // The tier of a place. `previous` is what it had (hysteresis); Full for a new object.
    LodTier tier_at(Vec3 p, LodTier previous, float hysteresis) const;
    // The tier of a place by distance alone.
    LodTier tier_at(Vec3 p) const { return tier_at(p, LodTier::Coarse, 0.0f); }

  private:
    std::vector<LodInterest> interests_;
    // The units' interests are merged by 1,024-unit cell; this holds the cells' keys, sorted.
    std::vector<std::uint64_t> unit_cells_;
};

// What the last tick did, for the bench and the debug HUD.
struct LodStats {
    std::uint32_t interests = 0;
    std::uint32_t tier_count[kLodTierCount] = {0, 0, 0}; // movers by tier
    std::uint32_t skipped = 0;                            // mover steps left out this tick
    std::uint32_t flowing = 0;                            // vehicles that flowed this tick
    std::uint32_t changes = 0;                            // tier changes at the last refresh
    std::uint32_t fire_tier_count[kLodTierCount] = {0, 0, 0};
};

} // namespace oe::sim

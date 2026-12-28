#pragma once
// Where vehicles drive on one leg of a route, on roads that say so (model::MapRoadRules).

namespace oe::sim {

struct LegLanes {
    static constexpr float kNone = 1e30f;

    bool known = false;     // else half the road's half width to the right, as on the original's streets
    bool left_hand = false; // the kerb is on the left
    bool divided = false;
    // To the right of the leg, as driven.
    float usual = 0;
    float passing = kNone;  // where to overtake: the next lane or the oncoming one
    float priority = kNone; // the bus or emergency lane
    float limit = 0;        // speed, units a second; 0: none

    bool can_pass() const { return passing < kNone; }
    float hand() const { return left_hand ? -1.0f : 1.0f; } // the side of the kerb: right is 1

    bool operator==(const LegLanes&) const = default;
};

} // namespace oe::sim

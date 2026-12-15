#pragma once
// Turntable ladders (DLK), their rescue basket and cannon, and the other things a vehicle
// sets up or moves with a timed action: outriggers (install), a bucket, a water cannon
// (docs/sim.md, "Ladder and basket"). All numbers are placeholders (**likely**): the
// original's are unknown. State is per vehicle in World::ladder and changes only through
// cmd::PushLadder actions.

#include "oe/sim/ids.hpp"

#include <cstdint>

namespace oe::sim {

// What a vehicle (or the person in its basket) does (cmd::PushLadder, Action::Type::Ladder).
// Only append: it is part of the encoded form.
enum class LadderOp : std::uint8_t {
    BasketUp,      // vehicle: raise the basket to the house it is installed at
    BasketDown,    // vehicle: lower the basket; person: climb out of it and walk to `point`
    EnterBasket,   // person: get into the basket of the vehicle `target`
    StopUseCannon, // person in the basket: stop using the cannon
    WaterOn,       // vehicle: switch its water cannon on
    WaterOff,      // vehicle: switch it off
    Install,       // vehicle: set up at the house `target` (or here: target is the vehicle itself or none)
    Deinstall,     // vehicle: take the outriggers in
    MoveBucket,    // vehicle: raise (`flag`) or lower the bucket (`target` is what it works at)
};
inline constexpr std::uint8_t kLadderOpCount = 9;

// Timings and reaches of ladders (SimSetup::ladder).
struct LadderRules {
    float install_time = 4;     // seconds to set up or take in the outriggers
    float basket_time = 6;      // seconds to raise or lower the basket
    float bucket_time = 2;      // seconds to raise or lower a bucket
    float enter_reach = 450;    // a person gets into the basket from at most this far from its base
    float enter_wait = 30;      // seconds EnterBasket waits for the ladder to be ready
    float install_reach = 1500; // a ladder installs at a house at most this far from the house
    float basket_height = 900;  // how far above the ground the basket is at a house
};

// The state of one vehicle (World::ladder). Defaults for a vehicle never changed.
struct LadderState {
    bool installed = false;       // set up: it cannot drive
    ObjectId install_target;      // the house a ladder is installed at (none: in the open)
    std::int32_t install_point = -1; // a bridge truck's install point
    bool busy = false;            // setting up or taking in: not ready
    bool basket_up = false;       // the basket is at the house (while moving: where it goes)
    bool basket_moving = false;
    float basket_t = 0;           // 0 at the base, 1 at the house
    ObjectId basket_person;       // who stands in the basket
    bool cannon_in_use = false;   // the person in the basket sprays
    bool water_on = false;        // the water cannon is on (WaterOn/WaterOff)
    bool bucket_up = true;        // a bucket rests raised
    bool bucket_moving = false;
};

} // namespace oe::sim

#pragma once
// Turntable ladders (DLK), their rescue basket and cannon, and the other things a vehicle
// sets up or moves with a timed action: outriggers (install), a bucket, a water cannon
// (docs/sim.md, "Ladder and basket"). All numbers are placeholders (**likely**): the
// original's are unknown. State is per vehicle in World::ladder and changes only through
// cmd::PushLadder actions.

#include "oe/core/math.hpp"
#include "oe/sim/aerial.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace oe::sim {

// What a vehicle (or the person in its basket) does (cmd::PushLadder, Action::Type::Ladder).
// Only append: it is part of the encoded form.
enum class LadderOp : std::uint8_t {
    BasketUp,      // vehicle: raise the basket to the house it is installed at
    BasketDown,    // vehicle: lower the basket (with Deinstall queued, its person gets out);
                   // person: climb out of it and walk to `point`
    EnterBasket,   // person: get into the basket of the vehicle `target`
    StopUseCannon, // person in the basket: stop using the cannon
    WaterOn,       // vehicle: switch its water cannon on
    WaterOff,      // vehicle: switch it off
    Install,       // vehicle: set up at the house `target` (or here: target is the vehicle itself or none)
    Deinstall,     // vehicle: take the outriggers in
    MoveBucket,    // vehicle: raise (`flag`) or lower the bucket (`target` is what it works at)
    UseCannon,     // person takes the basket monitor
};
inline constexpr std::uint8_t kLadderOpCount = 10;

// Timings and reaches of ladders (SimSetup::ladder).
struct LadderRules {
    float install_time = 4;     // seconds to set up or take in the outriggers
    float basket_time = 6;      // seconds to raise or lower the basket
    float bucket_time = 2;      // seconds to raise or lower a bucket
    float enter_reach = 450;    // a person gets into the basket from at most this far from its base
    float enter_wait = 30;      // seconds EnterBasket waits for the ladder to be ready
    float install_reach = 1500; // a ladder installs at a house at most this far from the house
    float basket_height = 900;  // how far above the ground the basket is at a house
    float turn_speed = 0.6f;    // radians per second the ladder turns on its base
};

// The parts of a turntable ladder at rest, in the vehicle's space: from the places of its attached
// prototypes `base`, `l1` and `basket` (Superstructures).
struct LadderRig {
    bool parts = false;      // it has them; without, it neither turns nor shows anything
    Vec3 axis;               // what the base turns about
    Vec3 shoulder;           // the foot of the ladder, what it tilts about
    Vec3 basket;             // the basket's origin with the ladder folded, over the front bumper
};
// How far below the basket's origin its floor is once it hangs down (**confirmed** on the base game's
// and BFERF's three baskets: the `dlk_basket_down` clips end 117 to 120 below).
inline constexpr float kBasketDrop = 118;

// Where the parts of a ladder are now, relative to rest: what clients draw. Travels as the joint
// poses of its vehicle (ChildStates::joints).
struct LadderPose {
    float out = 0;       // 0 packed up, 1 set up with the basket hanging down
    float turn = 0;      // the base, radians to the left
    float elevation = 0; // the ladder, radians up
    float extension = 0; // units the last section is out; the others share it
    Vec3 lift;           // how far the basket is from its place at rest, before the turn (y: 0)
    Vec3 axis, shoulder; // LadderRig's
    std::vector<JointPose> joints() const;
    static std::optional<LadderPose> from(std::span<const JointPose> joints);
};
LadderPose lerp(const LadderPose& a, const LadderPose& b, float t);

// The state of one vehicle (World::ladder). Defaults for a vehicle never changed.
struct LadderState {
    bool installed = false;       // set up: it cannot drive
    ObjectId install_target;      // the house a ladder is installed at (none: in the open)
    std::int32_t install_point = -1; // a bridge truck's install point
    bool busy = false;            // setting up or taking in: not ready
    bool basket_up = false;       // the basket is at the house (while moving: where it goes)
    bool basket_moving = false;
    float basket_t = 0;           // 0 at the base, 1 at the house
    float out = 0;                // LadderPose::out
    float turn = 0;               // LadderPose::turn
    bool aimed = false;           // the person in the basket turned it towards `aim`
    float aim = 0;                // radians from the vehicle's heading
    ObjectId basket_person;       // who stands in the basket
    bool cannon_held = false;
    bool cannon_in_use = false;   // the person in the basket sprays
    bool water_on = false;        // the water cannon is on (WaterOn/WaterOff)
    bool bucket_up = true;        // a bucket rests raised
    bool bucket_moving = false;
};

} // namespace oe::sim

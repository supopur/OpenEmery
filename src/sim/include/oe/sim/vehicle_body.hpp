#pragma once
// Vehicle bodies: any number of ground vehicles driven straight at speed and handed to rigid
// bodies as they touch, and what is left on them: dents (docs/sim.md "Vehicle bodies", "Vehicle
// damage"). Who crashes and what a blow means is up to scripts. Logic: src/sim/src/vehicle_body.cpp
// and vehicle_damage.cpp.

#include "oe/core/math.hpp"
#include "oe/model/dents.hpp"
#include "oe/sim/ids.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace oe::sim {

namespace event {
// A vehicle that is a rigid body was struck hard enough to report (server only). `point` is on
// its bodywork, world, for where it stands at the end of the tick; `direction` is the unit vector
// into it, level in its own space, or zero for a blow from above or below. DentVehicle takes both.
struct VehicleImpact {
    ObjectId vehicle, other; // other: none for scenery
    Vec3 point, direction;
    float delta_v = 0; // how much the hit changed its velocity, world units per second
    bool driving = false; // it was on its way by its own orders when it was drawn in
};
// The simulation let go of a vehicle it moved: it came to rest (`settled`) or time ran out.
struct VehicleAtRest {
    ObjectId vehicle;
    bool settled = false;
    bool driving = false; // as in VehicleImpact: its orders are gone
};
// Pieces flying off a vehicle (cmd::ThrowDebris): drawn once by every client.
struct VehicleDebris {
    ObjectId vehicle;
    Vec3 point, out;    // world; out: unit length
    float strength = 0; // change of speed, world units per second
};
} // namespace event

// A blow a vehicle took, in its own space (+X forward, Z up): what the model is bent by.
using Dent = model::Dent;
inline constexpr std::size_t kMaxVehicleDents = 6;
struct VehicleDents { // Snapshot::vehicle_dents
    ObjectId id;
    std::vector<Dent> dents; // oldest first, at most kMaxVehicleDents
    bool operator==(const VehicleDents&) const = default;
};
// What the dents did to the way out (Simulation::door_crush).
using DoorCrush = model::DoorCrush;

enum class VehicleBodyState : std::uint8_t {
    Registered, // stands or drives as usual; a launched or rolling vehicle that reaches it hits it, moving or not
    Launched,   // driven straight on at its speed until it is about to touch something
    Dynamic,    // a rigid body, until it stands
};

// A vehicle the simulation knows as a body (server only).
struct VehicleBody {
    ObjectId id;
    VehicleBodyState state = VehicleBodyState::Registered;
    Vec3 half{};             // half length, half width, half height, world units
    float mass = 0;          // kilograms
    float centre_height = 0; // of the centre of mass above the bottom, world units
    Vec2 crumple{};          // the rigid body is this much smaller at each end (x) and side (y)
    float grip_along = 0, grip_across = 0; // of the tyres, world units per second squared
    float speed = 0;                       // Launched; struck: how fast the other one came
    float seconds = 0;                     // in this state
    float still = 0;                       // Dynamic: seconds it has stood (almost) still
    bool hit = false;                      // Dynamic: it touched something
    bool driving = false;                  // Dynamic: it was on its way by its own orders
    // Dynamic, before this tick's physics step: for delta_v and for where a blow landed.
    Vec3 velocity_before{};
    Vec3 position_before{};
    Mat3 rotation_before{};
    std::vector<std::uint32_t> scenery; // the static obstacles made solid for it
};

// The physics of vehicle bodies, **choices to tune**. About 62.5 world units are a metre (docs/sim.md
// "Violence"), a base game car is about 180 x 83 x 62. physics.cpp takes a unit for a centimetre, so
// its gravity is 1.6 times too strong at this scale; what stops a car is therefore not the body's
// friction but the tyres (Simulation::apply_grip), whose values are true to the world's scale: 1 g is
// 613 units/s2.
struct VehicleBodyRules {
    float max_speed = 2500;       // units/s (144 km/h): a faster launch is refused
    float launch_timeout = 10;    // s until a launched vehicle that meets nothing is let go
    float dynamic_timeout = 12;   // s until a body that still moves is stopped
    float still_speed = 10;       // units/s: slower than this counts as standing
    float still_seconds = 0.75f;  // s standing until a body is let go
    float together = 1000;        // units: bodies this near are let go only when all stand
    // A car of the usual size. Another vehicle's mass is its box times the same density; its
    // height is the top of its collision shapes, or without any that of the car, more if it is wider.
    float car_length = 180;       // units
    float car_width = 83;         // units
    float car_height = 62;        // units
    float car_mass = 1400;        // kilograms
    float car_centre_height = 22; // units, of the centre of mass; grows with the height
    float min_mass = 600, max_mass = 20000; // kilograms, of a mass that is worked out
    float min_height = 40, max_height = 250; // units, of a height that is worked out
    float max_crumple = 45;       // units, and at most half of the way to the middle
    float friction = 0.01f;       // of the body on the ground while the wheels are down
    float roof_friction = 0.4f;   // and when it lies on its side or roof
    float grip_across = 1000;     // units/s2: the tyres slow sideways motion by this, by default
    float grip_along = 640;       // units/s2: and motion along the wheels
    float max_grip = 100000;      // units/s2
    float scenery_radius = 1900;  // units: obstacles this near a new body become solid
    float kerb = 25;              // units: lower obstacles are driven over
    float impact_delta_v = 60;    // units/s: softer blows are not reported
    float struck_speed = 120;     // units/s: traffic met more gently than this keeps its orders
    float rail_drop = 60;         // units: a bridge deck this far above what is beside it has a rail
    float rail_height = 50;       // units
};

} // namespace oe::sim

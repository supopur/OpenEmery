#pragma once
// Rigid body physics for the simulation (D-082, docs/sim.md "Physics").
//
// Only objects whose physics a script (or a command) switched on get a body. A body is
// static, kinematic (the object follows the simulation) or dynamic (the engine moves the
// object: gravity, contacts, forces). Jolt Physics does the work, behind this header: no
// other module sees it. The simulation steps it once per tick, with the tick's fixed step,
// on its own thread, and writes the moved bodies back into the world.
//
// Units: the physics takes a world unit as 1 cm (models suggest 1.6-2 cm, docs/assumptions.md), Jolt
// works in metres; the conversion is inside.
// Everything here is **likely** where the original's behaviour is unknown (docs/legacy/scripts.md).

#include "oe/core/math.hpp"
#include "oe/model/map.hpp"
#include "oe/sim/ids.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace oe::sim {

class World;

// A value of an object's physics that cmd::SetPhysics changes.
enum class PhysicsValue : std::uint8_t {
    Enabled,          // value 1: the object gets a body (EnablePhysics), 0: it loses it
    Simulating,       // 1: dynamic (EnablePhysicsSimulation), 0: the body follows the object
    Frozen,           // 1: held in place (FreezePhysics), 0: let go again
    Static,           // 1: never moves (SetPhysicsStatic)
    Friction,         // value: the surface friction
    CollisionMode,    // value: PhysicCollisionMode bits as the script gives them
    ResponseByForces, // value: force threshold; only forces move the body (SetCollisionResponseByForces)
    NoResponse,       // 1: contacts are reported but do not push (DisableCollisionResponse)
    Obb,              // 1: oriented box contacts are tracked (ActivateOBBCollision)
    ContactCallback,  // 1: contacts become events (EnableOnContactCallback)
    StartEvent,       // value: physics steps until a PhysicsEvent (StartPhysicsEvent)
    Velocity,         // vec: the linear velocity, world units per second (SetPhysicsVelocity)
    Position,         // vec: teleports the body and the object (SetPhysicsPosition)
};
inline constexpr std::uint8_t kPhysicsValueCount = 13;

// Bits of PhysicsSettings::collision_mode, as the original's PhysicCollisionMode. The enum
// value NONE (-9) is every bit but "use categories", so it is read as "no collisions at all".
inline constexpr std::int32_t kCollideNoWorld = 1;
inline constexpr std::int32_t kCollideNoExternalBodies = 2;
inline constexpr std::int32_t kCollideNoInternalBodies = 4;
inline constexpr std::int32_t kCollideNoResponse = 32;

// What a script switched on for one object (PhysicsSystem::settings).
struct PhysicsSettings {
    bool enabled = false;
    bool simulating = false;
    bool frozen = false;
    bool is_static = false;
    float friction = 0.5f;
    std::int32_t collision_mode = 0;
    float response_force = -1;   // negative: not by forces
    bool no_response = false;
    bool obb = false;
    bool contact_callback = false;
    std::uint32_t event_steps = 0; // physics steps remaining, zero when unscheduled
    // Results of the last step.
    bool floating = false;       // a simulated body displaced liquid on this step
    bool touched = false;        // the body touched something (HasPhysicsCollision)
    bool obb_touched = false;    // ... and the OBB option was on (GetOBBCollision)
};

namespace event {
// StartPhysicsEvent's time has run out (the script's OnPhysicsEvent).
struct PhysicsEvent {
    ObjectId object;
};
// Two bodies touched, and one of them asked for it (EnableOnContactCallback; the script's
// OnContact / OnCollision).
struct Contact {
    ObjectId a, b; // b is none for the ground
};
} // namespace event

// The body of an object, in place of the square box its bounding radii give. The object's origin
// is the middle of the box's bottom face; length is along the object's +X.
struct BodyShape {
    Vec3 half;               // half length, half width, half height, world units
    float mass = 0;          // kilograms
    float centre_height = 0; // of the centre of mass above the bottom, world units
};
// Scenery that dynamic bodies cannot pass (buildings, props near a crash).
struct StaticBox {
    Vec3 centre;
    Vec3 half; // half length (along heading), half width, half height
    float heading = 0;
};
// Two bodies began to touch. Speeds are from before the contact was solved.
struct Impact {
    ObjectId a, b;           // the lower id first; a is none for the ground or a StaticBox
    Vec3 point;              // world units
    Vec3 normal;             // unit length, from a towards b
    float closing_speed = 0; // along the normal, world units per second, never negative
};

// Events a step produced; the simulation turns them into its own.
struct PhysicsEvents {
    std::vector<event::PhysicsEvent> physics;
    std::vector<event::Contact> contacts;
    // Only pairs where a body has a BodyShape; sorted by a, b. One per pair and update, the hardest.
    std::vector<Impact> impacts;
    void clear() {
        physics.clear();
        contacts.clear();
        impacts.clear();
    }
};

class PhysicsSystem {
  public:
    PhysicsSystem();
    ~PhysicsSystem();
    PhysicsSystem(const PhysicsSystem&) = delete;
    PhysicsSystem& operator=(const PhysicsSystem&) = delete;
    PhysicsSystem(PhysicsSystem&&) noexcept;
    PhysicsSystem& operator=(PhysicsSystem&&) noexcept;

    // Settings of an object (null: never touched). Sorted by id, so walks are deterministic.
    const PhysicsSettings* find(ObjectId id) const;
    const std::map<ObjectId, PhysicsSettings>& all() const { return settings_; }
    // Number of bodies Jolt holds (the ground included once there is one).
    std::size_t body_count() const;

    // --- Changes (called by the simulation when it applies a command) ---
    bool set(World& world, const model::Heightfield& terrain, ObjectId id, PhysicsValue what, float value, Vec3 vec);
    // Force (impulse: change of momentum) at a world point; the zero point is the centre of mass.
    bool apply_force(World& world, ObjectId id, Vec3 force, Vec3 point, bool impulse);
    // A burst that throws every dynamic body within `radius` away from the object; `speed` is the
    // speed it gives at the centre (world units per second), falling off to the edge.
    void explode(World& world, ObjectId origin, float radius, float speed);

    // Gives an object its own body shape, kept until the object's physics is switched off. Such a
    // body is swept along its path (it cannot tunnel) and reports impacts. Replaces an existing
    // body, keeping its velocity. False for a missing object or a shape that is not finite and positive.
    bool set_shape(World& world, const model::Heightfield& terrain, ObjectId id, const BodyShape& shape);
    // Adds fixed boxes; returns a handle for remove_static_boxes (0: none added). Bad boxes are skipped.
    std::uint32_t add_static_boxes(std::span<const StaticBox> boxes);
    // A fixed surface of triangles (world units, three indices each, solid from the side they run
    // counter-clockwise on). Returns a handle for remove_static_boxes (0: none added).
    std::uint32_t add_static_mesh(std::span<const Vec3> points, std::span<const std::uint32_t> triangles);
    void remove_static_boxes(std::uint32_t handle);

    // One fixed step. Writes dynamic bodies back into `world`. `terrain` is the ground (flat at
    // 0 if empty); it is read once, when the first body appears.
    using SurfaceHeight = std::function<std::optional<float>(float, float)>;
    void update(World& world, const model::Heightfield& terrain, float dt, PhysicsEvents& events,
                const SurfaceHeight& water = {});

    // --- Queries (state of the last step) ---
    bool linear_velocity(ObjectId id, Vec3& out) const;
    bool angular_velocity(ObjectId id, Vec3& out) const;
    bool body_position(ObjectId id, Vec3& out) const;
    float mass(ObjectId id) const; // 0: no body
    // Whether the object's body, moved to `at`, would overlap another body or the ground.
    bool would_collide(const World& world, ObjectId id, Vec3 at) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::map<ObjectId, PhysicsSettings> settings_;
};

} // namespace oe::sim

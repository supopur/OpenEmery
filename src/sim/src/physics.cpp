// Rigid bodies with Jolt Physics (physics.hpp, D-082). The only file that includes Jolt.
#include "oe/sim/physics.hpp"

#include "oe/sim/vec.hpp"
#include "oe/sim/world.hpp"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/RegisterTypes.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>
#include <unordered_map>

namespace oe::sim {
namespace {

// The world is in centimetres, Jolt in metres.
constexpr float kToJolt = 0.01f;
constexpr float kFromJolt = 100.0f;
constexpr float kGravity = 9.81f;
constexpr float kSnag = 0.8f; // friction of a shaped body against a side
constexpr std::uint32_t kMaxBodies = 8192;
// Collision steps per tick: the tick is 50 ms, a thrown object can cross its own size in that.
constexpr float kStepLength = 1.0f / 60.0f;

// Jolt's global registration, once per process.
struct JoltRuntime {
    JoltRuntime() {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    }
    ~JoltRuntime() {
        JPH::UnregisterTypes();
        delete JPH::Factory::sInstance;
        JPH::Factory::sInstance = nullptr;
    }
};

void ensure_runtime() {
    static JoltRuntime runtime;
    (void)runtime;
}

// A shaped body's contacts below this closing speed (world units per second) are resting, not impacts.
constexpr float kMinImpactSpeed = 20.0f;
// Body user data: the object's id (0: ground and static boxes) and this bit for a body with a
// BodyShape, so that the contact listener knows without looking anything up.
constexpr std::uint64_t kShapedBit = std::uint64_t{1} << 32;

// Object layers: 0 is the ground and the static boxes; 1..4 are bodies, by what they ignore.
constexpr JPH::ObjectLayer kGround = 0;
constexpr JPH::ObjectLayer kBodyLayerBase = 1;

bool ignores_world(JPH::ObjectLayer l) {
    return l != kGround && ((l - kBodyLayerBase) & 1u);
}
bool ignores_bodies(JPH::ObjectLayer l) {
    return l != kGround && ((l - kBodyLayerBase) & 2u);
}

JPH::ObjectLayer layer_of(const PhysicsSettings& s) {
    const bool none = s.collision_mode < 0;
    const bool no_world = none || (s.collision_mode & kCollideNoWorld) != 0;
    const bool no_bodies = none || (s.collision_mode & (kCollideNoExternalBodies | kCollideNoInternalBodies)) != 0;
    return static_cast<JPH::ObjectLayer>(kBodyLayerBase + (no_world ? 1u : 0u) + (no_bodies ? 2u : 0u));
}

class PairFilter final : public JPH::ObjectLayerPairFilter {
  public:
    bool ShouldCollide(JPH::ObjectLayer a, JPH::ObjectLayer b) const override {
        if (a == kGround && b == kGround) {
            return false;
        }
        if (a == kGround) {
            return !ignores_world(b);
        }
        if (b == kGround) {
            return !ignores_world(a);
        }
        return !ignores_bodies(a) && !ignores_bodies(b);
    }
};

// Everything lives in one broad phase layer: a few hundred bodies do not need two trees.
class BroadLayers final : public JPH::BroadPhaseLayerInterface {
  public:
    JPH::uint GetNumBroadPhaseLayers() const override { return 1; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer) const override { return JPH::BroadPhaseLayer(0); }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override { return "all"; }
#endif
};

class ObjectVsBroad final : public JPH::ObjectVsBroadPhaseLayerFilter {
  public:
    bool ShouldCollide(JPH::ObjectLayer, JPH::BroadPhaseLayer) const override { return true; }
};

JPH::Vec3 to_jolt(Vec3 v) {
    return JPH::Vec3(v.x * kToJolt, v.y * kToJolt, v.z * kToJolt);
}
Vec3 from_jolt(JPH::Vec3 v) {
    return {v.GetX() * kFromJolt, v.GetY() * kFromJolt, v.GetZ() * kFromJolt};
}

class Contacts final : public JPH::ContactListener {
  public:
    void OnContactAdded(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold,
                        JPH::ContactSettings& settings) override {
        add(a, b);
        snag(a, b, manifold, settings);
        add_impact(a, b, manifold);
    }
    void OnContactPersisted(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold,
                            JPH::ContactSettings& settings) override {
        add(a, b);
        snag(a, b, manifold, settings);
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs;
    std::vector<Impact> impacts; // world units, any order, several per pair possible
    std::mutex mutex;

  private:
    void add(const JPH::Body& a, const JPH::Body& b) {
        std::lock_guard lock(mutex);
        pairs.emplace_back(static_cast<std::uint32_t>(a.GetUserData()), static_cast<std::uint32_t>(b.GetUserData()));
    }

    // Bodywork crumples and hooks into what it hits: a shaped body neither bounces off the side of
    // something nor glides along it, however little it rubs on the ground (Friction).
    static void snag(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold,
                     JPH::ContactSettings& settings) {
        const bool shaped = ((a.GetUserData() | b.GetUserData()) & kShapedBit) != 0;
        if (shaped && std::abs(manifold.mWorldSpaceNormal.GetZ()) < 0.7f) {
            settings.mCombinedFriction = kSnag;
            settings.mCombinedRestitution = 0;
        }
    }

    // The velocities are still those from before the contact was solved. The manifold's normal
    // points from body 1 to body 2.
    void add_impact(const JPH::Body& a, const JPH::Body& b, const JPH::ContactManifold& manifold) {
        const bool shaped = ((a.GetUserData() | b.GetUserData()) & kShapedBit) != 0;
        if (!shaped || manifold.mRelativeContactPointsOn1.empty()) {
            return;
        }
        // The middle of the touching area, not one of its corners.
        JPH::Vec3 middle = JPH::Vec3::sZero();
        for (const JPH::Vec3& corner : manifold.mRelativeContactPointsOn1) {
            middle += corner;
        }
        middle /= static_cast<float>(manifold.mRelativeContactPointsOn1.size());
        const JPH::RVec3 point = manifold.mBaseOffset + middle;
        JPH::Vec3 n = manifold.mWorldSpaceNormal;
        // Static bodies have no motion: GetPointVelocity gives zero for them.
        const float closing = (a.GetPointVelocity(point) - b.GetPointVelocity(point)).Dot(n) * kFromJolt;
        if (!(closing >= kMinImpactSpeed)) {
            return;
        }
        auto first = static_cast<std::uint32_t>(a.GetUserData());
        auto second = static_cast<std::uint32_t>(b.GetUserData());
        if (first > second) { // the header wants the lower object id first, the normal from it
            std::swap(first, second);
            n = -n;
        }
        const Impact impact{ObjectId{first}, ObjectId{second}, from_jolt(JPH::Vec3(point)),
                            {n.GetX(), n.GetY(), n.GetZ()}, closing};
        std::lock_guard lock(mutex);
        impacts.push_back(impact);
    }
};

JPH::Quat to_quat(const Mat3& r) {
    const auto& m = r.m;
    const JPH::Mat44 mat(JPH::Vec4(m[0][0], m[1][0], m[2][0], 0), JPH::Vec4(m[0][1], m[1][1], m[2][1], 0),
                         JPH::Vec4(m[0][2], m[1][2], m[2][2], 0), JPH::Vec4(0, 0, 0, 1));
    return mat.GetQuaternion().Normalized();
}
Mat3 from_quat(JPH::QuatArg q) {
    const JPH::Mat44 mat = JPH::Mat44::sRotation(q);
    Mat3 r;
    for (int c = 0; c < 3; ++c) {
        const JPH::Vec3 col = mat.GetColumn3(static_cast<JPH::uint>(c));
        r.m[0][c] = col.GetX();
        r.m[1][c] = col.GetY();
        r.m[2][c] = col.GetZ();
    }
    return r;
}

bool finite(Vec3 v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct Box {
    Vec3 half; // world units
    float mass = 0; // kilograms
};

// The body's box from the object's bounding radii, and its mass. **likely**: the origin is at the
// bottom, and the footprint is square; persons are 40 x 40 x 180 and weigh 80 kg, vehicles 1500 kg,
// everything else 400 kg per cubic metre (the editor manual lists real geometry per prototype; later).
Box box_of(const World& world, std::uint32_t slot) {
    Box b;
    const ObjectKind kind = world.kind(slot);
    if (kind == ObjectKind::Person) {
        b.half = {20, 20, 90};
        b.mass = 80;
        return b;
    }
    const float r = world.radius(slot), rxy = world.radius_xy(slot);
    float hxy = rxy * 0.70710678f;
    float hz = std::sqrt(std::max(r * r - rxy * rxy, 0.0f));
    if (hxy <= 0) {
        hxy = 25;
    }
    hz = std::max(hz, hxy * 0.25f);
    hxy = std::clamp(hxy, 5.0f, 5000.0f);
    hz = std::clamp(hz, 5.0f, 5000.0f);
    b.half = {hxy, hxy, hz};
    const float volume = 8 * b.half.x * b.half.y * b.half.z * 1e-6f; // m3
    b.mass = kind == ObjectKind::Vehicle ? 1500.0f : std::clamp(400.0f * volume, 5.0f, 200000.0f);
    return b;
}

JPH::RefConst<JPH::Shape> make_box(Vec3 half) {
    const JPH::Vec3 h = to_jolt(half);
    JPH::BoxShapeSettings box(h, 0.0f);
    // The origin of the object is the bottom of the box.
    JPH::RotatedTranslatedShapeSettings shifted(JPH::Vec3(0, 0, h.GetZ()), JPH::Quat::sIdentity(), box.Create().Get());
    return shifted.Create().Get();
}

// The box of a BodyShape with its centre of mass `centre_height` above the bottom. The body's
// position stays that of the shape's origin, the middle of the bottom face.
JPH::RefConst<JPH::Shape> make_shaped(const BodyShape& shape) {
    const JPH::RefConst<JPH::Shape> box = make_box(shape.half);
    JPH::OffsetCenterOfMassShapeSettings moved(
        JPH::Vec3(0, 0, (shape.centre_height - shape.half.z) * kToJolt), box.GetPtr());
    return moved.Create().Get();
}

bool valid(const BodyShape& s) {
    return finite(s.half) && s.half.x > 0 && s.half.y > 0 && s.half.z > 0 && std::isfinite(s.mass) && s.mass > 0 &&
           std::isfinite(s.centre_height) && s.centre_height >= 0;
}

} // namespace

struct PhysicsSystem::Impl {
    struct Rec {
        JPH::BodyID body;
        float mass = 0;
        float displaced_mass = 0; // kg when completely immersed in fresh water
        Vec3 last_pos;
        Mat3 last_rot;
        JPH::EMotionType motion = JPH::EMotionType::Kinematic;
        JPH::ObjectLayer layer = 0;
        bool sensor = false;
        float friction = -1;
        Vec3 release_velocity{};
    };

    Impl()
        : temp(16 * 1024 * 1024), jobs(JPH::cMaxPhysicsJobs) {
        system.Init(kMaxBodies, 0, 32768, 16384, broad, vs_broad, pairs);
        system.SetGravity(JPH::Vec3(0, 0, -kGravity));
        system.SetContactListener(&contacts);
        JPH::PhysicsSettings ps = system.GetPhysicsSettings();
        ps.mAllowSleeping = true;
        system.SetPhysicsSettings(ps);
    }

    ~Impl() {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        for (auto& [id, rec] : recs) {
            (void)id;
            drop(bi, rec);
        }
        for (const auto& [handle, bodies] : static_boxes) {
            (void)handle;
            for (const JPH::BodyID body : bodies) {
                bi.RemoveBody(body);
                bi.DestroyBody(body);
            }
        }
        if (!ground.IsInvalid()) {
            bi.RemoveBody(ground);
            bi.DestroyBody(ground);
        }
    }

    static void drop(JPH::BodyInterface& bi, Rec& rec) {
        if (!rec.body.IsInvalid()) {
            bi.RemoveBody(rec.body);
            bi.DestroyBody(rec.body);
            rec.body = JPH::BodyID();
        }
    }

    void ensure_ground(const model::Heightfield& t) {
        if (!ground.IsInvalid()) {
            return;
        }
        JPH::BodyInterface& bi = system.GetBodyInterface();
        if (t.width >= 2 && t.height >= 2 && t.spacing > 0 && t.heights.size() >= std::size_t{t.width} * t.height) {
            const std::uint32_t n = std::max({t.width, t.height, 4u});
            std::vector<float> samples(std::size_t{n} * n);
            for (std::uint32_t r = 0; r < n; ++r) {
                // Jolt's row r runs along local +Z, which the rotation below turns to world -Y.
                const std::uint32_t world_row = std::min(n - 1 - r, t.height - 1);
                for (std::uint32_t c = 0; c < n; ++c) {
                    samples[std::size_t{r} * n + c] =
                        t.heights[std::size_t{world_row} * t.width + std::min(c, t.width - 1)] * kToJolt;
                }
            }
            const float sp = t.spacing * kToJolt;
            JPH::HeightFieldShapeSettings hf(samples.data(), JPH::Vec3::sZero(), JPH::Vec3(sp, 1, sp), n);
            hf.mBlockSize = 2;
            const auto shape = hf.Create();
            if (shape.IsValid()) {
                const JPH::Vec3 pos(t.origin.x * kToJolt, (t.origin.y + static_cast<float>(n - 1) * t.spacing) * kToJolt, 0);
                JPH::BodyCreationSettings bcs(shape.Get(), pos, JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI),
                                              JPH::EMotionType::Static, kGround);
                bcs.mFriction = 0.8f;
                bcs.mRestitution = 0.1f;
                ground = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
                return;
            }
        }
        // No terrain: flat at z = 0.
        JPH::BodyCreationSettings bcs(new JPH::BoxShape(JPH::Vec3(10000, 10000, 5)), JPH::Vec3(0, 0, -5),
                                      JPH::Quat::sIdentity(), JPH::EMotionType::Static, kGround);
        bcs.mFriction = 0.8f;
        bcs.mRestitution = 0.1f;
        ground = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    }

    static JPH::EMotionType motion_for(const PhysicsSettings& s) {
        if (s.simulating && !s.frozen && !s.is_static) {
            return JPH::EMotionType::Dynamic;
        }
        return s.is_static || s.frozen ? JPH::EMotionType::Static : JPH::EMotionType::Kinematic;
    }

    // Creates the body of an object that has none.
    Rec* make_body(const World& world, const model::Heightfield& terrain, ObjectId id, const PhysicsSettings& s) {
        const std::uint32_t slot = world.slot(id);
        if (slot == World::kNoSlot) {
            return nullptr;
        }
        ensure_ground(terrain);
        const auto own = shapes.find(id);
        const bool shaped = own != shapes.end();
        const Box box = shaped ? Box{own->second.half, own->second.mass} : box_of(world, slot);
        const JPH::RefConst<JPH::Shape> shape = shaped ? make_shaped(own->second) : make_box(box.half);
        const JPH::EMotionType motion = motion_for(s);
        JPH::BodyCreationSettings bcs(shape.GetPtr(), to_jolt(world.position(slot)), to_quat(world.rotation(slot)),
                                      motion, layer_of(s));
        bcs.mAllowDynamicOrKinematic = true;
        bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        bcs.mMassPropertiesOverride.mMass = box.mass;
        bcs.mFriction = s.friction;
        bcs.mRestitution = shaped ? 0.1f : 0.2f;
        if (shaped) {
            bcs.mMotionQuality = JPH::EMotionQuality::LinearCast; // swept: no tunnelling
            bcs.mEnhancedInternalEdgeRemoval = true; // not stopped by the seams of terrain and decks
        }
        bcs.mIsSensor = s.no_response || (s.collision_mode & kCollideNoResponse) != 0;
        bcs.mUserData = id.value | (shaped ? kShapedBit : std::uint64_t{0});
        bcs.mLinearDamping = 0.05f;
        bcs.mAngularDamping = 0.1f;
        JPH::BodyInterface& bi = system.GetBodyInterface();
        JPH::Body* body = bi.CreateBody(bcs);
        if (!body) { // out of bodies: the object just has no physics
            return nullptr;
        }
        bi.AddBody(body->GetID(), motion == JPH::EMotionType::Dynamic ? JPH::EActivation::Activate
                                                                       : JPH::EActivation::DontActivate);
        // A shaped body that is dynamic from the start keeps its mover's speed, as in refresh().
        if (shaped && motion == JPH::EMotionType::Dynamic) {
            if (const Mover* m = world.mover(id); m && m->speed != 0) {
                bi.SetLinearVelocity(body->GetID(), to_jolt({std::cos(m->heading) * m->speed,
                                                             std::sin(m->heading) * m->speed, 0}));
            }
        }
        Rec& r = recs[id];
        r.body = body->GetID();
        r.mass = box.mass;
        r.displaced_mass = shape->GetVolume() * 1000.f; // cubic metres times kg/m³
        r.last_pos = world.position(slot);
        r.last_rot = world.rotation(slot);
        r.motion = motion;
        r.layer = layer_of(s);
        r.sensor = bcs.mIsSensor;
        r.friction = s.friction;
        return &r;
    }

    // Brings an existing body in line with the settings.
    void refresh(World& world, ObjectId id, Rec& r, const PhysicsSettings& s) {
        JPH::BodyInterface& bi = system.GetBodyInterface();
        const JPH::ObjectLayer layer = layer_of(s);
        if (layer != r.layer) {
            bi.SetObjectLayer(r.body, layer);
            r.layer = layer;
        }
        const bool sensor = s.no_response || (s.collision_mode & kCollideNoResponse) != 0;
        if (sensor != r.sensor) {
            bi.SetIsSensor(r.body, sensor);
            r.sensor = sensor;
        }
        if (s.friction != r.friction) {
            bi.SetFriction(r.body, s.friction);
            r.friction = s.friction;
        }
        const JPH::EMotionType motion = motion_for(s);
        if (motion != r.motion) {
            const std::uint32_t slot = world.slot(id);
            if (motion == JPH::EMotionType::Dynamic && slot != World::kNoSlot) {
                // Starting to move: from where the object is now, at the speed a mover had.
                bi.SetPositionAndRotation(r.body, to_jolt(world.position(slot)), to_quat(world.rotation(slot)),
                                          JPH::EActivation::DontActivate);
                Vec3 v = r.release_velocity;
                r.release_velocity = {};
                if (const Mover* m = world.mover(id); m && m->speed != 0) {
                    v = {std::cos(m->heading) * m->speed, std::sin(m->heading) * m->speed, 0};
                }
                bi.SetMotionType(r.body, motion, JPH::EActivation::Activate);
                bi.SetLinearAndAngularVelocity(r.body, to_jolt(v), JPH::Vec3::sZero());
            } else {
                bi.SetLinearAndAngularVelocity(r.body, JPH::Vec3::sZero(), JPH::Vec3::sZero());
                bi.SetMotionType(r.body, motion, JPH::EActivation::DontActivate);
            }
            r.motion = motion;
        }
    }

    JPH::TempAllocatorImpl temp;
    JPH::JobSystemSingleThreaded jobs;
    BroadLayers broad;
    ObjectVsBroad vs_broad;
    PairFilter pairs;
    Contacts contacts;
    JPH::PhysicsSystem system;
    JPH::BodyID ground;
    std::unordered_map<ObjectId, Rec> recs;
    std::unordered_map<ObjectId, BodyShape> shapes; // set_shape; absent: box_of
    std::map<std::uint32_t, std::vector<JPH::BodyID>> static_boxes; // by handle
    std::uint32_t next_static = 1;
};

PhysicsSystem::PhysicsSystem() = default;
PhysicsSystem::~PhysicsSystem() = default;
PhysicsSystem::PhysicsSystem(PhysicsSystem&&) noexcept = default;
PhysicsSystem& PhysicsSystem::operator=(PhysicsSystem&&) noexcept = default;

const PhysicsSettings* PhysicsSystem::find(ObjectId id) const {
    const auto it = settings_.find(id);
    return it == settings_.end() ? nullptr : &it->second;
}

std::size_t PhysicsSystem::body_count() const {
    return impl_ ? impl_->system.GetNumBodies() : 0;
}

bool PhysicsSystem::set(World& world, const model::Heightfield& terrain, ObjectId id, PhysicsValue what,
                        float value, Vec3 vec) {
    if (world.slot(id) == World::kNoSlot || !std::isfinite(value) || !finite(vec)) {
        return false;
    }
    const bool on = value != 0;
    PhysicsSettings& s = settings_[id];
    switch (what) {
    case PhysicsValue::Enabled:
        s.enabled = on;
        if (!on) {
            s.simulating = s.frozen = false;
            s.event_steps = 0;
            if (impl_) {
                impl_->shapes.erase(id);
            }
        }
        break;
    case PhysicsValue::Simulating:
        s.simulating = on;
        if (on) {
            s.enabled = true;
        }
        break;
    case PhysicsValue::Frozen:
        if (!s.enabled) {
            return false;
        }
        s.frozen = on;
        break;
    case PhysicsValue::Static:
        s.is_static = on;
        break;
    case PhysicsValue::Friction:
        s.friction = std::clamp(value, 0.0f, 10.0f);
        break;
    case PhysicsValue::CollisionMode:
        s.collision_mode = static_cast<std::int32_t>(value);
        break;
    case PhysicsValue::ResponseByForces:
        s.response_force = value;
        break;
    case PhysicsValue::NoResponse:
        s.no_response = on;
        break;
    case PhysicsValue::Obb:
        s.obb = on;
        break;
    case PhysicsValue::ContactCallback:
        s.contact_callback = on;
        break;
    case PhysicsValue::StartEvent:
        if (!s.enabled || value < 1 ||
            value >= static_cast<float>(std::numeric_limits<std::uint32_t>::max())) {
            return false;
        }
        s.event_steps = static_cast<std::uint32_t>(value);
        return true;
    case PhysicsValue::Velocity:
    case PhysicsValue::Position:
        if (!s.enabled) {
            return false;
        }
        break;
    }
    if (!s.enabled) {
        if (impl_) {
            if (auto it = impl_->recs.find(id); it != impl_->recs.end()) {
                Impl::drop(impl_->system.GetBodyInterface(), it->second);
                impl_->recs.erase(it);
            }
        }
        return true; // the settings stay for when it is switched on
    }
    if (!impl_) {
        ensure_runtime();
        impl_ = std::make_unique<Impl>();
    }
    auto it = impl_->recs.find(id);
    Impl::Rec* rec = it != impl_->recs.end() ? &it->second : impl_->make_body(world, terrain, id, s);
    if (!rec) {
        return false;
    }
    impl_->refresh(world, id, *rec, s);
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    if (what == PhysicsValue::Velocity) {
        if (s.frozen) {
            rec->release_velocity = vec;
        } else if (rec->motion == JPH::EMotionType::Dynamic) {
            bi.SetLinearVelocity(rec->body, to_jolt(vec));
            bi.ActivateBody(rec->body);
        }
    } else if (what == PhysicsValue::Position) {
        const std::uint32_t slot = world.slot(id);
        world.set_position(slot, vec);
        rec->last_pos = vec;
        bi.SetPositionAndRotation(rec->body, to_jolt(vec), to_quat(world.rotation(slot)),
                                  rec->motion == JPH::EMotionType::Dynamic ? JPH::EActivation::Activate
                                                                           : JPH::EActivation::DontActivate);
    }
    return true;
}

bool PhysicsSystem::set_shape(World& world, const model::Heightfield& terrain, ObjectId id,
                              const BodyShape& shape) {
    if (world.slot(id) == World::kNoSlot || !valid(shape)) {
        return false;
    }
    if (!impl_) {
        ensure_runtime();
        impl_ = std::make_unique<Impl>();
    }
    impl_->shapes[id] = shape;
    const auto it = impl_->recs.find(id);
    const auto settings = settings_.find(id);
    if (it == impl_->recs.end() || settings == settings_.end()) {
        return true; // used when the body is made
    }
    // Rebuild the body, keeping how it moves.
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const Impl::Rec old = it->second;
    JPH::Vec3 linear = JPH::Vec3::sZero(), angular = JPH::Vec3::sZero();
    if (old.motion != JPH::EMotionType::Static) {
        bi.GetLinearAndAngularVelocity(old.body, linear, angular);
    }
    Impl::drop(bi, it->second);
    impl_->recs.erase(it);
    Impl::Rec* rec = impl_->make_body(world, terrain, id, settings->second);
    if (!rec) {
        return false;
    }
    rec->release_velocity = old.release_velocity;
    if (rec->motion != JPH::EMotionType::Static) {
        bi.SetLinearAndAngularVelocity(rec->body, linear, angular);
    }
    return true;
}

std::uint32_t PhysicsSystem::add_static_boxes(std::span<const StaticBox> boxes) {
    std::vector<JPH::BodyID> added;
    for (const StaticBox& box : boxes) {
        if (!finite(box.centre) || !finite(box.half) || !std::isfinite(box.heading) || !(box.half.x > 0) ||
            !(box.half.y > 0) || !(box.half.z > 0)) {
            continue;
        }
        if (!impl_) {
            ensure_runtime();
            impl_ = std::make_unique<Impl>();
        }
        // In the ground's layer: it collides with bodies as the ground does, and not with the ground.
        JPH::BodyCreationSettings bcs(new JPH::BoxShape(to_jolt(box.half), 0.0f), to_jolt(box.centre),
                                      JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), box.heading),
                                      JPH::EMotionType::Static, kGround);
        bcs.mFriction = 0.5f;
        bcs.mRestitution = 0.1f;
        const JPH::BodyID body =
            impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
        if (!body.IsInvalid()) {
            added.push_back(body);
        }
    }
    if (added.empty()) {
        return 0;
    }
    const std::uint32_t handle = impl_->next_static++;
    impl_->static_boxes.emplace(handle, std::move(added));
    return handle;
}

std::uint32_t PhysicsSystem::add_static_mesh(std::span<const Vec3> points,
                                             std::span<const std::uint32_t> triangles) {
    if (triangles.size() < 3 || !std::ranges::all_of(points, [](Vec3 p) { return finite(p); }) ||
        !std::ranges::all_of(triangles, [&](std::uint32_t i) { return i < points.size(); })) {
        return 0;
    }
    if (!impl_) {
        ensure_runtime();
        impl_ = std::make_unique<Impl>();
    }
    JPH::VertexList vertices;
    vertices.reserve(points.size());
    for (const Vec3& p : points) {
        vertices.push_back(JPH::Float3(p.x * kToJolt, p.y * kToJolt, p.z * kToJolt));
    }
    JPH::IndexedTriangleList faces;
    faces.reserve(triangles.size() / 3);
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
        faces.push_back(JPH::IndexedTriangle(triangles[i], triangles[i + 1], triangles[i + 2], 0));
    }
    JPH::MeshShapeSettings mesh(std::move(vertices), std::move(faces));
    const auto shape = mesh.Create();
    if (!shape.IsValid()) {
        return 0;
    }
    JPH::BodyCreationSettings bcs(shape.Get(), JPH::RVec3::sZero(), JPH::Quat::sIdentity(),
                                  JPH::EMotionType::Static, kGround);
    bcs.mFriction = 0.8f; // as the ground
    bcs.mRestitution = 0.1f;
    const JPH::BodyID body = impl_->system.GetBodyInterface().CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    if (body.IsInvalid()) {
        return 0;
    }
    const std::uint32_t handle = impl_->next_static++;
    impl_->static_boxes.emplace(handle, std::vector<JPH::BodyID>{body});
    return handle;
}

void PhysicsSystem::remove_static_boxes(std::uint32_t handle) {
    if (!impl_) {
        return;
    }
    const auto it = impl_->static_boxes.find(handle);
    if (it == impl_->static_boxes.end()) {
        return;
    }
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (const JPH::BodyID body : it->second) {
        JPH::AABox around;
        {
            const JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), body);
            if (lock.Succeeded()) {
                around = lock.GetBody().GetWorldSpaceBounds();
            }
        }
        bi.RemoveBody(body);
        bi.DestroyBody(body);
        if (around.IsValid()) { // wake what was leaning on it
            around.ExpandBy(JPH::Vec3::sReplicate(0.1f));
            bi.ActivateBodiesInAABox(around, JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter());
        }
    }
    impl_->static_boxes.erase(it);
}

bool PhysicsSystem::apply_force(World&, ObjectId id, Vec3 force, Vec3 point, bool impulse) {
    if (!impl_ || !finite(force) || !finite(point)) {
        return false;
    }
    const auto it = impl_->recs.find(id);
    if (it == impl_->recs.end()) {
        return false;
    }
    Impl::Rec& r = it->second;
    if (r.motion != JPH::EMotionType::Dynamic) {
        return true; // nothing to push
    }
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    const bool centre = point.x == 0 && point.y == 0 && point.z == 0;
    // Force units: a world unit is a centimetre, so a force of 100 units is 1 N (**likely**).
    const JPH::Vec3 f = to_jolt(force);
    if (impulse) {
        centre ? bi.AddImpulse(r.body, f) : bi.AddImpulse(r.body, f, JPH::RVec3(to_jolt(point)));
    } else {
        centre ? bi.AddForce(r.body, f) : bi.AddForce(r.body, f, JPH::RVec3(to_jolt(point)));
    }
    bi.ActivateBody(r.body);
    return true;
}

void PhysicsSystem::explode(World& world, ObjectId origin, float radius, float speed) {
    const std::uint32_t os = world.slot(origin);
    if (!impl_ || os == World::kNoSlot || !(radius > 0) || !std::isfinite(speed)) {
        return;
    }
    const Vec3 centre = world.position(os);
    JPH::BodyInterface& bi = impl_->system.GetBodyInterface();
    for (auto& [id, r] : impl_->recs) { // unordered, but each body only depends on itself
        if (r.motion != JPH::EMotionType::Dynamic || id == origin) {
            continue;
        }
        const Vec3 p = from_jolt(bi.GetCenterOfMassPosition(r.body));
        const float dx = p.x - centre.x, dy = p.y - centre.y, dz = p.z - centre.z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d >= radius) {
            continue;
        }
        const float k = speed * (1 - d / radius);
        // Away from the centre, and a lift so that things fly (**likely**).
        const float inv = d > 1e-3f ? 1 / d : 0.0f;
        const Vec3 dv{dx * inv * k, dy * inv * k, std::abs(dz * inv) * k + 0.5f * k};
        bi.SetLinearVelocity(r.body, bi.GetLinearVelocity(r.body) + to_jolt(dv));
        bi.ActivateBody(r.body);
    }
}

void PhysicsSystem::update(World& world, const model::Heightfield& terrain, float dt, PhysicsEvents& events,
                           const SurfaceHeight& water) {
    if (!impl_ || !(dt > 0)) {
        return;
    }
    Impl& im = *impl_;
    JPH::BodyInterface& bi = im.system.GetBodyInterface();
    im.ensure_ground(terrain);

    // 1. Objects gone, objects that moved without the physics.
    for (auto it = settings_.begin(); it != settings_.end();) {
        const ObjectId id = it->first;
        PhysicsSettings& s = it->second;
        const std::uint32_t slot = world.slot(id);
        if (slot == World::kNoSlot) {
            if (auto r = im.recs.find(id); r != im.recs.end()) {
                Impl::drop(bi, r->second);
                im.recs.erase(r);
            }
            it = settings_.erase(it);
            continue;
        }
        s.floating = false;
        if (auto r = im.recs.find(id); r != im.recs.end()) {
            Impl::Rec& rec = r->second;
            const Vec3 p = world.position(slot);
            const Mat3& rot = world.rotation(slot);
            if (p != rec.last_pos || rot != rec.last_rot) {
                if (rec.motion == JPH::EMotionType::Kinematic) {
                    bi.MoveKinematic(rec.body, to_jolt(p), to_quat(rot), dt);
                } else {
                    bi.SetPositionAndRotation(rec.body, to_jolt(p), to_quat(rot),
                                              rec.motion == JPH::EMotionType::Dynamic ? JPH::EActivation::Activate
                                                                                      : JPH::EActivation::DontActivate);
                }
                rec.last_pos = p;
                rec.last_rot = rot;
            }
            if (water && rec.motion == JPH::EMotionType::Dynamic && rec.mass > 0) {
                if (const auto z = water(p.x, p.y)) {
                    // Jolt clips the rotated shape against the water plane and applies the
                    // impulse at its displaced volume's centre. Use its recommended drag
                    // coefficients and limit the impulse to Jolt's own velocity bound.
                    const float factor = rec.displaced_mass / rec.mass * world.water_air(id).floatage;
                    const float limit = bi.GetMaxLinearVelocity(rec.body) / (kGravity * dt);
                    s.floating = bi.ApplyBuoyancyImpulse(
                        rec.body, to_jolt({p.x, p.y, *z}), JPH::Vec3::sAxisZ(), std::min(factor, limit),
                        0.5f, 0.01f, JPH::Vec3::sZero(), im.system.GetGravity(), dt);
                }
            }
        }
        s.touched = s.obb_touched = false;
        ++it;
    }

    std::erase_if(im.shapes,
                  [&world](const auto& entry) { return world.slot(entry.first) == World::kNoSlot; });

    // 2. Step.
    im.contacts.pairs.clear();
    im.contacts.impacts.clear();
    const int steps = std::max(1, static_cast<int>(std::ceil(dt / kStepLength - 1e-4f)));
    im.system.Update(dt, steps, &im.temp, &im.jobs);

    // 3. Moved bodies back into the world.
    for (auto& [id, rec] : im.recs) {
        if (rec.motion != JPH::EMotionType::Dynamic || !bi.IsActive(rec.body)) {
            continue;
        }
        const std::uint32_t slot = world.slot(id);
        if (slot == World::kNoSlot) {
            continue;
        }
        JPH::RVec3 p;
        JPH::Quat q;
        bi.GetPositionAndRotation(rec.body, p, q);
        const Vec3 wp = from_jolt(p);
        const Mat3 wr = from_quat(q);
        world.set_position(slot, wp);
        world.set_rotation(slot, wr);
        if (std::abs(wr.m[2][2]) < 0.999f) {
            world.set_flags(slot, world.flags(slot) & ~static_cast<std::uint32_t>(kUpright));
        }
        rec.last_pos = wp;
        rec.last_rot = wr;
    }

    // 4. Impacts (the hardest per pair), contacts, then timers.
    std::vector<Impact>& impacts = im.contacts.impacts;
    std::sort(impacts.begin(), impacts.end(), [](const Impact& l, const Impact& r) {
        if (l.a.value != r.a.value) {
            return l.a.value < r.a.value;
        }
        if (l.b.value != r.b.value) {
            return l.b.value < r.b.value;
        }
        return l.closing_speed > r.closing_speed;
    });
    impacts.erase(std::unique(impacts.begin(), impacts.end(),
                              [](const Impact& l, const Impact& r) { return l.a == r.a && l.b == r.b; }),
                  impacts.end());
    events.impacts.insert(events.impacts.end(), impacts.begin(), impacts.end());

    for (const auto& [a, b] : im.contacts.pairs) {
        for (const auto& [x, y] : {std::pair{a, b}, std::pair{b, a}}) {
            if (x == 0) {
                continue;
            }
            const auto it = settings_.find(ObjectId{x});
            if (it == settings_.end()) {
                continue;
            }
            it->second.touched = true;
            it->second.obb_touched = it->second.obb;
        }
        const auto sa = settings_.find(ObjectId{a}), sb = settings_.find(ObjectId{b});
        const bool want = (sa != settings_.end() && sa->second.contact_callback) ||
                          (sb != settings_.end() && sb->second.contact_callback);
        if (want) {
            // Each pair once per step in the event list, the lower id first (Jolt gives it in no order).
            events.contacts.push_back({ObjectId{std::min(a, b) == 0 ? std::max(a, b) : std::min(a, b)},
                                       ObjectId{std::min(a, b) == 0 ? 0 : std::max(a, b)}});
        }
    }
    std::sort(events.contacts.begin(), events.contacts.end(), [](const event::Contact& l, const event::Contact& r) {
        return std::pair{l.a, l.b} < std::pair{r.a, r.b};
    });
    events.contacts.erase(std::unique(events.contacts.begin(), events.contacts.end(),
                                      [](const event::Contact& l, const event::Contact& r) {
                                          return l.a == r.a && l.b == r.b;
                                      }),
                          events.contacts.end());
    for (auto& [id, s] : settings_) {
        if (s.event_steps == 0) continue;
        s.event_steps -= std::min(s.event_steps, static_cast<std::uint32_t>(steps));
        if (s.event_steps == 0) events.physics.push_back({id});
    }
}

bool PhysicsSystem::linear_velocity(ObjectId id, Vec3& out) const {
    if (!impl_) {
        return false;
    }
    const auto it = impl_->recs.find(id);
    if (it == impl_->recs.end()) {
        return false;
    }
    out = it->second.motion == JPH::EMotionType::Dynamic
              ? from_jolt(impl_->system.GetBodyInterface().GetLinearVelocity(it->second.body))
              : Vec3{};
    return true;
}

bool PhysicsSystem::angular_velocity(ObjectId id, Vec3& out) const {
    if (!impl_) {
        return false;
    }
    const auto it = impl_->recs.find(id);
    if (it == impl_->recs.end()) {
        return false;
    }
    // Radians per second: no length in it.
    const JPH::Vec3 w = it->second.motion == JPH::EMotionType::Dynamic
                            ? impl_->system.GetBodyInterface().GetAngularVelocity(it->second.body)
                            : JPH::Vec3::sZero();
    out = {w.GetX(), w.GetY(), w.GetZ()};
    return true;
}

bool PhysicsSystem::body_position(ObjectId id, Vec3& out) const {
    if (!impl_) {
        return false;
    }
    const auto it = impl_->recs.find(id);
    if (it == impl_->recs.end()) {
        return false;
    }
    out = from_jolt(impl_->system.GetBodyInterface().GetPosition(it->second.body));
    return true;
}

float PhysicsSystem::mass(ObjectId id) const {
    if (!impl_) {
        return 0;
    }
    const auto it = impl_->recs.find(id);
    return it == impl_->recs.end() ? 0.0f : it->second.mass;
}

bool PhysicsSystem::would_collide(const World& world, ObjectId id, Vec3 at) const {
    const std::uint32_t slot = world.slot(id);
    if (!impl_ || impl_->ground.IsInvalid() || slot == World::kNoSlot || !finite(at)) {
        return false;
    }
    JPH::RefConst<JPH::Shape> shape;
    JPH::BodyID self;
    JPH::ObjectLayer layer = kBodyLayerBase;
    if (const auto it = impl_->recs.find(id); it != impl_->recs.end()) {
        self = it->second.body;
        layer = it->second.layer;
        const JPH::BodyLockRead lock(impl_->system.GetBodyLockInterface(), self);
        if (!lock.Succeeded()) {
            return false;
        }
        shape = lock.GetBody().GetShape();
    } else if (const auto own = impl_->shapes.find(id); own != impl_->shapes.end()) {
        shape = make_shaped(own->second);
    } else {
        shape = make_box(box_of(world, slot).half);
    }
    const JPH::RMat44 at_transform =
        JPH::RMat44::sRotationTranslation(to_quat(world.rotation(slot)), JPH::RVec3(to_jolt(at)));
    // The shape's centre of mass, not its origin, is what Jolt places.
    const JPH::RMat44 com = at_transform * JPH::RMat44::sTranslation(shape->GetCenterOfMass());
    JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hit;
    const JPH::IgnoreSingleBodyFilter body_filter(self);
    const JPH::DefaultBroadPhaseLayerFilter bp(impl_->vs_broad, layer);
    const JPH::DefaultObjectLayerFilter ol(impl_->pairs, layer);
    impl_->system.GetNarrowPhaseQuery().CollideShape(shape, JPH::Vec3::sOne(), com, JPH::CollideShapeSettings(),
                                                     JPH::RVec3::sZero(), hit, bp, ol, body_filter);
    return hit.HadHit();
}

} // namespace oe::sim

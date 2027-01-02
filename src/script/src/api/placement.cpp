// Where objects are and how they stand: virtual objects, rotation matrices, the player an
// object belongs to and the path it follows.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <cmath>
#include <cstdint>
#include <numbers>
#include <tuple>
#include <utility>
#include <vector>

namespace oe::legacy_api {
namespace {

sim::Simulation* bound(const Actor& a, sim::ObjectId& id, std::uint32_t& slot) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    slot = s && id ? s->world().slot(id) : sim::World::kNoSlot;
    return slot != sim::World::kNoSlot ? s : nullptr;
}

void set_rotation(const GameObject& obj, const Mat3& rotation) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    if (!bound(obj, id, slot)) {
        return;
    }
    for (const auto& row : rotation.m) {
        for (const float v : row) {
            if (!std::isfinite(v)) {
                return;
            }
        }
    }
    bridge::execute(sim::cmd::SetRotation{id,
                                          {rotation.m[0][0], rotation.m[0][1], rotation.m[0][2]},
                                          {rotation.m[1][0], rotation.m[1][1], rotation.m[1][2]},
                                          {rotation.m[2][0], rotation.m[2][1], rotation.m[2][2]}});
}

} // namespace

bool GameObject::IsCollidingWithVirtualObject(const char* name) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    return s && name && s->colliding_with_virtual_object(id, bridge::area_query_name(*s, name));
}

namespace Game {

bool CollectObstaclesOnVirtualObject(const char* name, GameObjectList& out, unsigned int actor_types) {
    const sim::Simulation* s = bridge::simulation();
    std::vector<bridge::HandleItem> items;
    const auto area = s && name ? bridge::area_query_name(*s, name) : std::string_view{};
    if (s && name && s->has_virtual_object(area)) {
        for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
            const auto type = static_cast<unsigned int>(bridge::actor_type_of(s->world().kind(slot)));
            const sim::ObjectId id = s->world().id(slot);
            if ((actor_types & type) != 0 && s->colliding_with_virtual_object(id, area)) {
                items.push_back({bridge::kObject, id.value});
            }
        }
    }
    const bool any = !items.empty();
    std::tie(out.oe_list_id_, out.oe_list_gen_) = bridge::alloc_list(std::move(items));
    return any;
}

} // namespace Game

// The matrix row by row, as Math::EulerToMatrix makes it.
void GameObject::GetRotation(float& a, float& b, float& c, float& d, float& e, float& f, float& g, float& h,
                             float& i) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    const Mat3 r = s ? s->world().rotation(slot) : Mat3::identity();
    a = r.m[0][0], b = r.m[0][1], c = r.m[0][2];
    d = r.m[1][0], e = r.m[1][1], f = r.m[1][2];
    g = r.m[2][0], h = r.m[2][1], i = r.m[2][2];
}

void GameObject::SetRotation(float a, float b, float c, float d, float e, float f, float g, float h, float i) {
    set_rotation(*this, Mat3{{{{a, b, c}, {d, e, f}, {g, h, i}}}});
}

void GameObject::SetRotation(const GameObject* other) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    if (bridge::valid_ptr(other)) {
        if (const sim::Simulation* s = bound(*other, id, slot)) {
            const Mat3 r = s->world().rotation(slot);
            set_rotation(*this, r);
        }
    }
}

// Faces the direction on the ground; a zero or vertical one changes nothing.
void GameObject::SetLookatDir(float x, float y, float) {
    const float length = std::hypot(x, y);
    if (!(length > 1e-6f) || !std::isfinite(length)) {
        return;
    }
    const float c = x / length;
    const float s = y / length;
    set_rotation(*this, Mat3{{{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}}});
}

void GameObject::SetLookatDir(Vector& direction) {
    SetLookatDir(direction.x, direction.y, direction.z);
}

// KH opens and closes doors by opposite angles from their placed orientation. Only
// heading (second argument) is seen in the surveyed scripts. See docs/sim.md.
void GameObject::PushActionRotateTarget(ActionInsertMode mode, Actor* target, float pitch, float heading,
                                        float roll, float seconds) {
    const auto id = bridge::as_object(*this);
    const auto other = bridge::valid_ptr(target) ? bridge::as_object(*target) : sim::kNoObject;
    if (!id || !other || !std::isfinite(pitch) || !std::isfinite(heading) || !std::isfinite(roll) ||
        !std::isfinite(seconds)) {
        return;
    }
    constexpr float rad = std::numbers::pi_v<float> / 180.0f;
    bridge::execute(sim::cmd::RotateTarget{id, other, {roll * rad, pitch * rad, heading * rad}, seconds,
                                            bridge::insert_mode(mode)});
}

// Positions and rotations take effect at once here. A person is put on the floor under it;
// other objects apply their SetPlacement mode if set, or snap to nearby ground.
void GameObject::UpdatePlacement() {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    if (!s) {
        return;
    }
    // Before SetPosition a new person still has a placeholder at the map origin.
    const bool is_person = s->world().kind(slot) == sim::ObjectKind::Person;
    if (is_person && (s->world().flags(slot) & sim::kUnplaced)) {
        return;
    }
    if (const auto found = bridge::placement().find(id.value); found != bridge::placement().end()) {
        if (found->second != PLACEMENT_NONE) {
            bridge::set_position(id, s->world().position(slot));
        }
        return;
    }
    oe::Vec3 at = s->world().position(slot);
    const float floor = is_person ? s->floor_height_near(at) : s->ground_height(at.x, at.y);
    const float diff = std::fabs(at.z - floor);
    if (std::isfinite(floor) && diff > 1.0f && (is_person || diff < 200.0f)) {
        at.z = floor;
        bridge::execute(sim::cmd::SetPosition{id, at});
    }
}

int GameObject::GetPlayerMP() const {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    if (!s) {
        return 0;
    }
    // Legacy multiplayer scripts index player arrays from zero. Engine seat 0
    // means unowned, and the host is seat 1.
    const auto owner = s->world().owner(slot).value;
    return static_cast<int>(s->is_multiplayer() && owner ? owner - 1 : owner);
}

void GameObject::SetPlayerMP(int player) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const auto* s = bound(*this, id, slot);
    if (s && player >= 0) {
        const auto seat = static_cast<std::uint32_t>(player) + (s->is_multiplayer() ? 1u : 0u);
        if (seat <= sim::kMaxPlayerId) {
            bridge::execute(sim::cmd::SetOwner{id, sim::PlayerId{seat}});
        }
    }
}

// KH and Montana pass NULL to ask about any path, e.g. before cancelling a patrol.
bool GameObject::HasObjectPath(const char* name) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    const sim::Mover* m = s ? s->world().mover(id) : nullptr;
    if (!m) {
        return false;
    }
    const auto matches = [&](std::uint32_t index) {
        return index < s->paths().size() && (!name || bridge::equal_ci(s->paths()[index].name, name));
    };
    if (m->object_path >= 0 && matches(static_cast<std::uint32_t>(m->object_path))) {
        return true;
    }
    for (const sim::Action& a : m->actions) {
        if (a.type == sim::Action::Type::FollowPath && matches(a.path)) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api

// How an object sits on the floor, **likely** as the editor's placement: it is applied when a
// script moves the object. The map's own objects are already placed, so setting it moves nothing.
namespace oe::legacy_api {

void GameObject::SetPlacement(FloorPlacement mode) {
    if (bridge::refused_in_hook("GameObject::SetPlacement")) return;
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        bridge::placement()[id.value] = static_cast<int>(mode);
    }
}

void GameObject::SetPlacementNone() { SetPlacement(PLACEMENT_NONE); }

namespace bridge {

// AUBMP starts a person well above a free spot. Only extend the search on first
// placement over walkable ground. Later moves can deliberately put someone on a roof.
static bool can_drop_person(const sim::Simulation& s, sim::ObjectId id, Vec3 ground) {
    const auto* mover = s.world().mover(id);
    return mover && !mover->house && !mover->vehicle && !mover->staged_in_building &&
           (s.grid().empty() || s.grid().passable(mover->params.mover_class, ground.x, ground.y)) &&
           !s.water_at(ground);
}

void set_position(sim::ObjectId id, oe::Vec3 position) {
    sim::Simulation* s = simulation();
    const auto slot = s ? s->world().slot(id) : sim::World::kNoSlot;
    if (slot == sim::World::kNoSlot) {
        return;
    }
    const bool person = s->world().kind(slot) == sim::ObjectKind::Person;
    const bool new_person = person && (s->world().flags(slot) & sim::kUnplaced);
    int mode = new_person ? PLACEMENT_CUSTOM_PLACEMENT : PLACEMENT_NONE;
    if (const auto found = placement().find(id.value); found != placement().end()) {
        mode = found->second;
    } else if (const model::UnitPrototype* u = s->unit(id)) {
        mode = u->placement;
    }
    const bool to_floor = (mode >= PLACEMENT_AXISALIGNED && mode <= PLACEMENT_ALIGNED_SAMPLED) ||
                          mode == PLACEMENT_CUSTOM_PLACEMENT;
    bool placed = false;
    if (to_floor && std::isfinite(position.z)) {
        const float floor = person ? s->floor_height_near(position) : s->ground_height_near(position);
        const bool near_or_below = position.z < floor + 200.0f;
        const bool drop = new_person && mode == PLACEMENT_CUSTOM_PLACEMENT && !near_or_below &&
                          can_drop_person(*s, id, {position.x, position.y, floor});
        if (std::isfinite(floor) && (near_or_below || drop)) {
            position.z = floor;
            placed = true;
        }
    }
    execute(sim::cmd::SetPosition{id, position});
    if (!placed || mode == PLACEMENT_AXISALIGNED || person) {
        return;
    }
    // Tilted with the slope, keeping the way it faces.
    constexpr float kStep = 50.0f;
    const float dx = (s->ground_height(position.x + kStep, position.y) -
                      s->ground_height(position.x - kStep, position.y)) / (2 * kStep);
    const float dy = (s->ground_height(position.x, position.y + kStep) -
                      s->ground_height(position.x, position.y - kStep)) / (2 * kStep);
    const float n = std::sqrt(dx * dx + dy * dy + 1.0f);
    const oe::Vec3 up{-dx / n, -dy / n, 1.0f / n};
    const auto& r = s->world().rotation(slot).m;
    const float heading = std::atan2(r[1][0], r[0][0]);
    oe::Vec3 f{std::cos(heading), std::sin(heading), 0};
    const float along = f.x * up.x + f.y * up.y;
    f = {f.x - up.x * along, f.y - up.y * along, -up.z * along};
    const float length = std::hypot(f.x, f.y, f.z);
    if (!(length > 1e-3f)) {
        return;
    }
    f = {f.x / length, f.y / length, f.z / length};
    const oe::Vec3 left{up.y * f.z - up.z * f.y, up.z * f.x - up.x * f.z, up.x * f.y - up.y * f.x};
    execute(sim::cmd::SetRotation{id, {f.x, left.x, up.x}, {f.y, left.y, up.y}, {f.z, left.z, up.z}});
}

} // namespace bridge
} // namespace oe::legacy_api

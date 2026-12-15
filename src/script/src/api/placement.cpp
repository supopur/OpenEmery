// Where objects are and how they stand: virtual objects, rotation matrices, the player an
// object belongs to and the path it follows.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <cmath>
#include <cstdint>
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
    return s && name && s->colliding_with_virtual_object(id, name);
}

namespace Game {

bool CollectObstaclesOnVirtualObject(const char* name, GameObjectList& out, unsigned int actor_types) {
    const sim::Simulation* s = bridge::simulation();
    std::vector<bridge::HandleItem> items;
    if (s && name && s->has_virtual_object(name)) {
        for (std::uint32_t slot = 0; slot < s->world().size(); ++slot) {
            const auto type = static_cast<unsigned int>(bridge::actor_type_of(s->world().kind(slot)));
            const sim::ObjectId id = s->world().id(slot);
            if ((actor_types & type) != 0 && s->colliding_with_virtual_object(id, name)) {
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

// Positions and rotations take effect at once here; there is nothing to update.
void GameObject::UpdatePlacement() {}

int GameObject::GetPlayerMP() const {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    return s ? static_cast<int>(s->world().owner(slot).value) : 0;
}

void GameObject::SetPlayerMP(int player) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    if (player >= 0 && bound(*this, id, slot)) {
        bridge::execute(sim::cmd::SetOwner{id, sim::PlayerId{static_cast<std::uint32_t>(player)}});
    }
}

// **likely**: the object follows, or has queued, the map path of this name.
bool GameObject::HasObjectPath(const char* name) {
    sim::ObjectId id;
    std::uint32_t slot = 0;
    const sim::Simulation* s = bound(*this, id, slot);
    const sim::Mover* m = s ? s->world().mover(id) : nullptr;
    if (!m || !name) {
        return false;
    }
    for (const sim::Action& a : m->actions) {
        if (a.type == sim::Action::Type::FollowPath && a.path < s->paths().size() &&
            bridge::equal_ci(s->paths()[a.path].name, name)) {
            return true;
        }
    }
    return false;
}

} // namespace oe::legacy_api

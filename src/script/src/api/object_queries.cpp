// GameObject queries and speed: distances, prototype names, speed, idle/waiting,
// destination, relative-to-world transform and lookat direction.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace oe::legacy_api {
namespace {

std::uint32_t object_slot(const GameObject& obj, sim::Simulation*& out_sim) {
    out_sim = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(obj);
    if (!out_sim || !id) {
        return sim::World::kNoSlot;
    }
    return out_sim->world().slot(id);
}

const sim::Mover* mover_of(const GameObject& obj) {
    sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(obj);
    return s && id ? s->world().mover(id) : nullptr;
}

std::string_view prototype_stem(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    if (slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    constexpr std::string_view kExt = ".e4p";
    if (path.size() >= kExt.size() && bridge::equal_ci(path.substr(path.size() - kExt.size()), kExt)) {
        path.remove_suffix(kExt.size());
    }
    return path;
}

} // namespace

float GameObject::Distance(float x, float y, float z) {
    if (!IsValid()) {
        return 0.0f;
    }
    const Vector p = bridge::position_of(*this);
    const float dx = p.x - x;
    const float dy = p.y - y;
    const float dz = p.z - z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float GameObject::Distance(GameObject* other) {
    if (!IsValid() || !bridge::valid_ptr(other) || !other->IsValid()) {
        return 0.0f;
    }
    const Vector b = bridge::position_of(*other);
    return Distance(b.x, b.y, b.z);
}

float GameObject::Distance(GameObject& other) {
    return Distance(&other);
}

float GameObject::DistanceXY(GameObject* other) {
    if (!IsValid() || !bridge::valid_ptr(other) || !other->IsValid()) {
        return 0.0f;
    }
    const Vector a = bridge::position_of(*this);
    const Vector b = bridge::position_of(*other);
    return std::hypot(b.x - a.x, b.y - a.y);
}

float GameObject::DistanceXY(GameObject& other) {
    return DistanceXY(&other);
}

// The prototype's `Name` (confirmed: BFERF and KH name their siren sounds after it); the
// file name's stem where the file cannot be read or gives none.
const char* GameObject::GetPrototypeName() {
    sim::Simulation* s = nullptr;
    const std::uint32_t slot = object_slot(*this, s);
    if (slot == sim::World::kNoSlot) {
        return "";
    }
    const std::string& proto = s->world().prototype(slot);
    if (const auto& name = script::detail::prototype_names(proto).name; !name.empty()) {
        return bridge::intern_name(name);
    }
    const std::string_view stem = prototype_stem(proto);
    return stem.empty() ? "" : bridge::intern_name(stem);
}

const char* GameObject::GetModelFileName() {
    sim::Simulation* s = nullptr;
    const std::uint32_t slot = object_slot(*this, s);
    if (slot == sim::World::kNoSlot) {
        return "";
    }
    const std::string& model = s->world().model(slot);
    // World::model only stores a ChangeModel override.
    if (!model.empty()) return bridge::intern_name(model);
    return bridge::intern_name(script::detail::prototype_names(s->world().prototype(slot)).model);
}

const char* GameObject::GetPrototypeFileName() {
    sim::Simulation* s = nullptr;
    const std::uint32_t slot = object_slot(*this, s);
    if (slot == sim::World::kNoSlot) {
        return "";
    }
    const std::string& proto = s->world().prototype(slot);
    return proto.empty() ? "" : bridge::intern_name(proto);
}

// **likely**: the top speed SetSpeed sets (or the unit's own), in m/s, also while it stands; 0
// for an object that cannot move. Every script that calls it passes the value back to SetSpeed
// (KH: `SetSpeed(GetSpeed() + 3)`, `SetSpeed(GetSpeed() * 0.6f)`, its parking command keeps the
// speed in a childID to restore it), which only makes sense for the set speed, not the present one.
float GameObject::GetSpeed() {
    const sim::Mover* m = mover_of(*this);
    return m ? m->params.max_speed / bridge::kUnitsPerScriptSpeed : 0.0f;
}

void GameObject::SetSpeed(float speed) {
    if (const sim::ObjectId id = bridge::as_object(*this); id && std::isfinite(speed)) {
        bridge::execute(sim::cmd::SetMaxSpeed{id, std::max(0.0f, speed) * bridge::kUnitsPerScriptSpeed});
    }
}

// A unit can still be moving after its queue empties.
bool GameObject::IsIdle() const {
    if (!IsValid()) {
        return false;
    }
    const sim::Mover* m = mover_of(*this);
    return !m || m->actions.empty();
}

// The wait test compares the front action class, even before its first update.
bool GameObject::IsWaiting() const {
    const sim::Mover* m = mover_of(*this);
    return m && !m->actions.empty() && m->actions.front().type == sim::Action::Type::Wait &&
           m->actions.front().mode == static_cast<std::uint8_t>(sim::cmd::WaitKind::Wait);
}

// For script compatibility, return false even when all three outputs are filled.
// The choice of route endpoint or queued target is still an approximation.
bool GameObject::GetDestination(float& x, float& y, float& z) const {
    const sim::Mover* m = mover_of(*this);
    if (!m) {
        return false;
    }
    if (!m->route.empty()) {
        const Vec3& dest = m->route.back().position;
        x = dest.x;
        y = dest.y;
        z = dest.z;
    } else if (!m->actions.empty()) {
        const sim::Action& a = m->actions.front();
        if (a.type == sim::Action::Type::Move || a.type == sim::Action::Type::Fly ||
            a.type == sim::Action::Type::MoveWithHose) {
            x = a.target.x;
            y = a.target.y;
            z = a.target.z;
        }
    }
    return false;
}

Vector GameObject::RelativeToWorldPosition(const Vector& rel) const {
    sim::Simulation* s = nullptr;
    const std::uint32_t slot = object_slot(*this, s);
    if (slot == sim::World::kNoSlot) {
        return {};
    }
    const Vec3 p = s->world().position(slot);
    const Mat3& r = s->world().rotation(slot);
    return bridge::vec_to_legacy({
        p.x + r.m[0][0] * rel.x + r.m[0][1] * rel.y + r.m[0][2] * rel.z,
        p.y + r.m[1][0] * rel.x + r.m[1][1] * rel.y + r.m[1][2] * rel.z,
        p.z + r.m[2][0] * rel.x + r.m[2][1] * rel.y + r.m[2][2] * rel.z,
    });
}

// Forward (+X) axis of the object's rotation matrix in world space.
Vector GameObject::GetLookatDir() {
    sim::Simulation* s = nullptr;
    const std::uint32_t slot = object_slot(*this, s);
    if (slot == sim::World::kNoSlot) {
        return {};
    }
    const Mat3& r = s->world().rotation(slot);
    const float dx = r.m[0][0];
    const float dy = r.m[1][0];
    const float dz = r.m[2][0];
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len <= 1e-6f) {
        return bridge::vec_to_legacy({1.0f, 0.0f, 0.0f});
    }
    return bridge::vec_to_legacy({dx / len, dy / len, dz / len});
}

void GameObject::GetLookatDir(float& x, float& y, float& z) {
    const Vector dir = GetLookatDir();
    x = dir.x;
    y = dir.y;
    z = dir.z;
}

} // namespace oe::legacy_api

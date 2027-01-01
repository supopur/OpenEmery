// Scripted object animation and attached children (Stage S5): SetAnimation & co, the
// children of a prototype (particle effects, doors, wheels) and vehicle door animations.
// Reads come from sim::World::anim_state and the unit prototype (children, animations);
// every change is a sim command. The viewer plays what World::anim_state says.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace oe::legacy_api {

void GameObject::StartParticleEffect() {
    if (const auto id = bridge::as_object(*this)) bridge::execute(sim::cmd::SwitchParticles{id, true});
}

void GameObject::StopParticleEffect() {
    if (const auto id = bridge::as_object(*this)) bridge::execute(sim::cmd::SwitchParticles{id, false});
}

namespace {

struct Bound {
    sim::Simulation* sim = nullptr;
    sim::ObjectId id;
    const model::UnitPrototype* unit = nullptr;
    explicit operator bool() const { return sim && id; }
};

Bound bind(const Actor& a) {
    Bound b;
    b.sim = bridge::simulation();
    b.id = bridge::as_object(a);
    if (b.sim && b.id) {
        if (b.sim->world().slot(b.id) == sim::World::kNoSlot) {
            b.id = sim::kNoObject;
        } else {
            b.unit = b.sim->unit(b.id);
        }
    }
    return b;
}

std::string lower(std::string_view s) {
    std::string r(s);
    std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return r;
}

// The child called `name` (ASCII case ignored), or null.
const model::UnitChild* find_child(const Bound& b, const char* name) {
    if (!b.unit || !name) {
        return nullptr;
    }
    for (const model::UnitChild& c : b.unit->children) {
        if (bridge::equal_ci(c.name, name)) {
            return &c;
        }
    }
    return nullptr;
}

// The child numbered `id` (its ID in the prototype), or null.
const model::UnitChild* find_child(const Bound& b, int id) {
    if (!b.unit) {
        return nullptr;
    }
    for (const model::UnitChild& c : b.unit->children) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}

// A child is on if a script said so, else as the prototype makes it; a vehicle has all of
// them.
bool child_enabled(const Bound& b, const model::UnitChild& c) {
    const auto& over = b.sim->world().anim_state(b.id).children;
    const auto it = over.find(lower(c.name));
    if (it != over.end()) {
        return it->second;
    }
    return c.instantiate ||
           (!c.mesh && b.sim->world().kind(b.sim->world().slot(b.id)) == sim::ObjectKind::Vehicle);
}

Vec3 child_position(const Bound& b, const model::UnitChild& c) {
    Vec3 at = c.position;
    const auto& transforms = b.sim->world().anim_state(b.id).transforms;
    if (const auto it = transforms.find(lower(c.name)); it != transforms.end()) {
        at.x += it->second.offset.x;
        at.y += it->second.offset.y;
        at.z += it->second.offset.z;
    }
    return at;
}

void play_door(const Actor& self, const std::string& door, bool open, float duration, GameObject* person) {
    const Bound b = bind(self);
    if (!b || !std::isfinite(duration)) {
        return;
    }
    const sim::ObjectId pid = bridge::valid_ptr(person) ? bridge::as_object(*person) : sim::kNoObject;
    bridge::execute(sim::cmd::PlayDoorAnimation{b.id, door, open, duration, pid});
}

std::string door_key(DoorActionType type) {
    return "type:" + std::to_string(static_cast<int>(type));
}

} // namespace

// --- GameObject: animation ----------------------------------------------------------

// **likely**: an object has the animations its prototype lists in `<animations>`; a person
// also has every clip of the shared person animation set (a mod adds its own there).
bool GameObject::HasAnimation(const char* name) {
    const Bound b = bind(*this);
    if (!b || !name) {
        return false;
    }
    if (b.unit && std::any_of(b.unit->animations.begin(), b.unit->animations.end(),
                              [&](const std::string& a) { return bridge::equal_ci(a, name); })) {
        return true;
    }
    return b.sim->world().kind(b.sim->world().slot(b.id)) == sim::ObjectKind::Person && b.sim->has_person_clip(name);
}

void GameObject::SetAnimation(const char* name) {
    if (const Bound b = bind(*this); b && name) {
        bridge::execute(sim::cmd::SetObjectAnimation{b.id, sim::cmd::AnimOp::Play, name, 0, true});
    }
}

// **likely**: the second flag says whether the animation goes on playing from that time.
void GameObject::SetAnimationTime(float time, bool play) {
    if (const Bound b = bind(*this); b && std::isfinite(time)) {
        bridge::execute(sim::cmd::SetObjectAnimation{b.id, sim::cmd::AnimOp::SetTime, {}, time, play});
    }
}

void GameObject::StopAnimation() {
    if (const Bound b = bind(*this)) {
        bridge::execute(sim::cmd::SetObjectAnimation{b.id, sim::cmd::AnimOp::Stop, {}, 0, false});
    }
}

// The animation set by SetAnimation, else the one a SwitchAnim action started.
bool GameObject::IsCurrentAnimation(const char* name) {
    const Bound b = bind(*this);
    if (!b || !name) {
        return false;
    }
    const sim::Mover* m = b.sim->world().mover(b.id);
    if (!m) {
        const auto& set = b.sim->world().anim_state(b.id).animation;
        return !set.empty() && bridge::equal_ci(set, name);
    }
    if (const auto clip = sim::Simulation::action_clip(*m)) {
        return bridge::equal_ci(b.sim->animation_name(clip), name);
    }
    if (m->animation != 0) {
        return bridge::equal_ci(b.sim->animation_name(m->animation), name);
    }
    if (!m->actions.empty() && m->actions.front().started && m->speed == 0) {
        const auto type = m->actions.front().type;
        if (type == sim::Action::Type::Extinguish || type == sim::Action::Type::Cool) {
            if (m->equipment & model::kEquipFireHose) return bridge::equal_ci(name, "usehose");
            if (m->equipment & model::kEquipFireExtinguisher) return bridge::equal_ci(name, "useextinguis");
        } else if (type == sim::Action::Type::Heal) {
            return bridge::equal_ci(name, "treatinjured1");
        } else if (type == sim::Action::Type::UseEquipment) {
            if (m->equipment & model::kEquipFireAxe) return bridge::equal_ci(name, "useaxe");
            if (m->equipment & model::kEquipChainsaw) return bridge::equal_ci(name, "usesaw");
            if (m->equipment & model::kEquipShears) return bridge::equal_ci(name, "usescissors");
        }
    }
    return false;
}

bool GameObject::IsAnimationFinished() const {
    const Bound b = bind(*this);
    if (!b) {
        return true;
    }
    const sim::Mover* m = b.sim->world().mover(b.id);
    if (m && !m->actions.empty() && m->actions.front().type == sim::Action::Type::SwitchAnim) {
        return false;
    }
    const auto& anim = b.sim->world().anim_state(b.id);
    if (!anim.animation.empty() && anim.playing) {
        return false;
    }
    return true;
}

// A temporary interruption. Without explicit seconds, use one pass of a known person clip.
// The last flag's meaning is unknown.
void GameObject::PushActionInterruptAnim(ActionInsertMode mode, const char* name) {
    if (const Bound b = bind(*this); b && name) {
        bridge::execute(sim::cmd::SwitchAnim{b.id, name, bridge::insert_mode(mode), 0.0f});
    }
}

void GameObject::PushActionInterruptAnim(ActionInsertMode mode, const char* name, float time, bool) {
    if (const Bound b = bind(*this); b && name) {
        const float duration = std::isfinite(time) && time > 0 ? time : 0.0f;
        bridge::execute(sim::cmd::SwitchAnim{b.id, name, bridge::insert_mode(mode), duration});
    }
}

// --- GameObject: children ---------------------------------------------------------

bool GameObject::HasChild(const char* name) const {
    const Bound b = bind(*this);
    const auto* child = find_child(b, name);
    if (!child) return false;
    if (child->mesh) return true;
    // Mission scripts identify specific scenery placements by their optional
    // attachments. Other placements of the same prototype can omit them.
    const auto& world = b.sim->world();
    if (world.kind(world.slot(b.id)) == sim::ObjectKind::Object && !b.sim->created_by_command(b.id)) {
        return child_enabled(b, *child);
    }
    return true;
}

void GameObject::SetChildEnabled(const char* name, bool enabled) {
    if (const Bound b = bind(*this); b && name && find_child(b, name)) {
        bridge::execute(sim::cmd::SetChildEnabled{b.id, name, enabled});
    }
}

bool GameObject::IsChildEnabled(const char* name) {
    const Bound b = bind(*this);
    const model::UnitChild* c = b ? find_child(b, name) : nullptr;
    return c && child_enabled(b, *c);
}

bool GameObject::IsChildEnabled(int id) {
    const Bound b = bind(*this);
    const model::UnitChild* c = b ? find_child(b, id) : nullptr;
    return c && child_enabled(b, *c);
}

// **likely**: the child's place in the world (its prototype position carried by the object's
// position and rotation); the zero vector for an unknown child.
Vector GameObject::GetChildPosition(int id) const {
    const Bound b = bind(*this);
    const model::UnitChild* c = b ? find_child(b, id) : nullptr;
    return c ? RelativeToWorldPosition(bridge::vec_to_legacy(child_position(b, *c))) : Vector{};
}

Vector GameObject::GetChildPosition(const char* name) const {
    const Bound b = bind(*this);
    const model::UnitChild* c = b ? find_child(b, name) : nullptr;
    if (c) return RelativeToWorldPosition(bridge::vec_to_legacy(child_position(b, *c)));

    // A queued equipment approach can ask for a compartment absent on
    // this variant of the truck. Use its normal equipment door in that
    // case only. Ordinary missing-child probes still get a zero vector.
    if (b && bridge::is_kind(*this, sim::ObjectKind::Vehicle)) {
        const auto* caller = b.sim->world().mover(bridge::action_caller());
        if (caller && std::ranges::any_of(caller->actions, [&](const auto& action) {
                return action.type == sim::Action::Type::GetEquipment && action.other == b.id;
            })) {
            return bridge::borrow_game_object(b.id)->GetTargetPoint(
                bridge::borrow_game_object(caller->id), TARGET_EQUIPMENTDOOR);
        }
    }
    return {};
}

// --- Vehicle: door animations ----------------------------------------------------------

// **likely**: the third argument is the person using the door; the time is in seconds.
void Vehicle::PlayAnimOpenDoor(DoorActionType type, float seconds, GameObject* user) {
    play_door(*this, door_key(type), true, seconds, user);
}

void Vehicle::PlayAnimCloseDoor(DoorActionType type, float seconds, GameObject* user) {
    play_door(*this, door_key(type), false, seconds, user);
}

void Vehicle::PlayAnimOpenDoor(const char* name, float seconds, GameObject* user) {
    if (name) {
        play_door(*this, lower(name), true, seconds, user);
    }
}

void Vehicle::PlayAnimCloseDoor(const char* name, float seconds, GameObject* user) {
    if (name) {
        play_door(*this, lower(name), false, seconds, user);
    }
}

} // namespace oe::legacy_api

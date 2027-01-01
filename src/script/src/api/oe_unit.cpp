// OpenEmery OEUnit namespace (api/openemery/unit.json): reads what the original API can only set
// (docs/modding/openemery-api.md "OEUnit"). A NULL, removed or wrong object reads as false,
// zero or "".
#include "api/bridge.hpp"

#include "legacy_api.hpp"

namespace oe::legacy_api::OEUnit {
namespace {

sim::ObjectId object_of(const GameObject* object) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !object || !bridge::valid_ptr(object)) {
        return {};
    }
    const sim::ObjectId id = bridge::as_object(*object);
    return id && s->world().exists(id) ? id : sim::ObjectId{};
}

bool has_flag(const GameObject* object, std::uint32_t flag) {
    const sim::ObjectId id = object_of(object);
    if (!id) {
        return false;
    }
    const sim::World& world = bridge::simulation()->world();
    return (world.flags(world.slot(id)) & flag) != 0;
}

const sim::Mover* mover_of(const GameObject* object) {
    const sim::ObjectId id = object_of(object);
    return id ? bridge::simulation()->world().mover(id) : nullptr;
}

const sim::CombatState* combat_of(const Person* person) {
    const sim::ObjectId id = object_of(person);
    return id ? &bridge::simulation()->world().combat(id) : nullptr;
}

} // namespace

int GetMeshChildCount(GameObject* o) {
    int count = 0;
    if (const auto id = object_of(o)) {
        if (const auto* unit = bridge::simulation()->unit(id)) {
            for (const auto& child : unit->children)
                if (child.mesh)
                    ++count;
        }
    }
    return count;
}

const char* GetMeshChildName(GameObject* o, int index) {
    if (const auto id = object_of(o); id && index >= 0) {
        if (const auto* unit = bridge::simulation()->unit(id)) {
            for (const auto& child : unit->children) {
                if (child.mesh && index-- == 0)
                    return bridge::intern_name(child.name);
            }
        }
    }
    return "";
}

bool SetChildTransform(GameObject* o, const char* name, const Vector& offset, const Vector& rotation) {
    const auto id = object_of(o);
    return id && name &&
           bridge::try_execute(sim::cmd::SetChildTransform{id, name, bridge::vec_from_legacy(offset),
                                                           bridge::vec_from_legacy(rotation)});
}

// Switched on by a script, or by the night.
bool IsHeadLightOn(GameObject* o) {
    const sim::ObjectId id = object_of(o);
    if (!id) {
        return false;
    }
    const sim::LightState& l = bridge::simulation()->world().lights(id);
    return l.head || l.auto_head;
}

// What SetSelectable says, not whether a player could select it now.
bool IsSelectable(GameObject* o) {
    return object_of(o) && !has_flag(o, sim::kNotSelectable);
}

bool IsHighlighted(GameObject* o) {
    return has_flag(o, sim::kHighlighted);
}

int GetMaxPassengers(GameObject* o) {
    const sim::Mover* m = mover_of(o);
    return m ? static_cast<int>(m->max_passengers) : 0;
}

int GetMaxTransports(GameObject* o) {
    const sim::Mover* m = mover_of(o);
    return m ? static_cast<int>(m->max_transports) : 0;
}

// The siren sound of the prototype or of an active part; "" without one.
const char* GetSirenFile(GameObject* o) {
    const sim::ObjectId id = object_of(o);
    return bridge::intern_name(id ? bridge::simulation()->siren_sound(id) : std::string());
}

// The three below: what SetShootRange, -Power and -Frequency set (metres, power, milliseconds);
// 0 when nothing set it and the engine's default applies.
float GetShootRange(Person* p) {
    const sim::CombatState* c = combat_of(p);
    return c ? c->range / bridge::kShootRangeScale : 0.0f;
}

float GetShootPower(Person* p) {
    const sim::CombatState* c = combat_of(p);
    return c ? c->power : 0.0f;
}

float GetShootFrequency(Person* p) {
    const sim::CombatState* c = combat_of(p);
    return c ? c->interval * 1000.0f : 0.0f;
}

} // namespace oe::legacy_api::OEUnit

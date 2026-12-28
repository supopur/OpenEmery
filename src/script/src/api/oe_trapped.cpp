// OpenEmery OETrapped namespace (api/openemery/trapped.json): a person enclosed in a vehicle
// (docs/modding/openemery-api.md). The engine holds them inside; whether and when they can
// get out is the mod's rule. NULL, removed or wrong objects give false or an invalid Person.
#include "api/vehicle_ref.hpp"

#include "legacy_api.hpp"

#include <algorithm>

namespace oe::legacy_api::OETrapped {
namespace {

sim::ObjectId enclosed_in(sim::ObjectId vehicle) {
    const sim::Mover* mover = vehicle ? bridge::simulation()->world().mover(vehicle) : nullptr;
    return mover ? mover->enclosed_person : sim::ObjectId{};
}

sim::ObjectId person_ref(const Person* who) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !who || !bridge::valid_ptr(who)) {
        return {};
    }
    const sim::ObjectId id = bridge::as_object(*who);
    if (!id || !s->world().exists(id) || s->world().kind(s->world().slot(id)) != sim::ObjectKind::Person) {
        return {};
    }
    return id;
}

} // namespace

bool Put(GameObject* v, Person* who) {
    const sim::ObjectId vehicle = vehicle_ref(v);
    const sim::ObjectId person = person_ref(who);
    if (!vehicle || !person || enclosed_in(vehicle)) {
        return false;
    }
    bridge::execute(sim::cmd::SetEnclosedPerson{vehicle, person});
    return enclosed_in(vehicle) == person;
}

Person Get(GameObject* v) {
    Person out;
    const sim::ObjectId person = enclosed_in(vehicle_ref(v));
    if (person && bridge::simulation()->world().exists(person)) {
        out.oe_id_ = person.value;
        out.oe_kind_ = bridge::kObject;
    }
    return out;
}

bool Free(GameObject* v) {
    const sim::ObjectId vehicle = vehicle_ref(v);
    if (!enclosed_in(vehicle)) {
        return false;
    }
    return bridge::try_execute(sim::cmd::FreeEnclosedPerson{vehicle});
}

bool HasPerson(GameObject* v) {
    const sim::ObjectId person = enclosed_in(vehicle_ref(v));
    return person && bridge::simulation()->world().exists(person);
}

bool IsTrapped(Person* who) {
    const sim::ObjectId person = person_ref(who);
    if (!person) {
        return false;
    }
    const sim::World& world = bridge::simulation()->world();
    const auto movers = world.movers();
    return std::any_of(movers.begin(), movers.end(),
                       [&](const sim::Mover& m) { return m.enclosed_person == person; });
}

} // namespace oe::legacy_api::OETrapped

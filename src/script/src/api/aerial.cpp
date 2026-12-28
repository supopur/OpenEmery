#include "api/bridge.hpp"
#include "legacy_api.hpp"
#include "oe/sim/simulation.hpp"

namespace oe::legacy_api::OEAerial {
namespace {
sim::ObjectId id(Actor* obj) {
    return obj && bridge::valid_ptr(obj) ? bridge::as_object(*obj) : sim::kNoObject;
}
const sim::AerialState* state(GameObject* v) {
    auto* s = bridge::simulation();
    return s ? s->aerial(id(v)) : nullptr;
}
bool issue(GameObject* v, const char* op, Actor* target = nullptr, Vec3 point = {}) {
    auto* s = bridge::simulation();
    if (!s || !id(v) || !op)
        return false;
    const auto player = s->script_player() != sim::kNoPlayer ? s->script_player() : sim::kSystemPlayer;
    return bridge::try_execute(sim::cmd::AerialOrder{id(v), id(target), player, op, point});
}
} // namespace
bool Order(GameObject* v, const char* op) {
    return issue(v, op);
}
bool Aim(GameObject* v, const Vector& point, Actor* target) {
    return issue(v, "aim", target, bridge::vec_from_legacy(point));
}
bool Operate(GameObject* v, GameObject* person) {
    return issue(v, "operate", person);
}
bool Staffed(GameObject* v) {
    return state(v) && state(v)->attendant;
}
Vector Station(GameObject* v, bool feed) {
    auto* s = bridge::simulation();
    return bridge::vec_to_legacy(s ? s->aerial_station(id(v), feed) : Vec3{});
}
bool Feed(GameObject* v, GameObject* person) {
    return issue(v, "feed", person);
}
bool Monitor(GameObject* v, Actor* target) {
    return issue(v, "monitor", target);
}
const char* Status(GameObject* v) {
    return state(v) ? state(v)->status.c_str() : "parked";
}
bool Active(GameObject* v) {
    return state(v) && state(v)->active();
}
bool Ready(GameObject* v) {
    return state(v) && state(v)->ready();
}
bool Slow(GameObject* v) {
    return state(v) && state(v)->slow;
}
bool Firing(GameObject* v) {
    return state(v) && state(v)->fire;
}
bool HasJib(GameObject* v) {
    auto* s = bridge::simulation();
    auto* u = s ? s->unit(id(v)) : nullptr;
    return u && u->aerial && u->aerial->jib_limit > 0;
}
bool Fed(GameObject* v) {
    auto* s = bridge::simulation();
    auto* hose = s ? s->hose_of(id(v)) : nullptr;
    return hose && hose->size == sim::HoseSize::B;
}
Vector Basket(GameObject* v) {
    return bridge::vec_to_legacy(state(v) ? state(v)->basket : Vec3{});
}
float Lift(GameObject* v) {
    return state(v) ? state(v)->lift : 0;
}
} // namespace oe::legacy_api::OEAerial

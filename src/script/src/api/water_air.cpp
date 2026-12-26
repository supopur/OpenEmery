// Water and air (Stage S5): landing stages, diving, boats, rescue helicopters and bridge
// points. State lives in sim::World / sim::Simulation (water_air.hpp); every change goes
// through a sim command.
#include "api/bridge.hpp"
#include "oe/model/vehicle_type.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <cmath>

namespace oe::legacy_api {
namespace {

constexpr float kLandingReach = 300; // likely: a click this far outside a stage's circle still finds it
constexpr float kBridgeSiteReach = 300; // likely: how far from a bridge site still means that site

sim::Simulation* sim_of(const Actor& a, sim::ObjectId& id) {
    sim::Simulation* s = bridge::simulation();
    id = bridge::as_object(a);
    return s && id && s->world().exists(id) ? s : nullptr;
}

GameObject object_handle(sim::ObjectId id) {
    GameObject g;
    if (id) {
        g.oe_id_ = id.value;
        g.oe_kind_ = bridge::kObject;
    }
    return g;
}

void push(sim::cmd::WaterAirAction c) {
    bridge::execute(std::move(c));
}

void set_value(sim::ObjectId id, sim::WaterAirValue what, float v) {
    bridge::execute(sim::cmd::SetWaterAir{id, what, v});
}

// likely: the point of a stage where a boat floats is `factor` radii out from the centre along the
// stage's direction (towards the water); a negative factor goes the other way.
oe::Vec3 stage_point(const sim::LandingStage& s, float factor) {
    const float len = std::hypot(s.direction.x, s.direction.y);
    const float dx = len > 1e-4f ? s.direction.x / len : 0.0f, dy = len > 1e-4f ? s.direction.y / len : 0.0f;
    return {s.centre.x + dx * s.radius * factor, s.centre.y + dy * s.radius * factor, s.centre.z};
}

// Shared by the Vector and the three-float overloads: finds the stage near `pos` and rewrites it.
int find_stage(const Vehicle& v, bool trailer, bool free_only, Vector& pos, float factor) {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(v, id);
    if (!s) {
        return -1;
    }
    const auto click = bridge::vec_from_legacy(pos);
    const auto* st = s->nearest_landing_stage(trailer, click, kLandingReach, free_only);
    if (!st && !trailer && !free_only) {
        // Some maps only have trailer stages, and the anchor command accepts both types.
        st = s->nearest_landing_stage(true, click, kLandingReach, false);
        if (!st || !s->landing_point(*st, factor)) return -1;
    }
    if (!st) {
        return -1;
    }
    pos = bridge::vec_to_legacy(s->landing_point(*st, factor).value_or(stage_point(*st, factor)));
    return static_cast<int>(st->id);
}

int in_stage(const Vehicle& v, bool trailer, Vector& pos, float factor) {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(v, id);
    if (!s) {
        return -1;
    }
    const oe::Vec3 p = s->world().position(s->world().slot(id));
    for (const sim::LandingStage& st : s->landing_stages()) {
        if (st.active && st.trailer == trailer && std::hypot(p.x - st.centre.x, p.y - st.centre.y) <= st.radius) {
            pos = bridge::vec_to_legacy(stage_point(st, factor));
            return static_cast<int>(st.id);
        }
    }
    return -1;
}

} // namespace

// --- Game --------------------------------------------------------------------

bool Game::ExistsFreeLandingStage(bool trailer) {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::LandingStage& st : s->landing_stages()) {
        if (st.trailer == trailer && s->landing_stage_free(st)) {
            return true;
        }
    }
    return false;
}

bool Game::ExistsDiveArea() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->exists_dive_area();
}

bool Game::IsSubmergible(const Vector& pos) {
    const sim::Simulation* s = bridge::simulation();
    return s && s->is_submergible(bridge::vec_from_legacy(pos));
}

bool Game::ExistsFreeBridgeInstallPoint() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return false;
    }
    for (const sim::BridgePoint& p : s->bridge_points()) {
        if (s->bridge_point_free(p)) {
            return true;
        }
    }
    return false;
}

bool Game::ExistsEmptyFGRR_RL() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->mission_counter_positive("Empty FGRR_RL");
}

bool Game::ExistsEmptyFGRR_TRL() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->mission_counter_positive("Empty FGRR_TRL");
}

// --- GameObject --------------------------------------------------------------

bool GameObject::IsInsideWater() const {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    return s && s->inside_water(id);
}

void GameObject::SetInsideWater(bool inside) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id) {
        set_value(id, sim::WaterAirValue::InsideWater, inside ? 1.0f : 0.0f);
    }
}

void GameObject::SetFloatage(float floatage) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && std::isfinite(floatage)) {
        set_value(id, sim::WaterAirValue::Floatage, floatage);
    }
}

// likely: a laid bridge (set by the bridge layer) or an object whose prototype is called a bridge.
bool GameObject::IsBridge() const {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    if (!s) {
        return false;
    }
    if (s->world().water_air(id).is_bridge) {
        return true;
    }
    const std::string& proto = s->world().prototype(s->world().slot(id));
    return bridge::starts_with_ci(proto.substr(proto.find_last_of("/\\") == std::string::npos ? 0 : proto.find_last_of("/\\") + 1), "bridge");
}

// likely: the id of the bridge point the object lies on, -1 if none.
int GameObject::GetBridgeInstallPoint() {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    if (!s) {
        return -1;
    }
    const oe::Vec3 p = s->world().position(s->world().slot(id));
    for (const sim::BridgePoint& b : s->bridge_points()) {
        if (std::hypot(p.x - b.centre.x, p.y - b.centre.y) <= kBridgeSiteReach) {
            return static_cast<int>(b.id);
        }
    }
    return -1;
}

void GameObject::PushActionJump(ActionInsertMode mode, const Vector& point, bool) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        sim::cmd::PushOrder c;
        c.object = id;
        c.kind = sim::OrderKind::Jump;
        c.point = bridge::vec_from_legacy(point);
        c.insert = bridge::insert_mode(mode);
        bridge::execute(std::move(c));
    }
}

void GameObject::PushActionDive(ActionInsertMode mode, float seconds) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push({id, sim::WaterAirKind::Dive, sim::kNoObject, seconds, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionEmptyBoat(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push({id, sim::WaterAirKind::EmptyBoat, sim::kNoObject, 0, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionLiftWithRope(ActionInsertMode mode, Actor* target) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && bridge::valid_ptr(target)) {
        push({id, sim::WaterAirKind::LiftWithRope, bridge::as_object(*target), 0, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionLetDownEngineer(ActionInsertMode mode) {
    if (const sim::ObjectId id = bridge::as_object(*this)) {
        push({id, sim::WaterAirKind::LetDownEngineer, sim::kNoObject, 0, bridge::insert_mode(mode)});
    }
}

void GameObject::PushActionHeliFollow(ActionInsertMode mode, Actor* target) {
    const sim::ObjectId id = bridge::as_object(*this);
    if (id && bridge::valid_ptr(target)) {
        push({id, sim::WaterAirKind::HeliFollow, bridge::as_object(*target), 0, bridge::insert_mode(mode)});
    }
}

// --- Vehicle -----------------------------------------------------------------

// A click on the span selects the site. Return the bank nearest the
// truck, keeping this independent of the order of the stored endpoints.
int Vehicle::GetBridgeInstallPoint(Vector& pos) const {
    sim::ObjectId id;
    const auto* s = sim_of(*this, id);
    if (!s || s->bridge_layer_empty(id)) return -1;
    const auto truck = s->world().position(s->world().slot(id));
    const auto click = bridge::vec_from_legacy(pos);
    const sim::BridgePoint* best = nullptr;
    float distance = kBridgeSiteReach;
    for (const auto& site : s->bridge_points()) {
        const float dx = site.end.x - site.start.x, dy = site.end.y - site.start.y;
        const float len = dx * dx + dy * dy;
        const float x = click.x - site.start.x, y = click.y - site.start.y;
        const float t = len > 0 ? std::clamp((x * dx + y * dy) / len, 0.f, 1.f) : 0;
        const float d = std::hypot(x - dx * t, y - dy * t);
        if (d < distance && s->bridge_point_free(site)) {
            distance = d;
            best = &site;
        }
    }
    if (!best) return -1;
    const auto reach = [&](Vec3 p) { return std::hypot(truck.x - p.x, truck.y - p.y); };
    pos = bridge::vec_to_legacy(reach(best->start) <= reach(best->end) ? best->start : best->end);
    return static_cast<int>(best->id);
}

int Vehicle::GetBridgeInstallPoint(float& x, float& y, float& z) {
    Vector p{x, y, z};
    const int id = GetBridgeInstallPoint(p);
    x = p.x;
    y = p.y;
    z = p.z;
    return id;
}

// likely: the bridge layer (FGRB) carries its bridge until it has laid it.
bool Vehicle::IsFGRBEmpty() {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    return s && s->vehicle_type(id) == model::vehicle_type::kBridgeLayer && s->bridge_layer_empty(id);
}

float Vehicle::GetValidLandingAngle(GameObject* obj, const Vector& pos) const {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    if (!s) {
        return -1;
    }
    const sim::ObjectId clicked = bridge::valid_ptr(obj) ? bridge::as_object(*obj) : sim::kNoObject;
    return s->valid_landing_angle(id, clicked, bridge::vec_from_legacy(pos));
}

// This older coordinate overload also returns an angle. Its invalid-caller result is zero.
float Vehicle::IsValidLandingPosition(GameObject* obj, float x, float y, float z) const {
    sim::ObjectId id;
    const auto* s = sim_of(*this, id);
    if (!s || !sim::is_service_helicopter(s->vehicle_type(id))) return 0;
    return GetValidLandingAngle(obj, Vector(x, y, z));
}

bool Vehicle::IsValidEngineerDropPosition(GameObject*, const Vector& pos) const {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    return s && s->valid_engineer_drop(id, bridge::vec_from_legacy(pos));
}

int Vehicle::FindLandingStage(bool trailer, Vector& pos, float factor) const {
    return find_stage(*this, trailer, true, pos, factor);
}

int Vehicle::FindLandingStage(bool trailer, float& x, float& y, float& z, float factor) {
    Vector p(x, y, z);
    const int r = find_stage(*this, trailer, true, p, factor);
    x = p.x;
    y = p.y;
    z = p.z;
    return r;
}

bool Vehicle::FindLandingStageFMB(Vector& pos, float factor) const {
    return find_stage(*this, false, false, pos, factor) >= 0;
}

bool Vehicle::FindLandingStageFMB(float& x, float& y, float& z, float factor) {
    Vector p(x, y, z);
    const bool r = find_stage(*this, false, false, p, factor) >= 0;
    x = p.x;
    y = p.y;
    z = p.z;
    return r;
}

int Vehicle::IsInLandingStage(bool trailer, Vector& pos, float factor) const {
    return in_stage(*this, trailer, pos, factor);
}

int Vehicle::IsInLandingStage(bool trailer, float& x, float& y, float& z, float factor) {
    Vector p(x, y, z);
    const int result = in_stage(*this, trailer, p, factor);
    x = p.x;
    y = p.y;
    z = p.z;
    return result;
}

bool Vehicle::HasEngineerOnBoard() const {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    return s && s->has_engineer_on_board(id);
}

GameObject Vehicle::GetFollowTarget() const {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    return object_handle(s ? s->follow_target(id) : sim::kNoObject);
}

// The handle of the rotor sound, for Audio::SetVolume; 0 while the rotor is silent.
int Vehicle::GetHeliSound() {
    sim::ObjectId id;
    const sim::Simulation* s = sim_of(*this, id);
    const sim::Mover* m = s ? s->world().mover(id) : nullptr;
    return m ? static_cast<int>(m->rotor_sound) : 0;
}

} // namespace oe::legacy_api

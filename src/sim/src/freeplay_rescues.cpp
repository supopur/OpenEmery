// Free play water and window rescues use authored approach paths and upper-floor markers.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {
constexpr float kUnitsPerMetre = 50;
constexpr std::uint32_t kMegaphone = 1u << 10;
constexpr std::uint32_t kLocked = 1u << 1;
constexpr int kCivilianPanic = 6;

float seconds(const model::FreeplayEventDef& def, const char* key, float fallback) {
    const auto value = def.param_float(key, fallback);
    return std::isfinite(value) ? std::max(0.f, value) : fallback;
}

bool jumping(const Mover& m) {
    return std::ranges::any_of(m.actions, [](const auto& a) {
        return a.type == Action::Type::Order && static_cast<OrderKind>(a.mode) == OrderKind::Jump;
    });
}
} // namespace

void Simulation::start_water_rescue(const model::FreeplayEventDef& def) {
    if (freeplay_.water || grid_.empty()) return;
    // The default is already in world units. Only an explicit override is in metres.
    const float range = def.param_float("MaxDistance", 1) * kUnitsPerMetre;
    if (!std::isfinite(range) || range < 0) return;
    ObjectId person;
    std::size_t count = 0;
    for (const auto& p : persons_.all()) {
        // An elevated approach can cross cells marked as water on the ground.
        if (freeplay_.reserved_for_rescue(p.id) || !event_civilian(p.id)) continue;
        if (rng_index(freeplay_.rng, ++count) == 0) person = p.id;
    }
    if (!person) return;
    const auto path = nearest_event_path(world_.position(world_.slot(person)), "drowning", range);
    if (!path) return;
    const auto& route = paths_[*path];
    if (route.mode > 1) return;
    const auto n = route.points.size();
    const auto end = route.points[route.mode == 1 ? 0 : n - 1];
    const auto d = end - route.points[route.mode == 1 ? 1 : n - 2];
    const float length = std::hypot(d.x, d.y, d.z);
    if (!std::isfinite(length) || length <= 0) return;

    // The tracker aims beyond and below the bank. Jump resolves the actual
    // impact against the liquid when it starts, after the approach.
    auto landing = end + d * (200.f / length);
    const auto cell = grid_.cell_at(landing.x, landing.y);
    if (!cell || !grid_.water_cell(*cell) || grid_.deck_height(landing.x, landing.y)) return;
    landing.z -= 600;
    cmd::PathOptions options;
    options.id = *path + 1;
    const auto before = action_serial_;
    apply(CommandMessage{kSystemPlayer, cmd::FollowPath{person, route.name, ActionInsert::NewList, options}});
    if (action_serial_ != before)
        freeplay_.water = FreeplayState::WaterRescue{person, landing, action_serial_, def};
}

// A walker that has got nowhere for this long is blocked: the scene is given up, so that
// it does not hold back every other call.
bool Simulation::approach_stalled(Vec3 at, Vec3& progress, double& progress_at) const {
    constexpr float kStep = 50;
    constexpr double kPatience = 30;
    if (progress_at < 0 || distance_xy(at, progress) > kStep) {
        progress = at;
        progress_at = time();
        return false;
    }
    return time() - progress_at > kPatience;
}

void Simulation::update_water_approach() {
    auto& scene = *freeplay_.water;
    const auto* m = world_.mover(scene.person);
    if (scene.jumping) {
        if (m && jumping(*m)) return;
        const auto* p = persons_.find(scene.person);
        if (m && p && p->drowning() && !p->dead && inside_water(scene.person))
            scene.event = announce_freeplay_event(scene.definition, scene.person, world_.position(m->slot));
        if (!scene.event) freeplay_.water.reset();
        return;
    }
    const bool following = m && !m->actions.empty() && m->actions.front().serial == scene.approach;
    if (!event_civilian(scene.person) || (scene.approach && !following)) {
        if (following) apply(CommandMessage{kSystemPlayer, cmd::ClearActions{scene.person}});
        freeplay_.water.reset();
        return;
    }
    if (scene.approach) {
        if (waits_at_crossing(*m)) {
            scene.progress_at = -1;
            return;
        }
        if (approach_stalled(world_.position(m->slot), scene.progress, scene.progress_at)) {
            apply(CommandMessage{kSystemPlayer, cmd::ClearActions{scene.person}});
            freeplay_.water.reset();
        }
        return;
    }
    scene.jumping = true;
    cmd::PushOrder jump;
    jump.object = scene.person;
    jump.kind = OrderKind::Jump;
    jump.point = scene.landing;
    apply(CommandMessage{kSystemPlayer, jump});
}

void Simulation::start_window_rescue(const model::FreeplayEventDef& def) {
    if (freeplay_.window) return;
    ObjectId marker, house;
    std::size_t count = 0;
    for (const auto id : freeplay_.window_markers) {
        const auto* m = world_.mover(id);
        if (!m || !(world_.flags(m->slot) & kHidden)) continue;
        // A window can be above the floor bounds used for ordinary residents.
        const auto home = m->house ? m->house : open_house_at(world_.position(m->slot));
        const auto slot = world_.slot(home);
        if (slot == World::kNoSlot || world_.kind(slot) != ObjectKind::OpenHouse ||
            (world_.flags(slot) & (kHidden | kUnplaced)) || fire_.destroyed(home) ||
            fire_.is_burning(home) || house_jumppad(home) ||
            (freeplay_.bank_scene && freeplay_.bank_scene->house == home) ||
            (freeplay_.hostage_scene && freeplay_.hostage_scene->house == home)) continue;
        if (rng_index(freeplay_.rng, ++count) == 0) {
            marker = id;
            house = home;
        }
    }
    if (!marker) return;

    // The marker is reusable, including after a casualty has left the map.
    const auto slot = world_.slot(marker);
    const auto at = world_.position(slot);
    std::string prototype = world_.prototype(slot);
    if (const auto list = setup_.compat.lists.find("window_civilians"); list != setup_.compat.lists.end()) {
        std::size_t choices = 0;
        for (const auto& name : list->second) {
            if (std::ranges::any_of(setup_.units, [&](const auto& item) {
                    return same_command_name(item.first, name);
                }) && rng_index(freeplay_.rng, ++choices) == 0) prototype = name;
        }
    }
    const auto person = world_.next_id();
    const auto angle = heading_of(world_.rotation(slot));
    apply(CommandMessage{kSystemPlayer, cmd::Spawn{ObjectKind::Person, prototype, "person_comitts_suicide",
                                                  at, angle, kNoPlayer}});
    if (!world_.mover(person)) return;
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{person, PersonValue::Role,
                                                            static_cast<float>(PersonRole::Civilian)}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
        person, cmd::BehaviourSetting::EnteredHouse, 0, false, {}, house}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
        person, cmd::BehaviourSetting::Behaviour, kCivilianPanic, false, {}}});
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{person, cmd::AnimOp::Play, "panic"}});
    const auto event = announce_freeplay_event(def, person, at);
    if (!event) {
        apply(CommandMessage{kSystemPlayer, cmd::Remove{person}});
        return;
    }
    const float wait = seconds(def, "WaitingTime", 120);
    const float chance = std::clamp(def.param_float("ChanceChangeMind", 25), 0.f, 100.f) / 100;
    const auto flags = object_flags(house);
    freeplay_.window = FreeplayState::WindowRescue{person, house, event, chance,
        seconds(def, "WaitingTimeIncrease", 300), wait > 0 ? time() + wait : 0, !(flags & kMegaphone)};
    if (!(flags & kMegaphone))
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{house, flags | kMegaphone}});
    if (const auto* u = unit(house); u && u->entrance_door() && !(flags & kLocked))
        apply(CommandMessage{kSystemPlayer, cmd::SetHouseState{house, u->entrance_door()->id, true, false}});
}

void Simulation::negotiate_window_rescue(ObjectId house) {
    auto& scene = freeplay_.window;
    if (!scene || scene->house != house || scene->leave_at > 0 || house_jumppad(house)) return;
    const auto* p = persons_.find(scene->person);
    const auto* m = world_.mover(scene->person);
    if (!m || !p || m->house != house || p->dead || p->injured || p->led_by || p->carried_by) return;
    if (rng_unit(freeplay_.rng) >= scene->chance) {
        if (scene->deadline > 0) scene->deadline += scene->extension;
        return;
    }
    scene->leave_at = time() + 10;
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{scene->person, cmd::AnimOp::Play, "idle"}});
    apply(CommandMessage{kSystemPlayer, cmd::Wait{scene->person, 10, ActionInsert::NewList}});
}

bool Simulation::rescue_finished(const ActiveFreeplayEvent& event, bool& success) {
    const auto id = event.target;
    const auto* p = persons_.find(id);
    const auto* m = world_.mover(id);
    const bool water = freeplay_.water && freeplay_.water->event == event.id;
    auto& fail_at = water ? freeplay_.water->fail_at : freeplay_.window->fail_at;
    success = fail_at < 0;
    if (!p || !m || freeplay_.rescued.contains(id)) return true;
    if (p->dead) {
        success = false;
        return remove_dead_after_delay(id, fail_at);
    }
    if (p->injured || p->carried_by || p->led_by || m->vehicle) return false;
    if (water) {
        if (p->drowning()) return false;
        success = false;
        return true;
    }

    auto& scene = *freeplay_.window;
    if (!m->house) return !jumping(*m);
    if (!world_.exists(scene.house)) {
        success = false;
        return true;
    }
    if (scene.leave_at > 0) {
        if (time() < scene.leave_at) return false;
        apply(CommandMessage{kSystemPlayer, cmd::Remove{id}});
        return true;
    }
    if (house_jumppad(scene.house)) return false;
    if (scene.deadline > 0 && time() >= scene.deadline) {
        // A temporary order can defer the fall, but cannot cancel the deadline.
        if (!m->actions.empty()) return false;
        scene.deadline = 0;
        const auto at = world_.position(m->slot);
        const auto angle = heading_of(world_.rotation(m->slot));
        Vec3 landing{at.x + 150 * std::cos(angle), at.y + 150 * std::sin(angle), 0};
        landing.z = ground_height(landing.x, landing.y);
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
            id, cmd::BehaviourSetting::EnteredHouse, 0, false, {}}});
        apply(CommandMessage{kSystemPlayer, cmd::SetPosition{id, landing}});
        apply(CommandMessage{kSystemPlayer, cmd::KillPerson{id, InjuryReason::Unknown}});
        success = false;
        return remove_dead_after_delay(id, fail_at);
    }
    return false;
}

void Simulation::close_window_rescue() {
    const auto& scene = *freeplay_.window;
    if (scene.added_megaphone && world_.exists(scene.house)) {
        const auto flags = object_flags(scene.house) & ~kMegaphone;
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{scene.house, flags}});
    }
    if (const auto* p = persons_.find(scene.person); p && !p->dead) {
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectAnimation{scene.person, cmd::AnimOp::Stop, {}}});
        if (p->behaviour == kCivilianPanic)
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
                scene.person, cmd::BehaviourSetting::Behaviour, 0, false, {}}});
    }
    if (world_.exists(scene.person)) freeplay_.temporary_people.insert(scene.person);
    freeplay_.rescued.erase(scene.person);
    freeplay_.window.reset();
}
} // namespace oe::sim

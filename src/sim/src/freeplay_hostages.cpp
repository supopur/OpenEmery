// Free play hostage taking. The dispatcher learns about it only after the crossing.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {
constexpr std::uint32_t kMegaphone = 1u << 10;
constexpr std::uint32_t kLocked = 1u << 1;

bool available(const Simulation& sim, ObjectId house) {
    const auto& world = sim.world();
    const auto slot = world.slot(house);
    const auto* u = sim.unit(house);
    return slot != World::kNoSlot && !(world.flags(slot) & (kHidden | kUnplaced)) &&
           !(sim.object_flags(house) & kLocked) && !sim.fire().is_burning(house) &&
           !sim.fire().destroyed(house) && u && u->entrance_door() && u->has_ground_entrance();
}
} // namespace

void Simulation::start_hostage_taking(const model::FreeplayEventDef& def) {
    if (freeplay_.hostage_scene) return;
    const float range = def.param_float("MaxDistance", 50) * 50;
    if (!std::isfinite(range) || range <= 0) return;

    std::vector<ObjectId> houses;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        if (world_.kind(s) != ObjectKind::OpenHouse || world_.owner(s) != kNoPlayer ||
            !same_command_name(world_.name(s), "hostages")) continue;
        const auto house = world_.id(s);
        if (!available(*this, house)) continue;
        unsigned count = 0;
        bool marker = false;
        for (const auto& m : world_.movers()) {
            if (m.house != house || !event_civilian(m.id, house)) continue;
            ++count;
            marker |= same_command_name(world_.name(m.slot), "house_person");
        }
        // The base map has a single designated resident per site. There is no
        // indoor pedestrian traffic yet to supply the second person there.
        if (count >= 2 || marker) houses.push_back(house);
    }
    if (houses.empty()) return;

    ObjectId suspect, house;
    std::size_t candidates = 0;
    for (const auto& p : persons_.all()) {
        if (!event_civilian(p.id) || (freeplay_.track && freeplay_.track->person == p.id)) continue;
        const auto* m = world_.mover(p.id);
        if (std::ranges::find(m->actions, Action::Type::EnterHouse, &Action::type) != m->actions.end())
            continue;
        ObjectId nearby;
        std::size_t count = 0;
        for (const auto id : houses) {
            const auto d = world_.position(m->slot) - world_.position(world_.slot(id));
            if (std::hypot(d.x, d.y, d.z) < range && rng_index(freeplay_.rng, ++count) == 0) nearby = id;
        }
        if (nearby && rng_index(freeplay_.rng, ++candidates) == 0) {
            suspect = p.id;
            house = nearby;
        }
    }
    if (!suspect) return;
    const auto front = house_door_point(house, unit(house)->entrance_door()->id, 60);
    if (!front) return;
    auto& scene = freeplay_.hostage_scene.emplace();
    scene.suspect = suspect;
    scene.house = house;
    scene.definition = def;
    scene.deadline = time() + 60;
    apply(CommandMessage{kSystemPlayer, cmd::MoveTo{suspect, *front}});
    scene.approach = action_serial_;
    apply(CommandMessage{kSystemPlayer, cmd::EnterHouse{suspect, house, ActionInsert::Append}});
    scene.entry = action_serial_;
}

void Simulation::update_hostage_entry() {
    auto& scene = *freeplay_.hostage_scene;
    const auto guard = scene.suspect, house = scene.house;
    const auto* m = world_.mover(guard);
    const bool own = m && !m->actions.empty() && (m->actions.front().serial == scene.approach ||
                                                  m->actions.front().serial == scene.entry);
    if (!m || !available(*this, house) || time() >= scene.deadline || !event_civilian(guard, m->house) ||
        (m->house != house && !own)) {
        if (own) apply(CommandMessage{kSystemPlayer, cmd::ClearActions{guard}});
        freeplay_.hostage_scene.reset();
        return;
    }
    if (m->house != house) return;
    for (const auto& p : persons_.all()) {
        if (p.id != guard && event_civilian(p.id, house)) scene.residents.push_back({p.id, p.behaviour});
    }
    if (scene.residents.empty()) {
        apply(CommandMessage{kSystemPlayer, cmd::LeaveHouse{guard, house}});
        freeplay_.hostage_scene.reset();
        return;
    }

    for (const auto& h : scene.residents) {
        apply(CommandMessage{kSystemPlayer, cmd::ClearActions{h.person}});
        apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
            h.person, cmd::BehaviourSetting::Behaviour, kBehaviourCivilianHostage, false, {}}});
    }
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{guard, PersonValue::Role,
                                                            static_cast<float>(PersonRole::Gangster)}});
    apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
        guard, cmd::BehaviourSetting::Behaviour, static_cast<float>(GangsterBehaviour::GuardHostage),
        false, {}}});
    apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{guard, model::kEquipPistol}});
    const auto target = world_.position(world_.slot(scene.residents.front().person));
    apply(CommandMessage{kSystemPlayer, cmd::TurnTo{guard, target}});
    apply(CommandMessage{kSystemPlayer, cmd::SwitchAnim{guard, "pistoltarget", ActionInsert::Append}});
    scene.added_megaphone = !(object_flags(house) & kMegaphone);
    if (scene.added_megaphone)
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{house, object_flags(house) | kMegaphone}});
    scene.event = announce_freeplay_event(scene.definition, guard, world_.position(world_.slot(house)));
}

void Simulation::release_hostages() {
    const auto& scene = *freeplay_.hostage_scene;
    for (const auto& h : scene.residents) {
        const auto* p = persons_.find(h.person);
        if (p && !p->dead && p->role == PersonRole::Civilian && p->behaviour == kBehaviourCivilianHostage) {
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonBehaviour{
                p->id, cmd::BehaviourSetting::Behaviour, static_cast<float>(h.previous_behaviour), false, {}}});
        }
    }
    if (scene.added_megaphone && world_.exists(scene.house)) {
        const auto flags = object_flags(scene.house) & ~kMegaphone;
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{scene.house, flags}});
    }
    freeplay_.hostage_scene.reset();
}
} // namespace oe::sim

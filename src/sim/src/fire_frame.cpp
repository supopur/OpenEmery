#include "oe/sim/fire_frame.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <variant>

namespace oe::sim {
namespace {

const FireEmitter* emitter_of(const Snapshot& s, FireId fire) {
    const auto it = std::lower_bound(s.fire_emitters.begin(), s.fire_emitters.end(), fire,
                                     [](const FireEmitter& e, FireId id) { return e.fire < id; });
    return it != s.fire_emitters.end() && it->fire == fire ? &*it : nullptr;
}

} // namespace

model::FireType fire_type(FireCategory category) {
    switch (category) {
    case FireCategory::Car:
    case FireCategory::Lorry:
    case FireCategory::Tyres:
    case FireCategory::Plastic:
        return model::FireType::Plastic;
    case FireCategory::Tree:
    case FireCategory::Bush:
    case FireCategory::Grass:
        return model::FireType::Vegetation;
    case FireCategory::Petrol:
    case FireCategory::Oil:
    case FireCategory::Fryer:
    case FireCategory::Explosion:
        return model::FireType::Liquid;
    case FireCategory::Gas:
        return model::FireType::Gas;
    case FireCategory::Electrical:
        return model::FireType::Electrical;
    case FireCategory::Metal:
        return model::FireType::Metal;
    case FireCategory::Standard:
    case FireCategory::Room:
    case FireCategory::Building:
    case FireCategory::Person:
    case FireCategory::Count:
        break;
    }
    return model::FireType::Solid;
}

model::AgentKind agent_kind(Agent agent) {
    switch (agent) {
    case Agent::FoamA:
    case Agent::FoamB:
    case Agent::WetChemical:
        return model::AgentKind::Foam;
    case Agent::CO2:
        return model::AgentKind::CO2;
    case Agent::Powder:
    case Agent::PowderD:
        return model::AgentKind::Powder;
    case Agent::WaterJet:
    case Agent::WaterSpray:
    case Agent::Count:
        break;
    }
    return model::AgentKind::Water;
}

float agent_spray(Agent agent) {
    return agent == Agent::WaterSpray ? 1.0f : 0.0f;
}

std::uint64_t write_fire_frame(const Snapshot& snapshot, const PlaceOf& place_of, std::uint64_t seen,
                               model::FireFrame& out) {
    out.clear();
    out.simulation_time = snapshot.time;
    for (const auto& actor : snapshot.objects) {
        if (actor.action == static_cast<unsigned>(Action::Type::Order) + 1 &&
            actor.pose.mode == static_cast<unsigned>(OrderKind::ScoutHouse) &&
            actor.pose.phase == kScoutAreaPhase && !(actor.flags & (kHidden | kUnplaced)))
            out.scans.push_back({actor.id.value, actor.position});
    }
    out.emitters.reserve(snapshot.fire_emitters.size());
    for (const FireEmitter& e : snapshot.fire_emitters) {
        model::FireEmitter f;
        f.id = e.fire.value;
        f.position = e.position;
        f.radius = std::max(e.size, 30.0f);
        f.intensity = std::clamp(e.intensity, 0.0f, 1.0f);
        // The sim's smoke is soot per second against a big fire's (a car gives ~0.3, a burning
        // house 1): the effects read 0..1 as thin..thick, so lift the low end (square root) and
        // keep a lick of smoke on anything that burns.
        f.smoke = std::clamp(std::sqrt(std::max(e.smoke, 0.0f)), e.intensity > 0.0f ? 0.2f : 0.0f, 1.0f);
        f.type = fire_type(e.category);
        f.inside = e.inside;
        out.emitters.push_back(f);
    }
    out.streams.reserve(snapshot.agent_jets.size());
    for (const AgentJet& j : snapshot.agent_jets) {
        model::AgentStream s;
        s.id = j.source.value;
        s.kind = agent_kind(j.agent);
        s.nozzle = j.nozzle;
        s.target = j.target;
        s.flow = std::clamp(0.25f + j.flow / 16.0f, 0.3f, 1.0f); // a hand line ~0.45, a cannon 1
        s.spray = j.cone_degrees ? std::clamp(*j.cone_degrees / 90.f, 0.f, 1.f) : agent_spray(j.agent);
        s.extinguisher = j.extinguisher;
        s.start_width = j.start_width;
        s.end_width = j.end_width;
        s.monitor = j.mode == ExtinguishMode::Cannon;
        s.hits_fire = j.hits_fire;
        out.streams.push_back(s);
    }
    if (seen == UINT64_MAX) {
        return seen;
    }
    std::uint64_t newest = 0;
    const auto type_at = [&](FireId fire, ObjectId object) {
        if (const FireEmitter* e = fire ? emitter_of(snapshot, fire) : nullptr) {
            return fire_type(e->category);
        }
        for (const FireEmitter& e : snapshot.fire_emitters) {
            if (object && e.object == object) {
                return fire_type(e.category);
            }
        }
        return model::FireType::Solid;
    };
    for (const NumberedEvent& numbered : snapshot.recent_fire_events) {
        newest = std::max(newest, numbered.seq);
        if (numbered.seq <= seen) {
            continue;
        }
        const Event& ev = numbered.event;
        if (const auto* dust = std::get_if<event::RotorDust>(&ev)) {
            const double age = std::max(0.0, snapshot.time - dust->time);
            if (age < model::kBurstLifetime) {
                out.events.push_back({model::FireEventKind::RotorDust, dust->position, 0,
                                      model::FireType::Solid, dust->aircraft.value, static_cast<float>(age)});
            }
        } else if (const auto* drop = std::get_if<event::AirDrop>(&ev)) {
            out.events.push_back({model::FireEventKind::AirDrop, drop->position});
        } else if (const auto* x = std::get_if<event::Exploded>(&ev)) {
            // The blast's radius is the damage radius (at least 300 units); the fireball is smaller.
            out.events.push_back({model::FireEventKind::Explosion, x->position,
                                  std::clamp(x->radius * 0.5f, 120.0f, 450.0f),
                                  type_at(kNoFire, x->object)});
        } else if (const auto* c = std::get_if<event::Collapsed>(&ev)) {
            if (const auto place = place_of(c->object)) {
                out.events.push_back({model::FireEventKind::Collapse, place->position,
                                      std::clamp(place->radius * 0.8f, 150.0f, 900.0f),
                                      type_at(kNoFire, c->object)});
            }
        } else if (const auto* f = std::get_if<event::Flashover>(&ev)) {
            if (const FireEmitter* e = emitter_of(snapshot, f->fire)) {
                out.events.push_back({model::FireEventKind::Flashover, e->position, std::max(e->size, 100.0f),
                                      fire_type(e->category)});
            }
        } else if (const auto* r = std::get_if<event::FlaredUp>(&ev)) {
            if (const FireEmitter* e = emitter_of(snapshot, r->fire)) {
                out.events.push_back({model::FireEventKind::FlareUp, e->position + Vec3{0, 0, 40},
                                      std::clamp(e->size, 80.0f, 250.0f), fire_type(e->category)});
            }
        } else if (const auto* t = std::get_if<event::ThingThrown>(&ev)) {
            if (t->kind == ThrowKind::Molotov) { // the bottle breaks: burning fuel splashes
                out.events.push_back({model::FireEventKind::FlareUp, t->point + Vec3{0, 0, 30}, 120.0f,
                                      model::FireType::Liquid});
            }
        }
    }
    return std::max(newest, seen);
}

} // namespace oe::sim

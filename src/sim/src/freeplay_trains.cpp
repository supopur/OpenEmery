// Ambient free play trains use the map's vehicles and the ordinary track mover.
#include "oe/sim/simulation.hpp"

#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <map>

namespace oe::sim {
namespace {
constexpr float kTrainSpeed = 30 * 50; // world units per second
constexpr std::uint32_t kUsable = 4, kTransportable = 16;
constexpr std::uint32_t kYellow = 2, kRed = 3;

Vec3 extend(Vec3 end, Vec3 neighbour, float distance) {
    const Vec3 d = end - neighbour;
    const float length = std::hypot(d.x, d.y, d.z);
    return length > 0 ? end + d * (distance / length) : end;
}

// The locomotive drives the whole train. Coupled cars have no speed of their own.
void collect_contacts(const World& world, ObjectId car, std::vector<QueryHit>& nearby,
                      std::vector<ObjectId>& contacts) {
    const auto* mover = world.mover(car);
    if (!mover || (world.flags(mover->slot) & (kHidden | kUnplaced))) return;
    const auto at = world.position(mover->slot);
    const auto box = mover_box(at, *mover);
    const float reach = std::max(300.f, world.spatial().max_reach(SpatialGroup::Vehicle));
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryVehicles;
    query_radius(world, at, box.half_length + box.half_width + reach, filter, nearby);
    for (const auto& hit : nearby) {
        const auto* other = world.mover(hit.id);
        if (!other || other->params.mover_class == MoverClass::TrackVehicle || other->vehicle ||
            other->house || other->loaded_on || other->airborne || (world.flags(other->slot) & kUnplaced)) continue;
        const Vec3 point = world.position(other->slot);
        if (std::abs(point.z - at.z) <= 100 && overlaps(box, mover_box(point, *other))) {
            contacts.push_back(hit.id);
        }
    }
}
} // namespace

void Simulation::init_freeplay_trains() {
    for (const auto& mover : world_.movers()) {
        if (world_.kind(mover.slot) != ObjectKind::Vehicle || world_.owner(mover.slot) != kNoPlayer ||
            (world_.flags(mover.slot) & (kHidden | kUnplaced)) || !mover.actions.empty()) continue;
        const std::string_view name = world_.name(mover.slot);
        if (!same_command_name(name.substr(0, 5), "train") || name.size() == 5 ||
            name.find_first_not_of("0123456789", 5) != std::string_view::npos) continue;
        const auto path = find_path_index(world_.name(mover.slot));
        if (!path) continue;
        const auto& line = paths_[*path];
        const auto& points = line.points;
        if (line.mode > 1 || points.size() < 2) continue;
        auto& trains = freeplay_.trains;
        auto train = std::ranges::find(trains, *path, &FreeplayState::Train::path);
        if (train == trains.end()) {
            trains.emplace_back();
            train = std::prev(trains.end());
            train->path = *path;
            train->exit = extend(points.back(), points[points.size() - 2], 5000);
        }
        train->cars.push_back(mover.id);
        const Vec3 at = world_.position(mover.slot);
        const Vec3 staging = at + (extend(points[0], points[1], 8000) - points[0]);
        execute(cmd::SetMoverClass{mover.id, static_cast<std::uint8_t>(MoverClass::TrackVehicle)});
        execute(cmd::SetPosition{mover.id, staging});
    }
    bind_rail_crossings();
}

void Simulation::update_freeplay_trains() {
    const float cycle = setup_.freeplay_params->train_cycle;
    auto& nearby = incident_hits_;
    auto& contacts = train_contacts_;
    contacts.clear();
    for (auto& train : freeplay_.trains) {
        if (train.cars.empty()) continue;
        const ObjectId lead = train.cars.front();
        const auto* mover = world_.mover(lead);
        if (train.run) {
            if (mover && std::ranges::any_of(mover->actions, [&](const Action& a) { return a.serial == train.run; })) {
                if (mover->speed > 0 && !mover->path_paused && mover->actions.front().serial == train.run) {
                    collect_contacts(world_, lead, nearby, contacts);
                    for (auto wagon : mover->waggons) collect_contacts(world_, wagon, nearby, contacts);
                }
                if (tick_ % 10 == 0) update_rail_gates(train, true);
                continue;
            }
            train.run = 0;
            train.stopped = tick_;
            update_rail_gates(train, false);
        }
        if (!mover) {
            std::erase_if(train.cars, [&](ObjectId car) { return !world_.exists(car); });
            continue;
        }
        if (freeplay_.over) continue;
        if (!std::isfinite(cycle) || cycle < 0 || static_cast<float>(tick_ - train.stopped) * base_dt_ <= cycle ||
            !mover->actions.empty() || (world_.flags(mover->slot) & (kHidden | kUnplaced))) continue;
        for (const auto car : train.cars) {
            if (car != lead && world_.exists(car)) {
                apply(CommandMessage{kSystemPlayer, cmd::SetTrainWaggon{lead, car, true}});
            }
        }
        const auto& line = paths_[train.path];
        const cmd::PathOptions options{kTrainSpeed, cmd::PathDirection::Forward, train.path + 1};
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectPath{lead, line.name, options}});
        if (!mover->actions.empty()) {
            train.run = mover->actions.front().serial;
            for (const auto& crossing : train.crossings) {
                if (!crossing.triggers.empty()) {
                    const auto& name = triggers_[crossing.triggers.front()].name;
                    apply(CommandMessage{kSystemPlayer, cmd::SetTriggerActive{name, true}});
                }
            }
            if (tick_ % 10 == 0) update_rail_gates(train, true);
        }
    }

    // One impact even at a coupling. Finish all spatial queries before ejecting passengers.
    if (contacts.empty()) return;
    std::ranges::sort(contacts, {}, &ObjectId::value);
    contacts.erase(std::unique(contacts.begin(), contacts.end()), contacts.end());
    for (const auto id : contacts) {
        if (const auto* p = persons_.find(id)) {
            if (p->dead || p->injured || p->carried_by) continue;
            if (freeplay_.track && freeplay_.track->event && freeplay_.track->person == id) {
                apply(CommandMessage{kSystemPlayer, cmd::KillPerson{id, InjuryReason::Energy}});
                continue;
            }
            apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{id, InjuryReason::Energy}});
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{id, PersonValue::Life, 100}});
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{id, PersonValue::InjuredLifeDrain, 5}});
        } else if (!fire_.destroyed(id)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{id, {}, FireValue::DestroyVehicle, 0}});
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{id, object_flags(id) | kTransportable}});
        }
    }
    take_fire_events();
}

void Simulation::bind_rail_crossings() {
    if (freeplay_.trains.empty()) return;
    std::map<std::string, ObjectId> props;
    for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
        const auto& name = world_.name(slot);
        if (world_.kind(slot) != ObjectKind::Object ||
            !same_command_name(std::string_view(name).substr(0, 8), "railgate")) continue;
        std::string key = name;
        for (auto& c : key) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        props.emplace(key, world_.id(slot));
    }
    for (auto& train : freeplay_.trains) {
        const auto number = paths_[train.path].name.substr(5);
        for (int i = 0; i < 10; ++i) {
            const auto suffix = std::to_string(i) + "_" + number;
            FreeplayState::RailCrossing crossing;
            for (int side = 0; side < 2; ++side) {
                auto& gate = crossing.sides[side];
                const auto key = (side ? "b" : "a") + suffix;
                const auto arm = props.find("railgate_" + key);
                if (arm == props.end()) break;
                gate.arm = arm->second;
                if (auto lamp = props.find("railgatelight_" + key); lamp != props.end()) gate.lamp = lamp->second;
                const auto area = "railgatearea_" + key;
                for (std::uint32_t j = 0; j < virtual_areas_.size(); ++j) {
                    if (!is_virtual_object_named(j, area)) continue;
                    if (virtual_areas_[j].polygon.size() < 3) continue;
                    gate.area = j;
                    gate.centre = virtual_object_position(j);
                    gate.terrain = virtual_areas_[j].terrain.empty() ? "Road" : virtual_areas_[j].terrain;
                    break;
                }
            }
            if (!crossing.sides[1].arm) continue;
            for (const auto& gate : crossing.sides) {
                execute(cmd::SetObjectAnimation{gate.arm, cmd::AnimOp::Play, "Opened"});
            }
            const auto trigger = "railtrigger_" + suffix;
            for (std::size_t j = 0; j < triggers_.size(); ++j) {
                if (same_command_name(triggers_[j].name, trigger)) crossing.triggers.push_back(j);
            }
            if (!crossing.triggers.empty()) execute(cmd::SetTriggerActive{trigger, false});
            train.crossings.push_back(std::move(crossing));
        }
    }
}

void Simulation::update_rail_gates(FreeplayState::Train& train, bool running) {
    QueryFilter filter;
    filter.kinds = kQueryPersons | kQueryVehicles;
    auto& occupants = incident_hits_;
    for (auto& crossing : train.crossings) {
        if (!running && !crossing.triggers.empty()) {
            const auto& name = triggers_[crossing.triggers.front()].name;
            apply(CommandMessage{kSystemPlayer, cmd::SetTriggerActive{name, false}});
        }
        if (crossing.event) continue;
        for (auto& gate : crossing.sides) {
            if (world_.exists(gate.lamp)) {
                const auto colour = running ? kRed : 0u;
                if (world_.lights(gate.lamp).traffic != colour) {
                    apply(CommandMessage{kSystemPlayer, cmd::SetLight{gate.lamp, LightKind::TrafficLight, colour}});
                }
            }
            if (running == gate.closed || !gate.area) continue;
            if (running) {
                if (!world_.exists(gate.arm)) continue;
                query_virtual_objects({}, gate.area, filter, occupants);
                if (!occupants.empty()) continue; // retry this side while the other can already close
            }
            gate.closed = running;
            if (world_.exists(gate.arm)) {
                apply(CommandMessage{kSystemPlayer,
                                     cmd::SetObjectAnimation{gate.arm, cmd::AnimOp::Play, running ? "Close" : "Open"}});
            }
            if (world_.exists(gate.arm)) {
                const auto at = world_.position(world_.slot(gate.arm));
                if (setup_.crossing_bell_seconds > 0)
                    apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.crossing_bell, at, true, false,
                                                                       setup_.crossing_bell_seconds, gate.arm}});
                if (setup_.gate_seconds > 0)
                    apply(CommandMessage{kSystemPlayer, cmd::PlaySound{setup_.gate_motor, at, true, false,
                                                                       setup_.gate_seconds, gate.arm}});
            }
            const auto* types = setup_.terrain_types;
            if (types && types->find("Barricade") && types->find(gate.terrain)) {
                grid_.set_rail_gate(virtual_areas_[*gate.area].polygon, running);
            }
        }
    }
}

void Simulation::start_crossing_failure(const model::FreeplayEventDef& def) {
    FreeplayState::RailCrossing* choice = nullptr;
    std::size_t count = 0;
    for (auto& train : freeplay_.trains) {
        if (train.run || train.cars.empty() || !world_.exists(train.cars.front())) continue;
        for (auto& pair : train.crossings) {
            if (pair.event || std::ranges::any_of(pair.sides, [&](const auto& gate) {
                    const auto slot = world_.slot(gate.arm);
                    return slot == World::kNoSlot || (world_.flags(slot) & (kHidden | kUnplaced)) ||
                           gate.closed || fire_.destroyed(gate.arm) || (object_flags(gate.arm) & kUsable);
                })) continue;
            if (rng_index(freeplay_.rng, ++count) == 0) choice = &pair;
        }
    }
    if (!choice) return;
    auto& crossing = *choice;
    const auto target = crossing.sides[0].arm;
    crossing.event = announce_freeplay_event(def, target, world_.position(world_.slot(target)));
    if (!crossing.event) return;
    for (const auto& gate : crossing.sides) {
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{gate.arm, object_flags(gate.arm) | kUsable}});
        if (world_.exists(gate.lamp)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetLight{gate.lamp, LightKind::TrafficLight, kYellow}});
        }
    }
}

FreeplayState::RailCrossing* Simulation::failed_crossing(ObjectId arm) {
    for (auto& train : freeplay_.trains) {
        for (auto& crossing : train.crossings) {
            if (crossing.event && (crossing.sides[0].arm == arm || crossing.sides[1].arm == arm)) {
                return &crossing;
            }
        }
    }
    return nullptr;
}

void Simulation::restore_crossing(FreeplayState::RailCrossing& crossing) {
    for (const auto& gate : crossing.sides) {
        if (world_.exists(gate.arm)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{gate.arm, object_flags(gate.arm) & ~kUsable}});
        }
        if (world_.exists(gate.lamp)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetLight{gate.lamp, LightKind::TrafficLight, 0}});
        }
    }
    crossing.event = 0;
    crossing.repaired = false;
}

std::optional<Vec3> Simulation::gate_centre(const FreeplayState::RailGate& gate) const {
    if (gate.centre) return gate.centre;
    if (world_.exists(gate.arm)) return world_.position(world_.slot(gate.arm));
    return std::nullopt;
}

// Stop road traffic at the near edge of a lowered barrier's footprint.
float Simulation::rail_stop_ahead(Vec3 nose, Vec3 forward, float reach) const {
    float best = 1e30f;
    for (const auto& train : freeplay_.trains) {
        if (!train.run) continue;
        for (const auto& crossing : train.crossings) {
            const auto a = gate_centre(crossing.sides[0]);
            const auto b = gate_centre(crossing.sides[1]);
            for (const auto& gate : crossing.sides) {
                if (!gate.closed || !gate.area) continue;
                const auto& polygon = virtual_areas_[*gate.area].polygon;
                if (polygon.size() < 3) continue;
                if (a && b) {
                    const Vec3 centre = (*a + *b) * .5f;
                    const Vec3 ahead = centre - nose;
                    const Vec3 side = (&gate == &crossing.sides[0] ? *a : *b) - centre;
                    if (ahead.x * forward.x + ahead.y * forward.y <= 0 ||
                        side.x * forward.x + side.y * forward.y > 0) continue;
                }
                // Already under it: carry on rather than stop for its far edge.
                bool inside = false;
                Vec3 last = polygon.back();
                for (const auto to : polygon) {
                    if ((to.y > nose.y) != (last.y > nose.y) &&
                        nose.x < (last.x - to.x) * (nose.y - to.y) / (last.y - to.y) + to.x) inside = !inside;
                    last = to;
                }
                if (inside) continue;
                Vec3 from = polygon.back();
                for (const auto to : polygon) {
                    const Vec3 edge = to - from, offset = from - nose;
                    from = to;
                    const float cross = forward.x * edge.y - forward.y * edge.x;
                    if (std::abs(cross) < .001f) continue;
                    const float t = (offset.x * forward.y - offset.y * forward.x) / cross;
                    if (t < 0 || t > 1) continue;
                    const float distance = (offset.x * edge.y - offset.y * edge.x) / cross;
                    if (distance >= 0 && distance <= reach) best = std::min(best, distance);
                }
            }
        }
    }
    return best;
}

bool Simulation::waits_at_crossing(const Mover& m, std::optional<Vec3> entering) const {
    // Match the same cell centre that the gate overlay rasterized. The walker
    // can enter that cell a few units before reaching the precise polygon.
    if (entering) {
        const auto cell = grid_.cell_at(entering->x, entering->y);
        if (!cell) return false;
        entering = grid_.cell_center(*cell);
    }
    if (world_.owner(m.slot) != kNoPlayer || m.params.mover_class == MoverClass::Squad) return false;
    if (const auto* p = persons_.find(m.id); p && p->role == PersonRole::Squad) return false;
    if (!entering && (m.actions.empty() || m.actions.front().type != Action::Type::FollowPath)) return false;
    for (const auto& train : freeplay_.trains) {
        if (!train.run) continue;
        for (const auto& crossing : train.crossings) {
            // Some trigger polygons cover the rails as well as the waiting area.
            // A walker already between the two arms must finish crossing.
            const auto left = gate_centre(crossing.sides[0]);
            const auto right = gate_centre(crossing.sides[1]);
            if (left && right) {
                const auto span = *right - *left;
                const auto delta = world_.position(m.slot) - *left;
                const auto along = delta.x * span.x + delta.y * span.y;
                if (along > 0 && along < span.x * span.x + span.y * span.y) continue;
            }
            if (entering) {
                for (const auto& gate : crossing.sides) {
                    if (gate.closed && gate.area && is_in_virtual_object(*gate.area, *entering)) return true;
                }
                continue;
            }
            for (const auto index : crossing.triggers) {
                const auto& trigger = triggers_[index];
                if (trigger.active && point_in_area(trigger.polygon, world_.position(m.slot))) return true;
            }
        }
    }
    return false;
}
} // namespace oe::sim

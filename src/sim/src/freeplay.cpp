#include "oe/model/vehicle_type.hpp"
#include "oe/sim/freeplay.hpp"

#include "oe/sim/person_presence.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"
#include "movement_rules.hpp"
#include "simulation_placement.hpp"
#include "vehicle_math.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace oe::sim {
namespace {

constexpr std::uint32_t kShootable = 1u << 8;

bool is_fire_event(std::string_view type) {
    return type == "EFPForestFire";
}

bool is_hazmat_event(std::string_view type) {
    return type == "EFPBirdFlu" || type == "EFPRadioactiveCloud";
}

// Some rail vehicles use the ordinary car mover, and their folders also hold uncoupled freight
// cars (compat.toml rail_vehicle_folders). Match whole components, never e.g. "training".
bool rail_vehicle(const model::CompatRules& compat, const World& world, const Mover& m) {
    if (!m.waggons.empty()) return true;
    const auto folders = compat.lists.find("rail_vehicle_folders");
    if (folders == compat.lists.end()) return false;
    std::string_view path = world.prototype(m.slot);
    while (true) {
        const auto sep = path.find_first_of("/\\");
        if (sep == path.npos) return false;
        const auto part = path.substr(0, sep);
        if (std::ranges::any_of(folders->second,
                                [&](const std::string& f) { return same_command_name(part, f); })) return true;
        path.remove_prefix(sep + 1);
    }
}

constexpr std::uint32_t kUsable = 4u; // OF_USABLE
constexpr std::string_view kBreakdown = "EFPEventCivilcarDefect";
constexpr std::uint32_t kTransportable = 16u; // OF_TRANSPORTABLE
constexpr std::string_view kAccident = "EFPEventCarAccident";
constexpr double kFlashPulse = 0.25; // seconds a forced flash lasts, measured on the original

bool is_crime_event(std::string_view type) {
    return type == "EFPRowdy" || type == "EFPRunningAmok" || type == "EFPBecomingMurderer" ||
           type == "EFPEventCarTheft" ||
           type == "EFPArsonist" || type == "EFPDemonstration" || type == "EFPBankRobbery" ||
           type == "EFPBomber" || type == "EFPHostageTaking" || type == "EFPRiotMob" ||
           type == "EFPPunchFest" || type == "EFPRabidDog" || type == "EFPSniper";
}

// Money for finishing an event: the master file's Score<Name> (docs/legacy/freeplay.md, "Money").
std::int32_t event_score(const model::FreeplayParams& params, std::string_view type) {
    if (type.starts_with("EFPEvent")) {
        type.remove_prefix(8);
    } else if (type.starts_with("EFP")) {
        type.remove_prefix(3);
    }
    const auto it = params.event_scores.find(type);
    return it != params.event_scores.end() ? it->second : 0;
}

// The <timezones> tag that scales an event type, null for none.
const char* timezone_tag(std::string_view type) {
    struct Tag {
        std::string_view type;
        const char* tag;
    };
    static constexpr Tag kTags[] = {
        {"EFPPickpocketing", "pickpocketing"}, {"EFPRunningAmok", "runningamok"},
        {"EFPBecomingMurderer", "murderer"},   {"EFPEventShopLifting", "shoplifting"},
        {"EFPBomber", "bomber"},               {"EFPRowdy", "rowdy"},
        {"EFPHostageTaking", "hostagetaking"}, {"EFPArsonist", "arsonist"},
        {"EFPRabidDog", "rabiddog"},           {"EFPDemonstration", "demonstration"},
        {"EFPBankRobbery", "bankrobbery"},
    };
    for (const Tag& t : kTags) {
        if (t.type == type) {
            return t.tag;
        }
    }
    return nullptr;
}

// World units per metre of the clean-up radii (**likely** metres; the script scale).
constexpr float kCleanupUnitsPerMetre = 62.5f;
// A safety radius from here on means "never remove" (KH writes 2000000000).
constexpr float kCleanupNever = 1.0e6f;
// A fire call whose thing never burned is called off after this many seconds (an ignition is at once).
constexpr double kNeverBurned = 15.0;
// A crowd call whose crowd is still one person after this many seconds is called off.
constexpr double kCrowdMustGather = 120.0;

} // namespace

float Simulation::freeplay_time_factor(const char* tag) const {
    if (!setup_.freeplay || !setup_.freeplay_params || !tag) {
        return 1.0f;
    }
    const auto& zones = setup_.freeplay_params->timezones;
    if (zones.empty()) {
        return 1.0f;
    }
    // The last one that has started; before the first of the day, the day's last.
    const model::FreeplayTimezone* zone = &zones.back();
    for (const auto& z : zones) {
        if (static_cast<double>(z.start_seconds) <= time_of_day_) {
            zone = &z;
        }
    }
    const auto it = zone->factors.find(tag);
    return it == zone->factors.end() ? 1.0f : it->second;
}

void Simulation::update_climate(const model::FreeplayParams& params) {
    if (params.climate.empty() || freeplay_.over) {
        return;
    }
    if (freeplay_.climate_blend.remaining > 0) blend_climate(base_dt_);
    const auto find = [&](std::string_view name) -> const model::FreeplayWeather* {
        for (const auto& w : params.climate) {
            if (w.name == name) return &w;
        }
        return nullptr;
    };
    if (freeplay_.climate_blend.retry_sounds && sounds_.size() < kMaxScriptSounds) {
        if (const auto* w = find(freeplay_.weather.name)) set_climate_sounds(w->sound, w->sound2);
    }
    const model::FreeplayWeather* next = nullptr;
    if (freeplay_.weather.name.empty()) {
        next = find(params.initial_weather);
        if (!next) next = &params.climate.front();
    } else if (time() >= freeplay_.weather_until) {
        const model::FreeplayWeather* now = find(freeplay_.weather.name);
        float total = 0;
        if (now) {
            for (const auto& t : now->next) total += find(t.state) ? t.weight : 0.0f;
        }
        next = now;
        if (total > 0) {
            float pick = static_cast<float>(rng_unit(freeplay_.rng)) * total;
            for (const auto& t : now->next) {
                const model::FreeplayWeather* candidate = find(t.state);
                if (!candidate || t.weight <= 0) continue;
                next = candidate;
                pick -= t.weight;
                if (pick <= 0) break;
            }
        }
    }
    if (!next) {
        return;
    }
    // Durations are **likely** seconds.
    const double lasts = static_cast<double>(next->min_seconds) +
                         rng_unit(freeplay_.rng) * static_cast<double>(next->max_seconds - next->min_seconds);
    // A self-transition extends this state. Do not restart a blend or undo a manual override.
    if (next->name != freeplay_.weather.name) {
        apply(CommandMessage{kSystemPlayer, cmd::SetWeather{next->name}});
    }
    freeplay_.weather_until = time() + std::max(1.0, lasts);
}

// Removes what nobody will: burnt-out vehicles and bodies of nobody's, a random wait after
// they appear and only while no player unit is near (<cleanup>, **likely**).
void Simulation::update_cleanup(const model::FreeplayParams& params) {
    const auto per_second = static_cast<std::uint64_t>(std::max(1.0f, std::round(1.0f / dt_)));
    if (tick_ % per_second != 0) {
        return;
    }
    // A hospital accepts incidental casualties too. Retain delivery records
    // only while the person still exists or an incident can refer to them.
    std::erase_if(freeplay_.rescued, [&](ObjectId id) {
        if (world_.exists(id) || freeplay_.reserved_for_rescue(id)) return false;
        const auto contains = [id](const auto& people) {
            return std::ranges::find(people, id) != people.end();
        };
        if ((freeplay_.hail && contains(freeplay_.hail->people)) ||
            (freeplay_.earthquake && contains(freeplay_.earthquake->people)) ||
            (freeplay_.electrical && contains(freeplay_.electrical->patients))) return false;
        for (const auto& ev : freeplay_.active_events) {
            if (ev.target == id) return false;
            if (const auto i = freeplay_.casualties.find(ev.id);
                i != freeplay_.casualties.end() && contains(i->second)) return false;
            if (const auto i = freeplay_.accidents.find(ev.id);
                i != freeplay_.accidents.end() && contains(i->second.people)) return false;
            if (const auto i = freeplay_.getaways.find(ev.id); i != freeplay_.getaways.end() &&
                (i->second.driver == id || contains(i->second.casualties))) return false;
            if (const auto i = freeplay_.patients.find(ev.id); i != freeplay_.patients.end()) {
                if (i->second.patient == id) return false;
                if (const auto* damage = fire_.blast_damage(i->second.fire);
                    damage && contains(damage->injured)) return false;
            }
        }
        return true;
    });
    const model::FreeplayCleanup& c = params.cleanup;
    std::vector<Vec3> players;
    std::vector<ObjectId> occupied; // vehicles with someone in them
    for (const Mover& m : world_.movers()) {
        if (world_.owner(m.slot) != kNoPlayer) players.push_back(world_.position(m.slot));
        if (m.vehicle) occupied.push_back(m.vehicle);
    }
    // Only restore theft scenery, never a confiscated player vehicle. Wait
    // for the original bay to clear and leave anyone handling a car alone.
    std::erase_if(freeplay_.theft_parking, [&](const auto& entry) {
        const auto& [old, parking] = entry;
        if (parking.restore_at < 0 || time() < parking.restore_at) return false;
        if (freeplay_.hail && std::ranges::find(freeplay_.hail->cars, old) != freeplay_.hail->cars.end())
            return false;
        const auto* car = world_.mover(old);
        if (car && (world_.owner(car->slot) != kNoPlayer || !car->passengers.empty() ||
                    !car->transports.empty() || car->stretcher_patient || car->enclosed_person ||
                    car->loaded_on || car->pulling || !car->actions.empty() || fire_.is_burning(old)))
            return false;
        const auto at = parking.spec.position;
        const auto radius = c.delete_object_radius * kCleanupUnitsPerMetre;
        if (std::ranges::any_of(players, [&](Vec3 p) {
                return distance_xy(p, at) <= radius ||
                       (car && distance_xy(p, world_.position(car->slot)) <= radius);
            })) return false;
        if (std::ranges::any_of(world_.movers(), [&](const Mover& other) {
                return other.id != old && !(world_.flags(other.slot) & (kHidden | kUnplaced)) &&
                       distance_xy(world_.position(other.slot), at) <
                           world_.radius_xy(other.slot) + parking.spec.radius_xy;
            })) return false;
        if (car) apply(CommandMessage{kSystemPlayer, cmd::Remove{old}});
        if (world_.exists(old)) return false;
        const auto id = world_.create(parking.spec);
        if (!id) return false;
        auto& replacement = world_.ensure_mover(id, parking.params);
        init_unit(replacement, parking.spec.prototype);
        replacement.initially_parked = true;
        replacement.max_passengers = parking.seats;
        fire_.add_object(world_, id);
        created_.push_back(id);
        return true;
    });
    std::map<ObjectId, double> due;
    std::vector<ObjectId> remove;
    const auto consider = [&](ObjectId id, float radius_metres) {
        if (!(radius_metres < kCleanupNever)) return; // KH keeps its dead this way
        const std::uint32_t slot = world_.slot(id);
        const auto it = freeplay_.cleanup_due.find(id);
        const double at = it != freeplay_.cleanup_due.end()
                              ? it->second
                              : time() + static_cast<double>(c.wait_min) +
                                    rng_unit(freeplay_.rng) *
                                        static_cast<double>(std::max(0.0f, c.wait_max - c.wait_min));
        due.emplace(id, at);
        if (time() < at) return;
        const Vec3 p = world_.position(slot);
        const float radius = radius_metres * kCleanupUnitsPerMetre;
        const bool seen = std::any_of(players.begin(), players.end(), [&](Vec3 q) {
            return std::hypot(q.x - p.x, q.y - p.y) <= radius;
        });
        if (!seen) remove.push_back(id);
    };
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        const ObjectId id = world_.id(s);
        if (world_.kind(s) != ObjectKind::Vehicle || world_.owner(s) != kNoPlayer) continue;
        if (!fire_.destroyed(id) || fire_.is_burning(id)) continue;
        const Mover* m = world_.mover(id);
        if ((world_.flags(s) & kHidden) || freeplay_.wrecks.contains(id)) continue;
        if (m && (m->loaded_on || m->pulling)) continue;
        if (std::find(occupied.begin(), occupied.end(), id) != occupied.end()) continue;
        consider(id, c.delete_wreck_radius);
    }
    for (const PersonState& p : persons_.all()) {
        const std::uint32_t s = world_.slot(p.id);
        if (s == World::kNoSlot || !p.dead || p.carried_by || world_.owner(s) != kNoPlayer) continue;
        const Mover* m = world_.mover(p.id);
        if ((world_.flags(s) & kHidden) || (m && (m->vehicle || m->house))) continue;
        consider(p.id, c.killed_person_radius);
    }
    std::erase_if(freeplay_.temporary_people, [&](ObjectId id) {
        const auto* p = persons_.find(id);
        const auto* m = world_.mover(id);
        if (!p || !m || p->dead) return true;
        if (p->injured || p->arrested || p->carried_by || p->led_by || p->fleeing || m->vehicle ||
            !m->actions.empty() || world_.owner(m->slot) != kNoPlayer || freeplay_.reserved_for_rescue(id) ||
            std::ranges::any_of(freeplay_.active_events, [&](const auto& ev) { return ev.target == id; }))
            return false;
        consider(id, c.delete_object_radius);
        return false;
    });
    for (const ObjectId id : remove) {
        freeplay_.temporary_people.erase(id);
        due.erase(id);
        apply(CommandMessage{kSystemPlayer, cmd::Remove{id}});
    }
    freeplay_.cleanup_due = std::move(due);
}

bool Simulation::apply_freeplay(const CommandMessage& msg) {
    if (msg.command.holds<cmd::SetEventFrequency>() ||
        msg.command.holds<cmd::ShowFreeplayEvent>() ||
        msg.command.holds<cmd::FinishFreeplayEvent>() ||
        msg.command.holds<cmd::SetAtmosphere>() || msg.command.holds<cmd::FlashNow>() ||
        msg.command.holds<cmd::SetWeather>() || msg.command.holds<cmd::EndFreeplay>()) {
        if (msg.issuer != kSystemPlayer) { // the game and its scripts only, never a client
            events_.push_back(event::CommandRejected{msg.issuer, static_cast<std::uint16_t>(msg.command.index()),
                                                     "only the game may do this"});
            return true;
        }
    } else {
        return false;
    }
    if (const auto* flash = msg.command.get_if<cmd::FlashNow>()) {
        freeplay_.weather.flash_until = flash->active ? time() + kFlashPulse : 0;
        return true;
    }
    if (const auto* c = msg.command.get_if<cmd::SetAtmosphere>()) {
        freeplay_.climate_blend.fog_override = true;
        auto& w = freeplay_.weather;
        auto unit = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; };
        w.fog = unit(c->fog);
        w.fog_red = unit(c->color.x);
        w.fog_green = unit(c->color.y);
        w.fog_blue = unit(c->color.z);
        w.hail = c->hail;
        return true;
    }
    if (const auto* c = msg.command.get_if<cmd::SetWeather>()) {
        if (setup_.freeplay_params && !freeplay_.over) {
            for (const auto& w : setup_.freeplay_params->climate) {
                if (w.name == c->state) {
                    start_climate(w);
                    break;
                }
            }
        }
        return true;
    }
    if (const auto* end = msg.command.get_if<cmd::EndFreeplay>()) {
        if (!freeplay_.over) {
            freeplay_.over = true;
            freeplay_.climate_blend.remaining = 0;
            set_climate_sounds({}, {});
            if (end->quiet) {
                return true; // a script's end: it says what it wants to say
            }
            // The text is ours: the original's end screen is not known.
            apply(CommandMessage{kSystemPlayer, cmd::ShowMessage{MessageKind::Ticker, kNoObject,
                                                                 "The city is out of control: challenge lost.",
                                                                 -1.0f, {1, 0.4f, 0.3f}}});
        }
        return true;
    }
    if (const auto* c = msg.command.get_if<cmd::SetEventFrequency>()) {
        freeplay_.event_frequency_factor = std::isfinite(c->factor) ? std::max(0.0f, c->factor) : 1.0f;
        return true;
    }
    if (const auto* c = msg.command.get_if<cmd::ShowFreeplayEvent>()) {
        if (c->key.empty()) {
            return true;
        }
        const std::int32_t id = freeplay_.next_event_id++;
        freeplay_.active_events.push_back(
            ActiveFreeplayEvent{id, c->key, c->position, c->type, kNoObject, c->worth});
        // The messages panel's task list: past kKeptTasks the oldest that is over goes.
        auto& tasks = freeplay_.tasks;
        tasks.push_back(FreeplayTask{id, c->type, c->key, time_of_day_, 0, TaskState::Open, c->position, kNoObject});
        if (tasks.size() > kKeptTasks) {
            const auto over = std::find_if(tasks.begin(), tasks.end(),
                                           [](const FreeplayTask& t) { return t.state != TaskState::Open; });
            tasks.erase(over != tasks.end() ? over : tasks.begin());
        }
        freeplay_.tasks_view = std::make_shared<const FreeplayTaskList>(tasks);
        apply(CommandMessage{kSystemPlayer, cmd::ShowMessage{MessageKind::Ticker, kNoObject, c->key, -1.0f, {1, 1, 1}}});
        return true;
    }
    if (const auto* c = msg.command.get_if<cmd::FinishFreeplayEvent>()) {
        const auto it = std::find_if(freeplay_.active_events.begin(), freeplay_.active_events.end(),
                                     [&](const ActiveFreeplayEvent& e) { return e.id == c->id; });
        if (it == freeplay_.active_events.end()) {
            return true;
        }
        if (auto drive = freeplay_.getaways.extract(c->id); !drive.empty()) {
            const auto car = drive.mapped().car;
            if (auto slot = freeplay_.theft_parking.find(car); slot != freeplay_.theft_parking.end()) {
                const auto wait = setup_.freeplay_params ? setup_.freeplay_params->cleanup.wait_min : 0;
                slot->second.restore_at = time() + wait;
            }
            freeplay_.rescued.erase(drive.mapped().driver);
            freeplay_.wrecks.erase(car);
            if (!world_.exists(car)) object_flags_.erase(car);
            for (const auto id : drive.mapped().casualties) freeplay_.rescued.erase(id);
        }
        if (freeplay_.water && freeplay_.water->event == c->id) {
            freeplay_.rescued.erase(freeplay_.water->person);
            freeplay_.water.reset();
        }
        if (freeplay_.window && freeplay_.window->event == c->id) close_window_rescue();
        if (freeplay_.track && freeplay_.track->event == c->id) close_track_rescue();
        if (it->type == "EFPEventRailwayCrossingFailure") {
            if (auto* crossing = failed_crossing(it->target)) restore_crossing(*crossing);
        }
        if (c->success) {
            freeplay_.score += c->score;
            // The event's closing clip, if its parameters name one (every one of the base game is empty;
            // **likely** played on success only).
            if (setup_.freeplay_params) {
                for (const model::FreeplayEventDef& def : setup_.freeplay_params->events) {
                    if (def.name == it->type && !def.supervisor_finish.empty()) {
                        apply(CommandMessage{kSystemPlayer, cmd::ShowMessage{MessageKind::Supervisor, kNoObject,
                                                                             def.supervisor_finish, -1.0f, {1, 1, 1}}});
                        break;
                    }
                }
            }
        } else {
            freeplay_.score -= c->score;
        }
        for (FreeplayTask& t : freeplay_.tasks) {
            if (t.id == c->id) {
                t.state = c->success ? TaskState::Complete : TaskState::Failed;
                t.points = c->success ? c->score : -c->score;
                freeplay_.tasks_view = std::make_shared<const FreeplayTaskList>(freeplay_.tasks);
            }
        }
        if (auto scene = freeplay_.accidents.extract(c->id); !scene.empty()) {
            for (const auto& w : scene.mapped().wrecks) {
                // A script can close a scene before extraction. Detach first, even
                // if the patient precedes the wreck in the map's object list.
                if (const Mover* m = world_.mover(w.id); m && m->enclosed_person) {
                    apply(CommandMessage{kSystemPlayer, cmd::RemoveEnclosedPerson{w.id}});
                }
                freeplay_.wrecks.erase(w.id);
            }
            for (const auto person : scene.mapped().people) {
                freeplay_.rescued.erase(person);
                freeplay_.died.erase(person);
            }
            reset_accident(std::move(scene.mapped()));
        }
        if (it->type == kBreakdown && freeplay_.breakdowns.erase(it->target)) {
            freeplay_.wrecks.erase(it->target);
            if (!world_.exists(it->target)) {
                object_flags_.erase(it->target);
            }
        }
        // Script notifications have no director scene. Only closing a
        // director event advances the opening stages, even on failure.
        if (it->target) {
            freeplay_.last_finish_time = time();
            if (freeplay_.open_limit < 3 || (freeplay_.open_limit == 3 && it->id > 2)) {
                ++freeplay_.open_limit;
            }
        }
        freeplay_.opened.erase(it->id);
        freeplay_.burn_seen.erase(it->id);
        for (auto* scene : {&freeplay_.hostage_scene, &freeplay_.bank_scene}) {
            if (*scene && (*scene)->event == c->id) {
                release_hostages(**scene);
                return_getaway_car(**scene);
                scene->reset();
            }
        }
        if (auto call = freeplay_.patients.extract(c->id)) {
            freeplay_.rescued.erase(call.mapped().patient);
            if (call.mapped().blast_marker) {
                const auto charge = call.mapped().fire;
                if (const auto* damage = fire_.blast_damage(charge)) {
                    for (const auto patient : damage->injured) {
                        freeplay_.rescued.erase(patient);
                        freeplay_.died.erase(patient);
                    }
                }
                fire_.forget_blast(charge);
            }
        }
        if (freeplay_.hail && freeplay_.hail->event == c->id) {
            for (const auto id : freeplay_.hail->people) freeplay_.rescued.erase(id);
            for (const auto id : freeplay_.hail->cars) freeplay_.wrecks.erase(id);
            freeplay_.hail.reset();
            freeplay_.hail_until = 0;
        }
        if (freeplay_.earthquake && freeplay_.earthquake->event == c->id) {
            for (const auto id : freeplay_.earthquake->people) freeplay_.rescued.erase(id);
            freeplay_.earthquake.reset();
        }
        if (freeplay_.electrical && freeplay_.electrical->event == c->id) {
            disarm_electrical_box();
            for (const auto id : freeplay_.electrical->patients) freeplay_.rescued.erase(id);
            freeplay_.electrical.reset();
        }
        if (auto incident = freeplay_.incidents.extract(c->id);
            incident && it->type == "EFPRabidDog" && persons_.find(it->target)) {
            const auto& dog = incident.mapped();
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonResistance{
                it->target, InjuryReason::Energy, dog.previous_resistance}});
            if (dog.added_shootable)
                apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{
                    it->target, object_flags(it->target) & ~kShootable}});
        }
        freeplay_.flash_fires.erase(c->id);
        if (auto people = freeplay_.casualties.extract(c->id)) {
            for (const auto id : people.mapped()) {
                freeplay_.rescued.erase(id);
                freeplay_.died.erase(id);
            }
        }
        if (it->type == "EFPEventTrafficLightFailure") {
            repair_traffic_light(it->target);
        }
        freeplay_.rescued.erase(it->target);
        freeplay_.died.erase(it->target);
        freeplay_.active_events.erase(it);
        return true;
    }
    return false;
}

bool Simulation::reserved_vehicle(ObjectId vehicle) const {
    const auto* m = world_.mover(vehicle);
    if (m && rail_vehicle(setup_.compat, world_, *m)) return true; // trains
    if (freeplay_.car_theft && freeplay_.car_theft->car == vehicle) return true;
    if (std::ranges::any_of(freeplay_.getaways, [&](const auto& g) { return g.second.car == vehicle; })) return true;
    for (const auto* scene : {&freeplay_.hostage_scene, &freeplay_.bank_scene}) {
        if (*scene && (*scene)->getaway == vehicle) return true;
        if (*scene && (*scene)->suspect == vehicle) return true;
    }
    return false;
}

float Simulation::freeplay_chaos_rating(const model::FreeplayRatingWeights& w) const {
    float rating = 0.0f;
    for (std::uint32_t s = 0; s < world_.size(); ++s) {
        const ObjectId id = world_.id(s);
        const ObjectKind k = world_.kind(s);
        if (fire_.is_burning(id)) {
            if (k == ObjectKind::House || k == ObjectKind::OpenHouse) {
                rating += w.burning_houses;
            } else {
                rating += w.burning_objects;
            }
        }
    }
    for (const PersonState& p : persons_.all()) {
        if (waiting_for_scene(world_, p.id)) continue;
        if (p.dead) {
            rating += w.dead_persons;
        } else if (p.injured) {
            rating += w.injured_persons;
        }
        if (p.contamination != 0) {
            rating += w.contaminated_persons;
        }
        if (p.role == PersonRole::Gangster) {
            rating += w.gangsters;
        }
    }
    return rating;
}

ObjectId Simulation::nearby_civilian(Vec3 centre, float radius) {
    QueryFilter filter;
    filter.kinds = kQueryPersons;
    query_radius(world_, centre, radius, filter, incident_hits_);
    ObjectId victim;
    float best = radius * radius;
    for (const auto& hit : incident_hits_) {
        if (hit.distance_sq <= best && !freeplay_.reserved_for_rescue(hit.id) && event_civilian(hit.id)) {
            best = hit.distance_sq;
            victim = hit.id;
        }
    }
    return victim;
}

bool Simulation::event_civilian(ObjectId id, ObjectId house) const {
    const auto* p = persons_.find(id);
    const auto* m = world_.mover(id);
    return p && m && !m->vehicle_like() && !m->vehicle && m->house == house &&
           world_.owner(m->slot) == kNoPlayer && !(world_.flags(m->slot) & (kHidden | kUnplaced)) &&
           p->role == PersonRole::Civilian && p->behaviour != kBehaviourCivilianHostage &&
           !p->carried_by && !p->led_by && !p->dead && !p->injured && !p->arrested && !p->fleeing &&
           npc_.crowd_of(id) == 0 &&
           std::ranges::none_of(freeplay_.active_events, [id](const auto& e) { return e.target == id; });
}

std::optional<std::uint32_t> Simulation::nearest_event_path(Vec3 pos, std::string_view prefix,
                                                             float max_distance, bool strict) const {
    std::optional<std::uint32_t> nearest;
    float best = max_distance * max_distance;
    for (std::uint32_t i = 0; i < paths_.size(); ++i) {
        const auto& path = paths_[i];
        if (path.mode > 1 && prefix == "path_suicide_track") continue;
        if (!same_command_name(std::string_view(path.name).substr(0, prefix.size()), prefix)) continue;
        // The director keeps the indices it finds, so it only takes the map's own paths.
        if (path.made || path.points.size() < 2) continue;
        const auto count = path.points.size() + (path.mode == 2 ? 1u : 0u);
        for (std::size_t j = 1; j < count; ++j) {
            const Vec3 a = path.points[j - 1], d = path.points[j % path.points.size()] - a;
            const float length2 = d.x * d.x + d.y * d.y;
            const float t = length2 > 0
                                ? std::clamp(((pos.x - a.x) * d.x + (pos.y - a.y) * d.y) / length2, 0.f, 1.f)
                                : 0.f;
            const float dist = distance_sq_xy(pos, a + d * t);
            if (std::isfinite(dist) && (dist < best || (!strict && !nearest && dist == best))) {
                best = dist;
                nearest = i;
            }
        }
    }
    return nearest;
}

void Simulation::update_freeplay() {
    if (!setup_.freeplay || !setup_.freeplay_params) {
        return;
    }
    const model::FreeplayParams& params = *setup_.freeplay_params;

    update_climate(params);
    update_cleanup(params);
    update_freeplay_trains();
    if (freeplay_.over) return;
    if (freeplay_.earthquake) update_earthquake();
    if (freeplay_.hail) update_hail();
    // The limits rise by TimeFactor each tick (the mode file's own comment).
    const float rise = params.rating.time_factor * static_cast<float>(tick_);
    const float limit = params.rating.upper_limit_hard + rise;
    if (setup_.challenge && params.rating.challenge_abort_rating_difference > 0 &&
        freeplay_chaos_rating(params.rating.weights) - limit >= params.rating.challenge_abort_rating_difference) {
        apply(CommandMessage{kSystemPlayer, cmd::EndFreeplay{}});
        return;
    }

    // Auto-complete director-spawned events when their primary target is resolved. A call closes only
    // when it is over: its fire is out (after it burned), its casualties are rescued or dead, its
    // crowd (after it gathered) has gone, its perpetrator is arrested or down. A call whose scene
    // never came about is called off (failed, no points), never reported as done.
    for (std::size_t i = 0; i < freeplay_.active_events.size();) {
        const ActiveFreeplayEvent& ev = freeplay_.active_events[i];
        if (!ev.target) {
            ++i;
            continue;
        }
        bool resolved = false;
        bool success = true;
        bool called_off = false;
        const auto fc = std::find_if(npc_.freeplay_crowds.begin(), npc_.freeplay_crowds.end(),
                                     [&](const FreeplayCrowd& c) { return c.event == ev.id; });
        if (auto scene = freeplay_.accidents.find(ev.id); scene != freeplay_.accidents.end()) {
            resolved = accident_finished(scene->second, success);
        } else if (freeplay_.hail && ev.id == freeplay_.hail->event) {
            resolved = hail_finished(success);
        } else if (auto call = freeplay_.patients.find(ev.id); call != freeplay_.patients.end()) {
            resolved = patient_call_finished(call->second, success);
        } else if (freeplay_.earthquake && ev.id == freeplay_.earthquake->event) {
            resolved = earthquake_finished(success);
        } else if (freeplay_.electrical && ev.id == freeplay_.electrical->event) {
            resolved = update_electric_shock(success);
        } else if (ev.type == "EFPEventFlashStrike" || is_hazmat_event(ev.type)) {
            // Ends when every casualty has left the map alive or is gone; fails when most of
            // them died (one casualty: when it died). Play observation, 2026-12-17.
            const auto found = freeplay_.casualties.find(ev.id);
            const auto casualties = found != freeplay_.casualties.end()
                                        ? std::span<const ObjectId>(found->second)
                                        : std::span<const ObjectId>(&ev.target, 1);
            std::size_t dead = 0;
            std::size_t open = 0;
            for (const ObjectId c : casualties) {
                const PersonState* p = persons_.find(c);
                if (p && p->dead) {
                    freeplay_.died.insert(c);
                }
                if (freeplay_.died.contains(c)) {
                    ++dead;
                } else if (!freeplay_.rescued.contains(c) && world_.exists(c) && p &&
                           !(is_hazmat_event(ev.type) && !p->injured && p->contamination == 0)) {
                    ++open; // still waiting; a decontaminated, uninjured person is done on the spot
                }
            }
            if (dead * 2 > casualties.size()) {
                resolved = true;
                success = false;
            } else {
                resolved = open == 0;
                if (const auto fires = freeplay_.flash_fires.find(ev.id); fires != freeplay_.flash_fires.end()) {
                    for (const ObjectId house : fires->second) {
                        if (!world_.exists(house)) {
                            success = false;
                            continue;
                        }
                        if (fire_.is_burning(house)) resolved = false;
                        if (fire_.burn_status(house) == BurnStatus::FullBurned) success = false;
                    }
                }
            }
        } else if (fc != npc_.freeplay_crowds.end()) {
            // A demonstration, riot or brawl ends when its crowd has gone (arrested, down,
            // dispersed or calmed), not when its first member is arrested, and not before it
            // gathered: a leader alone, or a crowd that ended at once, is no call. The leader
            // being gone does not end it either.
            const Crowd* crowd = npc_.crowd(fc->crowd);
            if (crowd && crowd->members.size() >= 2) {
                fc->formed = true;
            }
            if (!crowd) {
                resolved = true;
                called_off = !fc->formed;
            } else if (!fc->formed && time() - fc->opened > kCrowdMustGather) {
                apply(CommandMessage{kSystemPlayer, cmd::SetCrowd{fc->crowd, cmd::CrowdOp::Remove, kNoObject, 0, 0, false, {}}});
                resolved = true;
                called_off = true;
            }
            if (resolved) {
                if (fc->chant_sound) apply(CommandMessage{kSystemPlayer, cmd::StopSound{fc->chant_sound}});
                npc_.freeplay_crowds.erase(fc);
            }
        } else if (ev.type == kBreakdown) {
            const auto car = freeplay_.breakdowns.find(ev.target);
            if (car == freeplay_.breakdowns.end() || !world_.exists(ev.target)) {
                resolved = true;
                // Disappearance alone earns no recovery reward.
                called_off = car == freeplay_.breakdowns.end() || !car->second.recovered;
            } else if (fire_.is_burning(ev.target)) {
                const auto flags = object_flags(ev.target);
                if (flags & kTransportable) { // a second fire before the tow
                    apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{ev.target, flags & ~kTransportable}});
                }
                auto& deadline = car->second.explode_at;
                if (deadline && time() >= *deadline) {
                    deadline.reset();
                    if (!fire_.exploded(ev.target)) {
                        apply(CommandMessage{kSystemPlayer, cmd::Explode{ev.target}});
                    }
                }
            } else {
                car->second.explode_at.reset();
                if (fire_.is_smoking(ev.target)) {
                    apply(CommandMessage{kSystemPlayer, cmd::SetFireValue{ev.target, {}, FireValue::Smoking, 0}});
                }
                const auto flags = object_flags(ev.target);
                if (!(flags & kTransportable)) {
                    apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{ev.target, flags | kTransportable}});
                }
            }
        } else if ((freeplay_.water && freeplay_.water->event == ev.id) ||
                   (freeplay_.window && freeplay_.window->event == ev.id)) {
            resolved = rescue_finished(ev, success);
        } else if (auto drive = freeplay_.getaways.find(ev.id); drive != freeplay_.getaways.end()) {
            resolved = getaway_finished(drive->second, success);
        } else if (freeplay_.hostage_scene && freeplay_.hostage_scene->event == ev.id) {
            resolved = standoff_finished(*freeplay_.hostage_scene, success);
        } else if (freeplay_.bank_scene && freeplay_.bank_scene->event == ev.id) {
            resolved = standoff_finished(*freeplay_.bank_scene, success);
        } else if (freeplay_.track && freeplay_.track->event == ev.id) {
            resolved = track_rescue_finished(success);
        } else if (ev.type == "EFPEventRailwayCrossingFailure") {
            const auto* crossing = failed_crossing(ev.target);
            called_off = !crossing || std::ranges::any_of(crossing->sides, [&](const auto& gate) {
                return !world_.exists(gate.arm) || fire_.destroyed(gate.arm);
            });
            resolved = called_off || crossing->repaired;
        } else if (ev.type == "EFPEventShopLifting" || ev.type == "EFPPickpocketing") {
            const auto* p = persons_.find(ev.target);
            const auto* m = world_.mover(ev.target);
            resolved = !m || !p || p->arrested || p->dead;
            // A suspect who left the map got away; one taken to hospital did not.
            success = (p && p->arrested && !p->dead) || freeplay_.rescued.contains(ev.target);
            if (!resolved && !m->house && !m->vehicle && !p->injured && !p->fleeing &&
                !m->actions.empty() && m->actions.front().type == Action::Type::FollowPath) {
                apply(CommandMessage{kSystemPlayer,
                                     cmd::SetPersonBehaviour{ev.target, cmd::BehaviourSetting::Fleeing,
                                                             0, true, {}}});
            }
        } else if (ev.type == "EFPEventTrafficLightFailure") {
            if (!world_.exists(ev.target) || fire_.destroyed(ev.target)) {
                resolved = true;
                success = false;
            } else if (!freeplay_.failed_traffic_lights.contains(ev.target)) {
                resolved = true;
            }
        } else if (!world_.exists(ev.target)) {
            resolved = true;
            if (is_fire_event(ev.type) || ev.type == "EFPBomber") success = false;
            else if (is_crime_event(ev.type)) success = freeplay_.rescued.contains(ev.target);
        } else if (is_fire_event(ev.type)) {
            if (fire_.is_burning(ev.target)) {
                freeplay_.burn_seen.insert(ev.id);
            } else if (freeplay_.burn_seen.contains(ev.id)) {
                resolved = true;
                success = fire_.burn_status(ev.target) != BurnStatus::FullBurned;
            } else if (const auto opened = freeplay_.opened.find(ev.id);
                       opened == freeplay_.opened.end() || time() - opened->second > kNeverBurned) {
                resolved = true; // it never caught: no call
                called_off = true;
            }
        } else if (ev.type == "EFPBomber") {
            const PersonState* p = persons_.find(ev.target);
            auto timer = freeplay_.incidents.find(ev.id);
            resolved = !p || p->arrested || p->dead || timer == freeplay_.incidents.end();
            success = p && p->arrested && !p->dead && timer != freeplay_.incidents.end();
            if (!resolved) {
                const auto& incident = timer->second;
                if (time() >= incident.due || !world_.exists(incident.charge) ||
                    fire_.is_burning(incident.charge) || fire_.destroyed(incident.charge)) {
                    if (time() >= incident.due && !fire_.is_burning(incident.charge))
                        ignite_charge(incident.charge);
                    resolved = true;
                    success = false;
                }
            }
        } else if (is_crime_event(ev.type)) {
            const PersonState* p = persons_.find(ev.target);
            resolved = !p || p->arrested || p->dead || (ev.type == "EFPRabidDog" && p->injured);
            if (!p && !freeplay_.rescued.contains(ev.target)) success = false;
            if (!resolved && ev.type == "EFPRabidDog") {
                const auto* dog = world_.mover(ev.target);
                auto timer = freeplay_.incidents.find(ev.id);
                if (dog && dog->actions.empty() && timer != freeplay_.incidents.end() &&
                    time() >= timer->second.due) {
                    timer->second.due = time() + timer->second.interval;
                    if (auto victim = nearby_civilian(world_.position(dog->slot), timer->second.radius))
                        apply(CommandMessage{kSystemPlayer,
                                             cmd::FistFight{ev.target, victim, false, ActionInsert::NewList}});
                }
            }
        }
        if (!resolved && ev.type == "EFPArsonist") {
            auto timer = freeplay_.incidents.find(ev.id);
            if (timer != freeplay_.incidents.end() && time() >= timer->second.due) {
                auto& incident = timer->second;
                incident.due = time() + incident.interval;
                const Vec3 at = world_.position(world_.slot(ev.target));
                float nearest = incident.radius * incident.radius;
                ObjectId fuel;
                for (std::uint32_t slot = 0; slot < world_.size(); ++slot) {
                    const auto id = world_.id(slot);
                    if (world_.kind(slot) == ObjectKind::Person || world_.owner(slot) != kNoPlayer ||
                        (world_.flags(slot) & kHidden) || !fire_.has_fire(id) || fire_.is_burning(id) ||
                        fire_.destroyed(id) ||
                        freeplay_.wrecks.contains(id)) continue;
                    const float distance = range_distance_sq(slot, at);
                    if (distance <= nearest) {
                        nearest = distance;
                        fuel = id;
                    }
                }
                if (fuel) apply(CommandMessage{kSystemPlayer, cmd::Ignite{fuel, {}, 0}});
            }
        }
        if (called_off) {
            success = false;
        }
        if (resolved) {
            const std::int32_t id = ev.id;
            const std::int32_t worth = called_off ? 0 : ev.worth;
            const std::int32_t money = called_off ? 0 : event_score(params, ev.type);
            apply(CommandMessage{kSystemPlayer, cmd::FinishFreeplayEvent{id, success, worth}});
            if (money != 0) {
                apply(CommandMessage{kSystemPlayer, cmd::AddMoney{success ? money : -money}});
            }
            continue;
        }
        ++i;
    }

    if (freeplay_.water && !freeplay_.water->event) {
        update_water_approach();
        if (!freeplay_.water || freeplay_.water->event) return;
    }
    if (freeplay_.track && !freeplay_.track->event) {
        update_track_approach();
        if (!freeplay_.track || freeplay_.track->event) return;
    }
    // Approaches reserve one slot each. Only dispatch starts the gap between announcements.
    const auto next_id = freeplay_.next_event_id;
    for (auto* scene : {&freeplay_.hostage_scene, &freeplay_.bank_scene}) {
        if (*scene && !(*scene)->event) update_hostage_entry(*scene);
        if (freeplay_.next_event_id != next_id) return;
    }
    if (freeplay_.car_theft) update_car_theft();
    if (freeplay_.next_event_id != next_id) return;
    if (freeplay_.pickpocket) update_pickpocket();
    if (freeplay_.next_event_id != next_id) return;
    if (freeplay_.event_frequency_factor <= 0.0f) {
        return;
    }
    const double now = time();
    if (now < static_cast<double>(params.initial_event_wait_duration)) {
        return;
    }
    if (freeplay_chaos_rating(params.rating.weights) >= limit) {
        return;
    }
    if (now - freeplay_.last_event_time < static_cast<double>(freeplay_.next_min_gap)) {
        return;
    }

    const bool approaching = freeplay_.track && !freeplay_.track->event;
    const auto open = std::ranges::count_if(freeplay_.active_events, [](const auto& e) { return bool(e.target); });
    const bool walking_to_water = freeplay_.water && !freeplay_.water->event;
    const bool awaiting_hail = freeplay_.hail && !freeplay_.hail->event;
    const bool awaiting_quake = freeplay_.earthquake && !freeplay_.earthquake->event;
    const bool taking_hostages = freeplay_.hostage_scene && !freeplay_.hostage_scene->event;
    const bool entering_bank = freeplay_.bank_scene && !freeplay_.bank_scene->event;
    const bool stealing = freeplay_.car_theft.has_value(), picking = freeplay_.pickpocket.has_value();
    const auto running = open + approaching + walking_to_water + awaiting_hail + awaiting_quake +
                         taking_hostages + entering_bank + stealing + picking;
    if (freeplay_.open_limit <= 3 && running >= freeplay_.open_limit) return;

    // Idle time starts when the last scene closes. The boost multiplies
    // individual event chances, even after an idle spell with no open calls.
    const bool idle = running == 0 && now - freeplay_.last_finish_time > params.max_idle_duration;
    double scale = static_cast<double>(freeplay_.event_frequency_factor) * dt_ / 600.0;
    if (!freeplay_.attempted_event || idle) scale *= params.initial_event_frequency_boost;
    if (!(scale > 0)) return;

    std::vector<const model::FreeplayEventDef*> candidates;
    const model::FreeplayEventDef* repeat = nullptr;
    for (const auto& ev : params.events) {
        if (!ev.enabled || ev.average_frequency <= 0 || (ev.name == kAccident && freeplay_.layouts.empty())) {
            continue;
        }
        if (freeplay_.earthquake && ev.name == "EFPEarthquake") continue;
        if (freeplay_.electrical && ev.name == "EFPElectricShock") continue;
        if (ev.name == "EFPHail" && (freeplay_.hail || freeplay_.weather.rain < 0.5f)) continue;
        if (freeplay_.track && ev.name == "EFPEventSuicideTrack") continue;
        if (freeplay_.water && ev.name == "EFPEventSuicideDrowning") continue;
        if (freeplay_.window && ev.name == "EFPEventSuicideWindow") continue;
        const auto cap = setup_.compat.max_open_events.find(ev.name);
        const auto maximum = cap == setup_.compat.max_open_events.end() ? 1 : cap->second;
        if (std::ranges::count_if(freeplay_.active_events, [&](const auto& event) {
                return event.target && event.type == ev.name;
            }) >= maximum) continue;
        const float factor = ev.name == "EFPEventFlashStrike" && !params.climate.empty()
                                 ? freeplay_.weather.flash
                                 : freeplay_time_factor(timezone_tag(ev.name));
        const double chance = ev.average_frequency * factor * scale;
        if (!(chance > 0) || rng_unit(freeplay_.rng) >= chance) continue;
        // Prefer variety among passing rolls. Keep single-class maps playable.
        if (!freeplay_.tasks.empty() && freeplay_.tasks.back().type == ev.name) {
            repeat = &ev;
        } else {
            candidates.push_back(&ev);
        }
    }

    // Draw without replacement. A missing scene only rules out this candidate.
    while (!candidates.empty()) {
        const auto pick = rng_index(freeplay_.rng, candidates.size());
        const auto* def = candidates[pick];
        candidates[pick] = candidates.back();
        candidates.pop_back();
        freeplay_.attempted_event = true;
        const auto before = freeplay_.next_event_id;
        spawn_freeplay_event(*def);
        if (freeplay_.next_event_id != before || (!picking && freeplay_.pickpocket) ||
            (!stealing && freeplay_.car_theft) ||
            (!awaiting_quake && freeplay_.earthquake) ||
            (!awaiting_hail && freeplay_.hail) ||
            (!taking_hostages && freeplay_.hostage_scene && !freeplay_.hostage_scene->event) ||
            (!entering_bank && freeplay_.bank_scene && !freeplay_.bank_scene->event) ||
            (!walking_to_water && freeplay_.water && !freeplay_.water->event) ||
            (!approaching && freeplay_.track && !freeplay_.track->event)) return;
    }
    if (repeat) {
        freeplay_.attempted_event = true;
        spawn_freeplay_event(*repeat);
    }
}

// Prefer ordinary civilian traffic. A named parked vehicle may be a script's
// equipment or a prepared scene, so only consider anonymous or parking cars there.
ObjectId Simulation::start_breakdown(const model::FreeplayEventDef& def) {
    std::vector<ObjectId> moving, parked;
    for (const Mover& m : world_.movers()) {
        const auto id = m.id;
        if (world_.kind(m.slot) != ObjectKind::Vehicle || (world_.flags(m.slot) & (kHidden | kUnplaced)) ||
            m.loaded_on || m.enclosed_person || m.chasing || m.airborne || !m.passengers.empty() ||
            !m.transports.empty() || !m.carried_objects.empty() || freeplay_.wrecks.contains(id) ||
            is_player_unit(id) || !fire_.has_fire(id) || fire_.is_smoking(id) || fire_.energy(id) <= 0 ||
            fire_.exploded(id)) {
            continue;
        }
        if (rail_vehicle(setup_.compat, world_, m)) continue;
        const auto type = vehicle_type(id);
        namespace vt = model::vehicle_type;
        if (type != vt::kNone && type != vt::kTaxi && type != vt::kBus && type != vt::kDriverCar) {
            continue; // ordinary cars, taxis, buses and driver cars
        }
        const auto terrain = m.params.mover_class;
        if (terrain != MoverClass::Car && terrain != MoverClass::Truck && terrain != MoverClass::Offroad &&
            terrain != MoverClass::Traffic) {
            continue;
        }
        if (m.traffic || (!m.actions.empty() && m.actions.front().type == Action::Type::FollowPath)) {
            moving.push_back(id);
        } else if (m.actions.empty()) {
            const auto& name = world_.name(m.slot);
            if (name.empty() || same_command_name(name, "Unnamed") || same_command_name(name, "parking")) {
                parked.push_back(id);
            }
        }
    }
    for (auto* pool : {&moving, &parked}) {
        while (!pool->empty()) {
            const auto pick = rng_index(freeplay_.rng, pool->size());
            const ObjectId id = (*pool)[pick];
            (*pool)[pick] = pool->back();
            pool->pop_back();
            apply(CommandMessage{kSystemPlayer, cmd::Ignite{id, {}, 0}});
            if (!fire_.is_burning(id)) {
                continue; // fireproof or burnt out: leave its traffic order alone
            }
            apply(CommandMessage{kSystemPlayer, cmd::StopMovement{id}});
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{id, object_flags(id) & ~kTransportable}});
            // Mode files give a mean in seconds and specify 50% spread.
            const float mean = def.param_float("AverageTimeTillExplode", 90);
            const double delay = (std::isfinite(mean) && mean > 0 ? mean : 90) * (0.5 + rng_unit(freeplay_.rng));
            freeplay_.breakdowns[id].explode_at = time() + delay;
            freeplay_.wrecks.insert(id);
            return id;
        }
    }
    return kNoObject;
}

// Part of FinishFreeplayEvent. Restore the hidden layout, retaining the static map
// objects for their collision shapes. Never reissue a removed id: old orders,
// snapshots and the completed task still refer to the previous incident.
void Simulation::reset_accident(AccidentScene scene) {
    scene.people.clear();
    scene.props.clear();
    for (auto& placement : scene.placements) {
        const auto& spec = placement.spec;
        const ObjectId old = placement.current;
        const auto slot = world_.slot(old);
        if (slot != World::kNoSlot && !world_.mover(old)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetHidden{old, true}});
            world_.set_position(slot, spec.position);
            world_.set_rotation(slot, spec.rotation);
            scene.props.push_back(old);
            continue;
        }
        // A script may close a call early. Never take a patient out of a unit
        // or delete something a player is carrying.
        if (slot != World::kNoSlot) {
            const Mover* m = world_.mover(old);
            const PersonState* p = persons_.find(old);
            if (world_.owner(slot) == kNoPlayer && !m->vehicle && !m->loaded_on && !(p && p->carried_by)) {
                apply(CommandMessage{kSystemPlayer, cmd::Remove{old}});
            }
        }
        if (!world_.exists(old)) {
            object_flags_.erase(old);
        }
        const ObjectId id = world_.create(spec);
        if (!id) {
            return;
        }
        placement.current = id;
        if (spec.kind == ObjectKind::Vehicle) {
            init_unit(world_.ensure_mover(id, placement.params), spec.prototype);
        } else if (spec.kind == ObjectKind::Person) {
            world_.ensure_mover(id, placement.params);
            add_person(id, spec.prototype, placement.traits ? &*placement.traits : nullptr, false);
            if (placement.blocked_person) {
                const auto flags = object_flags(id) | detail::kBlockedPerson;
                apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{id, flags}});
            }
        }
        fire_.add_object(world_, id);
        created_.push_back(id);
        if (old == scene.primary) {
            scene.primary = id;
        }
        auto wreck = std::find_if(scene.wrecks.begin(), scene.wrecks.end(),
                                  [&](const auto& w) { return w.id == old; });
        if (wreck != scene.wrecks.end()) {
            wreck->id = id;
        } else if (spec.kind == ObjectKind::Person) {
            scene.people.push_back(id);
        } else {
            scene.props.push_back(id);
        }
    }
    std::erase_if(created_, [&](ObjectId id) { return !world_.exists(id); });
    freeplay_.layouts.emplace(scene.key, std::move(scene));
}

// Match links inside the chosen scene only: a typo must never trap an unrelated person.
ObjectId Simulation::start_accident(const model::FreeplayEventDef& def) {
    const float safety = def.param_float("SafetyRadius", 0) * kCleanupUnitsPerMetre;
    const auto available = [&](ObjectId id) {
        const auto s = world_.slot(id);
        return s != World::kNoSlot && (world_.flags(s) & kHidden) && world_.owner(s) == kNoPlayer;
    };
    std::vector<decltype(freeplay_.layouts)::iterator> candidates;
    for (auto it = freeplay_.layouts.begin(); it != freeplay_.layouts.end(); ++it) {
        const auto& scene = it->second;
        if (!std::all_of(scene.people.begin(), scene.people.end(), available) ||
            !std::all_of(scene.props.begin(), scene.props.end(), available) ||
            !std::all_of(scene.wrecks.begin(), scene.wrecks.end(), [&](const auto& w) { return available(w.id); })) {
            continue;
        }
        const Vec3 at = world_.position(world_.slot(scene.primary));
        if (safety > 0 && std::any_of(world_.movers().begin(), world_.movers().end(), [&](const Mover& m) {
                return world_.owner(m.slot) != kNoPlayer && !(world_.flags(m.slot) & kHidden) &&
                       distance_xy(at, world_.position(m.slot)) < safety;
            })) {
            continue;
        }
        candidates.push_back(it);
    }
    if (candidates.empty()) {
        return kNoObject;
    }
    const auto chosen = candidates[rng_index(freeplay_.rng, candidates.size())];
    auto& scene = freeplay_.accidents[freeplay_.next_event_id];
    scene = std::move(chosen->second);
    freeplay_.layouts.erase(chosen);
    for (const ObjectId prop : scene.props) {
        apply(CommandMessage{kSystemPlayer, cmd::SetHidden{prop, false}});
    }
    std::set<ObjectId> trapped;
    for (const auto& w : scene.wrecks) {
        freeplay_.wrecks.insert(w.id);
        apply(CommandMessage{kSystemPlayer, cmd::SetHidden{w.id, false}});
        // Transportable, with OF_PERSON_ENCLOSED set only for a valid link.
        apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{w.id, (w.flags | kTransportable) & ~1u}});
        if (!w.linked_person.empty()) {
            const auto match = std::find_if(scene.people.begin(), scene.people.end(), [&](ObjectId id) {
                return same_command_name(world_.name(world_.slot(id)), w.linked_person);
            });
            if (match != scene.people.end() && !trapped.contains(*match)) {
                const ObjectId person = *match;
                apply(CommandMessage{kSystemPlayer, cmd::SetEnclosedPerson{w.id, person}});
                if (const auto* car = world_.mover(w.id); car && car->enclosed_person == person)
                    trapped.insert(person);
            }
        }
    }
    // A layout may also place a healthy bystander (BFERF). Preserve the map's
    // injury state for unlinked people when it supplied one.
    std::erase_if(scene.people, [&](ObjectId person) {
        const auto* p = persons_.find(person);
        if (setup_.person_traits && p && !p->injured && !trapped.contains(person)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetHidden{person, false}});
            return true;
        }
        return false;
    });
    const float drain = def.param_float("LifeDrain", -1);
    for (const ObjectId person : scene.people) {
        if (!trapped.contains(person)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetHidden{person, false}});
            freeplay_.casualty_placements[person] = true;
        }
        apply(CommandMessage{kSystemPlayer, cmd::InjurePerson{person}});
        if (drain >= 0 && std::isfinite(drain)) {
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonValue{person, PersonValue::InjuredLifeDrain, drain}});
        }
    }
    return scene.primary;
}

// A script can show or injure the patient before showing the car or trapping its driver.
// Check the finished layout once, in ID order, not every time traffic passes a patient.
void Simulation::place_accident_casualties() {
    constexpr float kSearchRadius = 400;
    const auto move_clear = [&](const Mover& m, Vec3 at) {
        // The dry-land search sees live vehicles and people already moved this tick.
        const auto spot = free_places(m.id, {&at, 1}, at, m.heading, kSearchRadius, 0, 0, true).front();
        if (spot) apply(CommandMessage{kSystemPlayer, cmd::SetPosition{m.id, *spot}});
    };
    std::vector<ObjectId> roadside;
    for (const auto& [id, accident] : freeplay_.casualty_placements) {
        const auto* p = persons_.find(id);
        const auto* m = world_.mover(id);
        if (!p || !p->injured || p->dead || p->role != PersonRole::Civilian || p->carried_by || p->led_by ||
            p->arrested || !m || m->vehicle || m->house || m->loaded_on ||
            world_.owner(m->slot) != kNoPlayer || (object_flags(id) & detail::kBlockedPerson) ||
            (world_.flags(m->slot) & (kHidden | kUnplaced | kInVehicle | kInHouse | kCarried))) continue;

        const Vec3 at = world_.position(m->slot);
        const auto f = footprint_of(m, m->slot, at, m->heading);
        const Obstacle room{at.x, at.y, f.half_length, f.half_width, m->heading, at.z, at.z + 60, id};
        const auto blocked = [&](const Mover& car) {
            if (!car.ground_vehicle() || !car.collides || car.loaded_on || car.vehicle ||
                (world_.flags(car.slot) & (kHidden | kUnplaced | kInVehicle))) return false;
            const auto body = footprint(world_, car, world_.position(car.slot), 150);
            if (body.z_min >= room.z_max || body.z_max <= room.z_min || !overlaps(body, room)) return false;
            return accident || car.enclosed_person || (object_flags(car.id) & kTransportable) ||
                   freeplay_.wrecks.contains(car.id) || fire_.destroyed(car.id);
        };
        // The search snaps to ground. Leave off-ground placements (e.g. SetPlacementNone) intact.
        if (water_at(at) || std::abs(at.z - ground_height_near(at)) > 1.0f) continue;
        if (std::ranges::any_of(world_.movers(), blocked)) move_clear(*m, at);
        else if (accident) roadside.push_back(id);
    }

    // Separate shared drop points only for confirmed accidents and extractions.
    // Clear the cars first so their occupants don't displace
    // someone already lying safely beside them.
    for (const auto id : roadside) {
        const auto& m = *world_.mover(id);
        const Vec3 at = world_.position(m.slot);
        const auto stacked = [&](const PersonState& other) {
            if (other.id == id || !other.injured || other.carried_by || other.led_by) return false;
            const auto* o = world_.mover(other.id);
            if (!o || o->vehicle || o->house || o->loaded_on ||
                (world_.flags(o->slot) & (kHidden | kUnplaced | kInVehicle | kInHouse | kCarried))) return false;
            const Vec3 there = world_.position(o->slot);
            return std::abs(there.z - at.z) <= 1.0f && distance_xy(at, there) < detail::kPersonSpacing;
        };
        if (std::ranges::any_of(persons_.all(), stacked)) move_clear(m, at);
    }
    freeplay_.casualty_placements.clear();
}

bool Simulation::accident_finished(const AccidentScene& scene, bool& success) {
    bool open = false;
    std::size_t lost = 0;
    for (const ObjectId id : scene.people) {
        if (freeplay_.rescued.contains(id)) {
            continue;
        }
        const PersonState* p = persons_.find(id);
        if (!world_.exists(id) || !p || p->dead) {
            ++lost; // removing a living patient without transport is not a rescue
        } else {
            open = true;
        }
    }
    for (const auto& w : scene.wrecks) {
        if (const auto* wreck = world_.mover(w.id)) {
            if (wreck->enclosed_person && !world_.exists(wreck->enclosed_person)) {
                apply(CommandMessage{kSystemPlayer, cmd::RemoveEnclosedPerson{w.id}});
            }
            open = true;
        }
    }
    success = lost * 2 <= scene.people.size();
    return !open;
}

bool Simulation::available_getaway(const Mover& m, bool parked) const {
    if (world_.kind(m.slot) != ObjectKind::Vehicle || world_.owner(m.slot) != kNoPlayer ||
        (world_.flags(m.slot) & (kHidden | kUnplaced)) || m.loaded_on || m.enclosed_person ||
        m.chasing || m.gave_up || m.airborne || m.stretcher_patient || !m.passengers.empty() || !m.transports.empty() ||
        !m.carried_objects.empty() || freeplay_.wrecks.contains(m.id) || freeplay_.breakdowns.contains(m.id) ||
        fire_.is_burning(m.id) || fire_.destroyed(m.id) || is_player_unit(m.id) ||
        rail_vehicle(setup_.compat, world_, m)) return false;
    const auto kind = m.params.mover_class;
    if (kind != MoverClass::Car && kind != MoverClass::Traffic && kind != MoverClass::Offroad) return false;
    if (parked)
        return m.initially_parked && m.actions.empty() && same_command_name(world_.name(m.slot), "stolencar");
    return vehicle_type(m.id) == model::vehicle_type::kNone &&
           (m.actions.empty() ? m.object_path >= 0 : m.actions.front().type == Action::Type::FollowPath);
}

void Simulation::spawn_freeplay_event(const model::FreeplayEventDef& def) {
    ObjectId target;
    Vec3 pos{};
    if (!roads_.nodes().empty()) {
        pos = roads_.nodes()[rng_index(freeplay_.rng, roads_.nodes().size())];
    }

    if (def.name == "EFPEventRailwayCrossingFailure") {
        start_crossing_failure(def);
        return;
    }
    if (def.name == "EFPElectricShock") {
        start_electric_shock(def);
        return;
    }
    if (def.name == "EFPHail") {
        start_hail(def);
        return;
    }
    if (def.name == "EFPGasExplosion" || def.name == "EFPBombExplosion") {
        start_explosion(def);
        return;
    }
    if (try_patient_or_fire_call(def)) return;
    if (def.name == "EFPEventSuicideDrowning") {
        start_water_rescue(def);
        return;
    }
    if (def.name == "EFPEventSuicideWindow") {
        start_window_rescue(def);
        return;
    }
    if (def.name == "EFPEventSuicideTrack") {
        start_track_rescue(def);
        return;
    }
    if (def.name == "EFPHostageTaking" || def.name == "EFPBankRobbery") {
        start_hostage_taking(def);
        return;
    }
    if (def.name == "EFPPickpocketing") {
        start_pickpocket(def);
        return;
    }
    if (def.name == "EFPEventShopLifting") {
        target = start_shoplifting(def, pos);
        if (target) announce_freeplay_event(def, target, pos);
        return;
    }

    auto pick_civilian = [&]() -> ObjectId {
        std::vector<ObjectId> pool;
        for (const PersonState& p : persons_.all()) {
            if (freeplay_.reserved_for_rescue(p.id)) continue;
            const std::uint32_t s = world_.slot(p.id);
            if (s == World::kNoSlot || (world_.flags(s) & (kHidden | kUnplaced)) || world_.owner(s) != kNoPlayer) {
                continue;
            }
            const auto* mover = world_.mover(p.id);
            if (!mover || mover->house || mover->vehicle || mover->vehicle_like() ||
                p.role != PersonRole::Civilian || p.carried_by || p.led_by || p.dead || p.injured ||
                p.arrested || p.behaviour == kBehaviourCivilianHostage || npc_.crowd_of(p.id) != 0) {
                continue;
            }
            pool.push_back(p.id);
        }
        if (!pool.empty()) {
            return pool[rng_index(freeplay_.rng, pool.size())];
        }
        const ObjectId id = world_.next_id();
        apply(CommandMessage{kSystemPlayer, cmd::Spawn{ObjectKind::Person, "", "civilian", pos, 0.0f, kNoPlayer}});
        return world_.exists(id) ? id : kNoObject;
    };

    ObjectId charge;
    double bomber_fuse = 0.0;
    if (def.name == "EFPEventTrafficLightFailure") {
        std::vector<ObjectId> lamps;
        for (const Signal& s : signals_) {
            for (const SignalGroup& g : s.groups) {
                for (const ObjectId id : g.lamps) {
                    const std::uint32_t slot = world_.slot(id);
                    if (slot == World::kNoSlot || (world_.flags(slot) & (kHidden | kUnplaced)) ||
                        fire_.destroyed(id) || fire_.is_burning(id) || (object_flags(id) & kUsable) ||
                        std::ranges::find(freeplay_.active_events, id, &ActiveFreeplayEvent::target) !=
                            freeplay_.active_events.end()) {
                        continue;
                    }
                    lamps.push_back(id);
                }
            }
        }
        if (!lamps.empty()) {
            target = lamps[rng_index(freeplay_.rng, lamps.size())];
            pos = world_.position(world_.slot(target));
            if (const auto id = announce_freeplay_event(def, target, pos)) {
                freeplay_.failed_traffic_lights.emplace(target, id);
                apply(CommandMessage{kSystemPlayer,
                                     cmd::SetObjectFlags{target, object_flags(target) | kUsable}});
                apply(CommandMessage{kSystemPlayer, cmd::SetLight{target, LightKind::TrafficLight, 0}});
            }
            return;
        }
    } else if (def.name == "EFPEarthquake") {
        start_earthquake(def);
        return;
    } else if (is_fire_event(def.name)) {
        std::vector<ObjectId> burnables;
        for (std::uint32_t s = 0; s < world_.size(); ++s) {
            const ObjectId id = world_.id(s);
            if (world_.owner(s) != kNoPlayer || (world_.flags(s) & kHidden) || freeplay_.wrecks.contains(id)) {
                continue;
            }
            if (fire_.has_fire(id) && !fire_.is_burning(id)) {
                burnables.push_back(id);
            }
        }
        if (!burnables.empty()) {
            target = burnables[rng_index(freeplay_.rng, burnables.size())];
            pos = world_.position(world_.slot(target));
            apply(CommandMessage{kSystemPlayer, cmd::Ignite{target, {}, 0.0f}});
            if (!fire_.is_burning(target)) {
                target = kNoObject; // it did not catch: no call
            }
        }
    } else if (is_hazmat_event(def.name)) {
        target = pick_civilian();
        if (target) {
            pos = world_.position(world_.slot(target));
            apply(CommandMessage{kSystemPlayer, cmd::Contaminate{target, def.name == "EFPBirdFlu"
                ? cmd::ContaminationKind::Biological : cmd::ContaminationKind::Atomic, true}});
        }
    } else if (def.name == kAccident) {
        target = start_accident(def);
        if (target) {
            pos = world_.position(world_.slot(target));
        }
    } else if (def.name == kBreakdown) {
        target = start_breakdown(def);
        if (target) {
            pos = world_.position(world_.slot(target));
        }
    } else if (def.name == "EFPAmokDrive" || def.name == "EFPEventCarTheft") {
        start_vehicle_crime(def);
        return;
    } else if (def.name == "EFPRabidDog") {
        std::vector<ObjectId> dogs;
        for (const PersonState& p : persons_.all()) {
            const std::uint32_t s = world_.slot(p.id);
            const Mover* m = world_.mover(p.id);
            if (s == World::kNoSlot || !m || (world_.flags(s) & (kHidden | kUnplaced)) ||
                world_.owner(s) != kNoPlayer || p.role != PersonRole::Animal || p.rescue_dog ||
                p.dead || p.injured || p.arrested || p.carried_by || p.led_by ||
                m->vehicle || m->house || m->vehicle_like() ||
                std::ranges::any_of(freeplay_.active_events, [&](const auto& e) { return e.target == p.id; })) {
                continue;
            }
            dogs.push_back(p.id);
        }
        const float radius = std::clamp(def.param_float("MaxDistance", 50), 0.f, 500.f) * 100;
        while (!dogs.empty()) {
            const auto idx = rng_index(freeplay_.rng, dogs.size());
            const auto dog = dogs[idx];
            dogs[idx] = dogs.back();
            dogs.pop_back();
            pos = world_.position(world_.slot(dog));
            if (const auto victim = nearby_civilian(pos, radius)) {
                target = dog;
                apply(CommandMessage{kSystemPlayer, cmd::FistFight{dog, victim, false, ActionInsert::NewList}});
                break;
            }
        }
    } else if (spawn_gang_event(def, target, pos)) {
        // A gunman, rowdy, murderer, demonstration, riot mob or brawl (crowds.cpp).
    } else if (def.name == "EFPBomber") {
        // The map charge supplies the position, damage and blast radius.
        // Reserve it until the fuse expires or the suspect is caught.
        charge = explosion_marker(false);
        if (!charge) return;
        pos = world_.position(world_.slot(charge));
        const auto radius = std::clamp(def.param_float("MaxDistance", 75), 0.f, 500.f) * 100;
        target = nearby_civilian(pos, radius);
        if (!target) return;
        const bool armed = rng_unit(freeplay_.rng) * 100 < def.param_float("Armed", 75);
        if (armed) apply(CommandMessage{kSystemPlayer, cmd::SetEquipment{target, model::kEquipPistol}});
        start_thief_escape(target, armed ? GangsterBehaviour::CivilArmed : GangsterBehaviour::CivilUnarmed, {});
        const float lo = std::max(0.f, def.param_float("MinBombTime", 90));
        const float hi = std::max(lo, def.param_float("MaxBombTime", 120));
        bomber_fuse = lo + rng_unit(freeplay_.rng) * (hi - lo);
    } else if (is_crime_event(def.name)) {
        target = pick_civilian();
        if (target) {
            pos = world_.position(world_.slot(target));
            start_thief_escape(target, GangsterBehaviour::CivilUnarmed, {});
        }
    }

    // No scene, no call: an event that found nobody and nothing to happen to (or one the director
    // does not play out: zombies) would stay in the list for ever.
    // The next tick draws another.
    if (!target) {
        return;
    }
    if (const auto id = announce_freeplay_event(def, target, pos)) {
        if (is_fire_event(def.name)) {
            freeplay_.opened[id] = time();
            if (fire_.is_burning(target)) {
                freeplay_.burn_seen.insert(id); // burning from the start: out means over
            }
        }
        if (def.name == "EFPArsonist") {
            freeplay_.incidents[id] = {time(), std::max(1.f, def.param_float("TimeToNextArson", 45)),
                                       std::clamp(def.param_float("MaxDistance", 50), 0.f, 500.f) * 100,
                                       {}};
        } else if (def.name == "EFPRabidDog") {
            const auto flags = object_flags(target);
            const auto resistance = persons_.find(target)->resistance[static_cast<std::size_t>(InjuryReason::Energy)];
            freeplay_.incidents[id] = {time(), .5f,
                std::clamp(def.param_float("MaxDistance", 50), 0.f, 500.f) * 100, {},
                resistance, !(flags & kShootable)};
            apply(CommandMessage{kSystemPlayer, cmd::SetPersonResistance{
                target, InjuryReason::Energy, def.param_float("Resistance", 10000)}});
            apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{target, flags | kShootable}});
        } else if (def.name == "EFPBomber") {
            freeplay_.incidents[id] = {time() + bomber_fuse, 0.f, 0.f, charge};
        }
        if (is_hazmat_event(def.name)) {
            freeplay_.casualties[id] = {target};
        }
    }
}

std::int32_t Simulation::announce_freeplay_event(const model::FreeplayEventDef& def, ObjectId target, Vec3 pos) {
    const std::string key = def.supervisor_start.empty() ? def.name : def.supervisor_start;
    const std::int32_t id = freeplay_.next_event_id;
    apply(CommandMessage{kSystemPlayer, cmd::ShowFreeplayEvent{key, pos, def.name, def.worth}});
    // The dispatcher's clip in the supervisor window (ID_SUPERV_EVENT09.mpg for a vehicle fire).
    if (!def.supervisor_start.empty()) {
        apply(CommandMessage{kSystemPlayer, cmd::ShowMessage{MessageKind::Supervisor, kNoObject, def.supervisor_start,
                                                             -1.0f, {1, 1, 1}}});
    }
    if (!freeplay_.active_events.empty() && freeplay_.active_events.back().id == id) {
        freeplay_.active_events.back().target = target;
        if (!freeplay_.tasks.empty() && freeplay_.tasks.back().id == id) {
            freeplay_.tasks.back().target = target;
            freeplay_.tasks_view = std::make_shared<const FreeplayTaskList>(freeplay_.tasks);
        }
        freeplay_.last_event_time = time();
        freeplay_.next_min_gap = std::max(0.0f, setup_.freeplay_params->min_duration_between_events +
                                                  def.min_duration_offset);
        return id;
    }
    return 0;
}

} // namespace oe::sim

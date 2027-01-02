#include "oe/sim/simulation.hpp"
#include "bird_flight.hpp"
#include "simulation_names.hpp"
#include "simulation_timing.hpp"
#include "walk_batch.hpp"

#include <algorithm>

namespace oe::sim {

using detail::lower_ascii;
using detail::Clock;
using detail::ms_since;
using detail::wrap_time_of_day;

namespace {

constexpr float kDoorCloseVolume = 0.3f;   // a door is quieter than engines and sirens

} // namespace

float Simulation::random01() {
    rng_ = rng_ * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<float>(rng_ >> 40) / static_cast<float>(1u << 24);
}

void Simulation::note_refusal(std::size_t first_event) {
    for (std::size_t i = first_event; rejection_.empty() && i < events_.size(); ++i) {
        if (const auto* no = std::get_if<event::CommandRejected>(&events_[i])) {
            rejection_ = no->reason.empty() ? "refused" : no->reason;
        }
    }
}

void Simulation::execute(const CommandMessage& message) {
    // Events of commands applied between ticks go out with the next tick's events.
    // A script callback inside apply() may execute() again: only the outermost call swaps.
    // Inside a hook only the commands the bridge allows come here; the engine may be walking
    // the fire events, so they stay where they are.
    if (in_hook_) {
        events_.swap(early_events_);
        const std::size_t before = events_.size();
        apply(message);
        note_refusal(before);
        events_.swap(early_events_);
        return;
    }
    const bool outer = execute_depth_++ == 0;
    if (outer) events_.swap(early_events_);
    const std::size_t before = events_.size();
    apply(message);
    // Not every module notes its refusals: a script's call must still hear of them.
    note_refusal(before);
    ++hook_mute_;
    take_fire_events(); // and the persons' events
    --hook_mute_;
    if (outer) events_.swap(early_events_);
    --execute_depth_;
}

void Simulation::remember_fire_events() {
    for (const Event& e : events_) {
        const bool show = std::holds_alternative<event::AirDrop>(e) ||
                          std::holds_alternative<event::RotorDust>(e) ||
                          std::holds_alternative<event::Exploded>(e) || std::holds_alternative<event::Collapsed>(e) ||
                          std::holds_alternative<event::Flashover>(e) || std::holds_alternative<event::FlaredUp>(e) ||
                          (std::holds_alternative<event::ThingThrown>(e) &&
                           std::get<event::ThingThrown>(e).kind == ThrowKind::Molotov);
        if (show) {
            recent_fire_events_.push_back({++event_seq_, e});
        }
        const bool combat = std::holds_alternative<event::ShotFired>(e) || std::holds_alternative<event::FistHit>(e) ||
                            std::holds_alternative<event::PersonInjured>(e) ||
                            std::holds_alternative<event::PersonDied>(e) ||
                            std::holds_alternative<event::VehicleDebris>(e);
        if (combat) {
            recent_combat_events_.push_back({++event_seq_, e});
        }
    }
    // The last 64: they are rare, and a view reads them within a second.
    constexpr std::size_t keep = 64;
    if (recent_fire_events_.size() > keep) {
        recent_fire_events_.erase(recent_fire_events_.begin(),
                                  recent_fire_events_.end() - static_cast<std::ptrdiff_t>(keep));
    }
    // Shots come faster (an active shooter, a shoot-out): the last 128, about a second of a big fight.
    constexpr std::size_t keep_combat = 128;
    if (recent_combat_events_.size() > keep_combat) {
        recent_combat_events_.erase(recent_combat_events_.begin(),
                                    recent_combat_events_.end() - static_cast<std::ptrdiff_t>(keep_combat));
    }
}

void Simulation::refresh_walk_mesh() {
    if (!nav_mesh_.has_dirty_tiles()) {
        return;
    }
    wait_for_routes();
    if (!nav_mesh_.rebuild_dirty_tiles() || nav_mesh_.empty()) {
        return;
    }
    if (!walk_batch_) {
        walk_batch_ = std::make_shared<WalkBatch>();
        nav_scratch_ = std::make_unique<NavMeshScratch>();
    }
    // A gate can close across a route already being walked. Restart only
    // orders whose remaining segments cross a rebuilt tile and have become impassable.
    for (auto& m : world_.movers()) {
        if (m.vehicle_like() || m.house || m.actions.empty() || !m.actions.front().started ||
            (m.actions.front().type != Action::Type::Move && m.actions.front().type != Action::Type::MoveWithHose &&
             m.actions.front().type != Action::Type::FollowPath && m.actions.front().type != Action::Type::Flee)) {
            continue;
        }
        if (m.actions.front().type == Action::Type::FollowPath && detail::flying_bird(persons_.find(m.id)))
            continue;
        auto from = world_.position(m.slot);
        for (auto i = m.next; i < m.route.size(); ++i) {
            const auto to = m.route[i].position;
            // Walkers stand a little off the mesh now and then: that alone is no reason.
            if (nav_mesh_.rebuilt_touches(from, to) &&
                !nav_mesh_.line_passable(
                    m.params.mover_class,
                    nav_mesh_.nearest_passable(m.params.mover_class, from, 32, *nav_scratch_).value_or(from), to,
                    *nav_scratch_)) {
                m.actions.front().started = false;
                m.route.clear();
                break;
            }
            from = to;
        }
    }
}

void Simulation::prepare_walk_batch() {
    if (!walk_batch_) {
        return;
    }
    walk_batch_->begin(world_.size());
    if (nav_mesh_.empty()) {
        return;
    }
    const auto eligible = [&](const Mover& m) {
        if (m.actions.empty() || m.actions.front().started || m.vehicle_like() || m.vehicle || m.house ||
            m.params.mover_class == MoverClass::Airplane ||
            (world_.flags(m.slot) & (kInVehicle | kInHouse)) != 0) {
            return false;
        }
        const auto type = m.actions.front().type;
        return type == Action::Type::Move || type == Action::Type::MoveWithHose;
    };
    std::size_t count = 0;
    for (const Mover& m : world_.movers()) {
        if (eligible(m) && ++count >= 2) {
            break;
        }
    }
    if (count < 2) {
        return;
    }
    walk_batch_spots_.clear();
    for (const Mover& m : world_.movers()) {
        if (!eligible(m)) {
            continue;
        }
        const Vec3 from = world_.position(m.slot);
        const Vec3 order_target = m.actions.front().target;
        const auto spot = free_stand_spot(m, order_target, walk_batch_spots_);
        const Vec3 target = spot.value_or(order_target);
        walk_batch_spots_.push_back(target);
        walk_batch_->add(m.slot, m.id, m.params.mover_class, from, order_target, target);
    }
    walk_batch_->run(nav_mesh_, *nav_scratch_);
}

void Simulation::tick() {
    struct Remember { // the tick's events are final when it returns, paused or not
        Simulation& sim;
        ~Remember() {
            sim.count_pose_events();
            sim.remember_fire_events();
        }
    } remember{*this};
    const auto t0 = Clock::now();
    stats_ = {};
    events_.clear();
    jets_.clear();
    events_.swap(early_events_);
    applying_.swap(pending_);
    pending_.clear();
    ++hook_mute_;
    for (const auto& c : applying_) {
        apply(c);
    }
    resolve_explosions();
    take_fire_events(); // and the persons' events
    --hook_mute_;
    if (hooks_.mask != 0 && tick_ % 1024 == 0) {
        hooks_.expire(tick_);
    }
    stats_.commands = static_cast<std::uint32_t>(applying_.size());
    applying_.clear();
    stats_.commands_ms = ms_since(t0);
    run_ui_inputs(); // clicks on script-made elements, paused or not
    if (game_speed_ <= 0 || menu_pause_) { // paused: commands apply, time stands still
        update_roofs();
        // Events of commands applied now are still dispatched now, not lost to the next clear.
        if (mission_running() && mission_.update_on_pause) {
            MissionCall call;
            call.kind = MissionCall::Kind::Update;
            (void)call_mission(call);
        }
        mission_events();
        dispatch_mission_calls();
        queue_sim_events();
        dispatch_events();
        dispatch_custom_actions();
        refresh_walk_mesh();
        newly_placed_vehicles_.clear();
        if (!freeplay_.casualty_placements.empty()) place_accident_casualties();
        stats_.total_ms = ms_since(t0);
        return;
    }

    const auto t1 = Clock::now();
    // Scripts' timers first: a timer of n ticks runs after n of them were simulated, and what
    // its callback changes counts from this tick on.
    auto lap = Clock::now(); // quick profile: time since the last lap goes to one phase
    const auto take = [&lap](double& into) {
        const auto now = Clock::now();
        into += std::chrono::duration<double, std::milli>(now - lap).count();
        lap = now;
    };
    run_timers();
    take(stats_.timers_ms);
    update_signals();
    // Evaluate persistent sources once before the mission reads its counters.
    // Otherwise an initially exposed group looks clean for the first state check.
    for (auto it = contamination_areas_.begin(); it != contamination_areas_.end();) {
        if (!world_.exists(it->first)) {
            it = contamination_areas_.erase(it);
        } else {
            expose_nearby(it->second);
            ++it;
        }
    }

    begin_mission_tick();
    update_jumppads();
    update_decontamination();
    update_idle_doctors();
    dispatch_mission_calls(); // deliver replacement and abort notifications before the next pre
    mission_pre_actions();
    take(stats_.mission_ms);
    update_lod();
    build_vehicle_index();
    take(stats_.lod_ms);
    apply_plans();
    replan_for_closures();
    take(stats_.step_ms);
    auto_combat();
    update_gangsters(); // gangster behaviours, crowds, active shooters: their attacks start this tick
    update_pursuits();
    take(stats_.combat_ms);
    auto& movers = world_.movers();
    check_water_jobs();
    update_aerials();
    refresh_walk_mesh();
    prepare_walk_batch();
    update_traffic_controls();
    const bool scan_fires = tick_ % scan_ticks() == 0;
    for (auto& m : movers) {
        if (!bodies_.empty() && vehicle_body_moving(m.id)) {
            continue; // vehicle_body.cpp moves it
        }
        if (scan_fires && m.actions.empty() && m.speed == 0 && !m.sustained) {
            auto_extinguish(m);
        }
        if (!m.actions.empty() || m.speed != 0 || m.sustained) {
            ++stats_.moving;
            step_mover(m);
        }
    }
    take(stats_.step_ms);
    submit_water();
    // Carried people go with their carrier. A carry inside a vehicle ends when the two are no
    // longer in the same one (one got out or was taken out).
    for (PersonState& p : persons_.all()) {
        if (!p.carried_by) {
            continue;
        }
        Mover* pm = world_.mover(p.id);
        const Mover* cm = world_.mover(p.carried_by);
        if (pm && cm && pm->vehicle != cm->vehicle) {
            if (PersonState* carrier = persons_.find(p.carried_by); carrier && carrier->carrying == p.id) {
                carrier->carrying = kNoObject;
            }
            p.carried_by = kNoObject;
            if (const std::uint32_t slot = world_.slot(p.id); slot != World::kNoSlot) {
                auto flags = world_.flags(slot) & ~kCarried;
                if (!pm->vehicle && (flags & kInVehicle)) flags &= ~(kHidden | kInVehicle);
                world_.set_flags(slot, flags);
            }
            continue;
        }
        const std::uint32_t ps = world_.slot(p.id), cs = world_.slot(p.carried_by);
        if (ps != World::kNoSlot && cs != World::kNoSlot) {
            if (pm && cm && pm->house != cm->house) {
                pm->house = cm->house;
                pm->house_entry = cm->house_entry;
                const auto flags = world_.flags(ps);
                world_.set_flags(ps, cm->house ? flags | kInHouse : flags & ~kInHouse);
            }
            world_.set_position(ps, world_.position(cs));
            world_.set_rotation(ps, world_.rotation(cs));
        }
    }
    take(stats_.carry_ms);
    update_stretchers();
    // Held people stand in front of their officer, those taken hold of stand still, those who
    // gave up count down (struggle.cpp).
    update_struggles();
    // Attached objects go with their person (the equipment location); gone people drop them.
    for (auto it = attached_.begin(); it != attached_.end();) {
        const std::uint32_t os = world_.slot(it->first), ps = world_.slot(it->second);
        if (os == World::kNoSlot || ps == World::kNoSlot) {
            it = attached_.erase(it);
            continue;
        }
        world_.set_position(os, world_.position(ps));
        ++it;
    }
    // Passengers and transported people ride along.
    for (auto& v : movers) {
        if (v.stretcher_patient) {
            if (const auto* patient = world_.mover(v.stretcher_patient))
                world_.set_position(patient->slot, world_.position(v.slot));
        }
        for (const auto* inside : {&v.passengers, &v.transports}) {
            for (ObjectId pid : *inside) {
                if (const std::uint32_t ps = world_.slot(pid); ps != World::kNoSlot) {
                    world_.set_position(ps, world_.position(v.slot));
                }
            }
        }
    }
    follow_tow();
    follow_hitches();
    update_roofs();
    dispatch_action_completions();
    // OnMissionLeft while what leaves (and who is in it) can still be asked about.
    if (mission_running()) {
        for (const ObjectId id : doomed_) {
            const Mover* m = world_.mover(id);
            if (!m || m->actions.empty() || m->actions.front().type != Action::Type::DeleteOwner) {
                MissionCall call;
                call.kind = MissionCall::Kind::MissionLeft;
                call.object = id;
                queue_mission_call(call);
                if (m) {
                    if (m->stretcher_patient) {
                        call.object = m->stretcher_patient;
                        queue_mission_call(call);
                    }
                    for (const auto* inside : {&m->passengers, &m->transports}) {
                        for (const ObjectId p : *inside) {
                            call.object = p;
                            queue_mission_call(call);
                        }
                    }
                }
            }
        }
        dispatch_mission_calls();
    }
    take(stats_.mission_ms);
    remove_doomed();
    check_water_jobs();
    finish_water();
    update_driving_lights();
    update_ladders();
    update_cranes();
    update_hoses();
    take(stats_.equipment_ms);
    // Traffic: new vehicles and persons first, then those done or stuck leave.
    if (setup_.traffic || !spawners_.empty()) {
        run_spawners();
    }
    retire_traffic();
    take(stats_.traffic_ms);
    stats_.movement_ms = ms_since(t1);
    update_weather(); // this tick's jets are known, the fire model reads the weather next
    const auto t2 = Clock::now();
    // An opening sequence can run for minutes before the player gets control.
    // Leave placed fires visible and dispatch scripted events, but hold their simulation.
    if (!(mission_.opening_cutscene && mission_.status.cutscene)) {
        fire_.update(world_, persons_, dt_, fire_events_);
    }
    resolve_explosions();
    take_fire_events();
    stats_.fire_ms = ms_since(t2);
    take(stats_.fire_ms_unused);
    persons_.update(world_, fire_, tick_, dt_, person_events_);
    update_contamination(); // injury loss precedes exposure damage, so a new casualty drains next tick
    take_person_events();
    take(stats_.persons_ms);
    {
        const auto t3 = Clock::now();
        physics_events_.clear();
        update_vehicle_bodies(); // after the driving code, which stops idle vehicles
        physics_.update(world_, terrain_, dt_, physics_events_,
                        [this](float x, float y) { return water_height(x, y); });
        take_vehicle_impacts();
        for (const auto& e : physics_events_.physics) {
            events_.push_back(e);
        }
        for (const auto& e : physics_events_.contacts) {
            events_.push_back(e);
        }
        stats_.bodies = static_cast<std::uint32_t>(physics_.body_count());
        stats_.physics_ms = ms_since(t3);
    }
    if (!scene_runs_.empty()) {
        update_scenes(); // after fire and persons: who is hurt no longer helps
    }
    take(stats_.fire_ms_unused);
    update_behaviour();
    take(stats_.behaviour_ms);
    // Only natural clock advances pay earnings. Setting the time is a jump.
    constexpr double noon = 12 * 3600;
    const double next_time = time_of_day_ + static_cast<double>(dt_) * day_speed_;
    if (setup_.freeplay && setup_.freeplay_params && !freeplay_.over && time_of_day_ < noon && next_time >= noon) {
        const auto& params = *setup_.freeplay_params;
        const auto room = static_cast<std::int64_t>(params.max_budget) - money_;
        if (params.earnings > 0 && room > 0) {
            const auto income = static_cast<std::int32_t>(std::min<std::int64_t>(params.earnings, room));
            apply(CommandMessage{kSystemPlayer, cmd::AddMoney{income}});
        }
    }
    time_of_day_ = wrap_time_of_day(next_time);
    newly_placed_vehicles_.clear();
    ++tick_;
    // Only unfinished animations need a tick. Finished poses remain in the snapshot.
    std::vector<ObjectId> closed_vehicle_doors;
    std::erase_if(moving_doors_, [&](const auto& entry) {
        const auto& [id, name] = entry.first;
        if (!world_.exists(id)) return true;
        if (time() < entry.second) return false;
        const auto state = world_.anim_states().find(id);
        if (state == world_.anim_states().end()) return true;
        const auto& doors = state->second.doors;
        if (const auto it = doors.find(name); it != doors.end()) {
            const auto& d = it->second;
            const char* event = name.empty() ? "AnimationFinished" : (d.open ? "DoorOpened" : "DoorClosed");
            world_.events().raise({event, id, d.person, d.open ? 1 : 0, 0, d.duration, name, 0});
            if (!name.empty() && !d.open && world_.kind(world_.slot(id)) == ObjectKind::Vehicle) {
                const Mover* mv = world_.mover(id);
                const bool road_vehicle = !mv || (mv->params.mover_class != MoverClass::Airplane &&
                                                  mv->params.mover_class != MoverClass::Boat &&
                                                  mv->params.mover_class != MoverClass::Ship &&
                                                  mv->params.mover_class != MoverClass::HeliLanding);
                const model::UnitPrototype* u = unit(id);
                const bool is_door = name.rfind("type:", 0) == 0 ||
                                     (u && std::any_of(u->doors.begin(), u->doors.end(), [&](const model::UnitDoor& door) {
                                         return lower_ascii(door.name) == name;
                                     }));
                if (road_vehicle && is_door && std::ranges::find(closed_vehicle_doors, id) == closed_vehicle_doors.end()) {
                    closed_vehicle_doors.push_back(id);
                }
            }
        }
        return true;
    });
    if (!setup_.compat.door_close_sound.empty()) {
        for (const ObjectId id : closed_vehicle_doors) {
            const Vec3 at = world_.position(world_.slot(id));
            apply(CommandMessage{kSystemPlayer,
                                 cmd::PlaySound{setup_.compat.door_close_sound, at, true, false, kDoorCloseVolume, id}});
        }
    }
    update_sounds(); // after everything moved
    update_area_events();
    update_script_camera(); // before the mission, which hears of a move that ended
    take(stats_.sound_ms);
    update_mission();
    update_auto_gates();
    update_freeplay();
    resolve_explosions();
    run_callouts();
    take(stats_.mission_ms);
    queue_sim_events();
    dispatch_events();
    dispatch_custom_actions();
    if (!freeplay_.casualty_placements.empty()) place_accident_casualties();
    take(stats_.events_ms);
    stats_.total_ms = ms_since(t0);
}

} // namespace oe::sim

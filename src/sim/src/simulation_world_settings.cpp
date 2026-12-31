#include "oe/sim/simulation.hpp"
#include "simulation_names.hpp"
#include "simulation_timing.hpp"
#include "command_checks.hpp"

#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>

namespace oe::sim {

using detail::equal_ci;
using detail::wrap_time_of_day;

bool Simulation::apply_world_settings(const CommandMessage& msg) {
    using Commands = CommandSet<
        cmd::SetGameSpeed, cmd::SetTimeOfDay, cmd::SetDaySpeed, cmd::SetMoverClass, cmd::SetAreaTerrain,
        cmd::SetDayCycle, cmd::SetTrafficEnabled, cmd::CloseRoad, cmd::OpenRoad, cmd::SetSignalPhase,
        cmd::SetSignalMode, cmd::SetHouseState, cmd::ShowCeiling, cmd::SetPersonBehaviour, cmd::SetCrowd,
        cmd::StopMovement, cmd::SetMoney, cmd::AddMoney, cmd::SetGroup, cmd::MoveGroup>;
    const CommandChecks checks{*this, msg};
    return Commands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, cmd::SetGameSpeed>) {
                game_speed_ = std::clamp(c.speed, 0.0f, 8.0f);
            } else if constexpr (std::is_same_v<T, cmd::SetTimeOfDay>) {
                if (checks.system_only()) {
                    time_of_day_ = wrap_time_of_day(c.seconds);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetDaySpeed>) {
                if (checks.system_only() && std::isfinite(c.speed)) {
                    day_speed_ = std::clamp(c.speed, 0.0f, 10000.0f);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMoverClass>) {
                if (checks.system_only() && checks.check(c.object) && c.mover_class < model::kMoverClassCount) {
                    const auto terrain = static_cast<MoverClass>(c.mover_class);
                    const auto kind = world_.kind(world_.slot(c.object));
                    if (kind == ObjectKind::Object && (terrain == MoverClass::Boat || terrain == MoverClass::Ship)) {
                        // Flood debris becomes movable before the script gives it a path.
                        world_.ensure_mover(c.object, default_params(kind)).params.mover_class = terrain;
                    } else if (checks.check_mover(c.object)) {
                        world_.mover(c.object)->params.mover_class = terrain;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetAreaTerrain>) {
                wait_for_routes();
                if (checks.system_only()) {
                    if (c.area < virtual_areas_.size() && virtual_areas_[c.area].made) {
                        if (virtual_areas_[c.area].removed || !set_made_area_terrain(c.area, c.terrain)) {
                            checks.reject("no such area or terrain type '" + c.terrain + "'");
                        }
                    } else if (c.area >= virtual_areas_.size() ||
                        !grid_.set_area_terrain(virtual_areas_[c.area].polygon, c.terrain)) {
                        checks.reject("no such area or terrain type '" + c.terrain + "'");
                    } else {
                        auto& area = virtual_areas_[c.area];
                        area.terrain = c.terrain;
                        refresh_water_areas();
                        if (!nav_mesh_.empty() && !nav_mesh_.set_area_terrain(area.polygon, c.terrain)) {
                            // Detour has a finite area table. Never serve stale paths on overflow.
                            nav_mesh_ = {};
                        }
                        // A flood can activate a whole harbour after its local dive sites.
                        // Preserve the sites in both routing representations.
                        if (equal_ci(c.terrain, "Deep Water") || equal_ci(c.terrain, "Shallow Water")) {
                            for (const auto& site : virtual_areas_) {
                                if (site.made || !equal_ci(site.terrain, "Diver")) continue;
                                grid_.set_area_terrain(site.polygon, site.terrain);
                                if (!nav_mesh_.empty() && !nav_mesh_.set_area_terrain(site.polygon, site.terrain)) {
                                    nav_mesh_ = {};
                                }
                            }
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetDayCycle>) {
                if (checks.system_only()) {
                    day_cycle_ = model::DayCycle{c.night_from, c.night_to};
                }
            } else if constexpr (std::is_same_v<T, cmd::SetTrafficEnabled>) {
                if (checks.system_only()) {
                    setup_.traffic = c.enabled;
                }
            } else if constexpr (std::is_same_v<T, cmd::CloseRoad>) {
                if (checks.system_only() && !close_road(c)) {
                    checks.reject("no road there, or too many closures");
                }
            } else if constexpr (std::is_same_v<T, cmd::OpenRoad>) {
                if (checks.system_only() && !open_road(c.closure)) {
                    checks.reject("no such road closure");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSignalPhase>) {
                if (checks.system_only() && !set_signal_phase(c)) {
                    checks.reject("no such signal or phase, or its lights do not run by themselves");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetSignalMode>) {
                if (checks.system_only() && !set_signal_mode(c)) {
                    checks.reject("no such signal or mode");
                }
            } else if constexpr (std::is_same_v<T, cmd::SetHouseState>) {
                if (checks.system_only() && checks.check(c.object) &&
                    world_.kind(world_.slot(c.object)) == ObjectKind::OpenHouse) {
                    set_house_door(c.object, c.door, c.open, c.locked);
                }
            } else if constexpr (std::is_same_v<T, cmd::ShowCeiling>) {
                if (checks.system_only() && checks.check(c.object) &&
                    world_.kind(world_.slot(c.object)) == ObjectKind::OpenHouse) {
                    // Squad members inside keep the roof off whatever a script releases or closes:
                    // nothing would reopen it over them.
                    const bool occupied = std::ranges::any_of(world_.movers(), [&](const Mover& m) {
                        return m.house == c.object && reveals_house(m);
                    });
                    if (c.op == cmd::CeilingOp::Show) {
                        world_.edit_house_state(c.object).ceiling_hidden = !c.show;
                        std::erase_if(closing_houses_, [&](const auto& h) { return h.first == c.object; });
                        if (!c.show) {
                            set_cutaway(c.object, true, c.operate_entrance);
                        } else if (!occupied) {
                            if (c.close_now) {
                                set_cutaway(c.object, false, c.operate_entrance);
                            } else { // closes with the next roof update
                                closing_houses_.emplace_back(c.object, c.operate_entrance);
                            }
                        }
                    } else if (c.op == cmd::CeilingOp::Close) {
                        if (!occupied) set_cutaway(c.object, false, true);
                    } else {
                        set_cutaway(c.object, occupied || world_.house_state(c.object).ceiling_hidden, true);
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetPersonBehaviour>) {
                if (checks.system_only() && checks.check(c.person) && persons_.find(c.person)) {
                    apply_behaviour(c);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetCrowd>) {
                if (checks.system_only()) {
                    apply_crowd(c);
                }
            } else if constexpr (std::is_same_v<T, cmd::StopMovement>) {
                if (checks.check_mover(c.object)) {
                    Mover* m = world_.mover(c.object);
                    if (m->sustained) {
                        end_sustained(*m, false); // Stop ends a kept action too
                    }
                    if (m->response != Response::None) {
                        world_.events().raise({"ResponseInterrupted", c.object, {}, 0, 0, 0.0f, {}, 0});
                    }
                    m->actions.clear();
                    m->route.clear();
                    m->next = 0;
                    m->speed = 0;
                    if (msg.issuer != kSystemPlayer || script_player_ != kNoPlayer) m->auto_spray_held = true;
                    if (PersonState* p = persons_.find(c.object)) {
                        p->fleeing = false; // a stopped person does not run on
                        p->resorting = false;
                    }
                }
            } else if constexpr (std::is_same_v<T, cmd::SetMoney>) {
                if (checks.system_only()) {
                    set_money(c.amount);
                }
            } else if constexpr (std::is_same_v<T, cmd::AddMoney>) {
                if (checks.system_only()) {
                    set_money(std::int64_t{money_} + c.amount);
                }
            } else if constexpr (std::is_same_v<T, cmd::SetGroup>) {
                if (c.group < 1 || c.group > kGroupCount) {
                    checks.reject("no group " + std::to_string(c.group));
                } else {
                    auto& g = groups_[player_of(msg.issuer).value][static_cast<std::size_t>(c.group - 1)];
                    std::vector<ObjectId> members;
                    for (const ObjectId id : c.objects) {
                        if (world_.exists(id) &&
                            (msg.issuer == kSystemPlayer || selectable_by(msg.issuer, id)) &&
                            std::find(members.begin(), members.end(), id) == members.end()) {
                            members.push_back(id);
                        }
                    }
                    g = std::move(members);
                }
            } else if constexpr (std::is_same_v<T, cmd::MoveGroup>) {
                cmd::MoveGroup allowed_group = c;
                std::erase_if(allowed_group.objects, [&](ObjectId id) { return !checks.check_mover(id); });
                move_group(allowed_group);
            }
            return true;
        },
        msg.command, false);
}

} // namespace oe::sim

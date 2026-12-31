// Areas, paths and spawners that a mod makes while the game runs (OEMap; docs/sim.md,
// "Things made at run time"). They join the map's lists. Other code keeps indices into those,
// so a removed one stays as a dead entry and its index is never given out again.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace oe::sim {
namespace {

using MapCommands = CommandSet<cmd::CreateArea, cmd::RemoveArea, cmd::CreatePath, cmd::AddPathPoint,
                               cmd::SetPathLoop, cmd::RemovePath, cmd::CreateSpawner, cmd::AddSpawnPrototype,
                               cmd::SetSpawnerInterval, cmd::SetSpawnerLimit, cmd::RemoveSpawner>;

// How many made things can be there at once, and how many a game can ever make.
constexpr std::size_t kMaxAreas = 256, kMaxAreasMade = 4096;
constexpr std::size_t kMaxPaths = 256, kMaxPathsMade = 4096, kMaxPathPoints = 512;
constexpr std::size_t kMaxSpawners = 64, kMaxSpawnersMade = 1024, kMaxChoices = 32;
constexpr std::int32_t kMaxSpawnLimit = 200;
constexpr float kMaxSpawnInterval = 86400;
constexpr float kMaxCoordinate = 2e6f;
constexpr float kMaxRadius = 100000;

bool good_name(const std::string& name) { return !name.empty() && name.size() <= 64; }

bool good_point(Vec3 p) {
    return std::abs(p.x) <= kMaxCoordinate && std::abs(p.y) <= kMaxCoordinate && std::abs(p.z) <= kMaxCoordinate;
}

std::string folded(std::string s) {
    for (char& c : s) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return s;
}

std::vector<Vec3> area_polygon(const cmd::CreateArea& c) {
    std::vector<Vec3> out;
    if (c.circle) {
        if (!good_point(c.a) || !(c.radius >= 1 && c.radius <= kMaxRadius)) {
            return out;
        }
        constexpr int kSides = 32;
        for (int i = 0; i < kSides; ++i) {
            const float angle = static_cast<float>(i) * (2 * std::numbers::pi_v<float> / kSides);
            out.push_back({c.a.x + c.radius * std::cos(angle), c.a.y + c.radius * std::sin(angle), c.a.z});
        }
    } else {
        if (!good_point(c.a) || !good_point(c.b)) {
            return out;
        }
        const float x0 = std::min(c.a.x, c.b.x), x1 = std::max(c.a.x, c.b.x);
        const float y0 = std::min(c.a.y, c.b.y), y1 = std::max(c.a.y, c.b.y);
        if (!(x1 - x0 >= 1 && y1 - y0 >= 1)) {
            return out;
        }
        const float z = (c.a.z + c.b.z) * 0.5f;
        out = {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}};
    }
    return out;
}

} // namespace

const Simulation::MapPath* Simulation::find_map_path(std::string_view name) const {
    for (const MapPath& path : paths_) {
        if (!path.removed && same_command_name(path.name, name)) {
            return &path;
        }
    }
    return nullptr;
}

std::optional<Simulation::SpawnerState> Simulation::spawner_state(std::string_view name) const {
    for (const Spawner& sp : spawners_) {
        if (!sp.removed && same_command_name(sp.name, name)) {
            return SpawnerState{sp.enabled, sp.interval, static_cast<std::int32_t>(sp.limit),
                                paths_[sp.path].name};
        }
    }
    return std::nullopt;
}

bool Simulation::set_made_area_terrain(std::uint32_t index, const std::string& terrain) {
    VirtualArea& area = virtual_areas_[index];
    if (terrain.empty()) {
        grid_.remove_layer(index);
        nav_mesh_.remove_layer(index);
    } else {
        if (!grid_.set_layer(index, area.polygon, terrain)) {
            return false;
        }
        if (!nav_mesh_.empty() && !nav_mesh_.set_layer(index, area.polygon, terrain)) {
            nav_mesh_ = {}; // as SetAreaTerrain: never serve stale paths
        }
    }
    area.terrain = terrain;
    refresh_water_areas();
    return true;
}

void Simulation::remove_made_path(std::uint32_t index) {
    // Whoever follows it stops; its other actions stay.
    for (Mover& m : world_.movers()) {
        for (std::size_t i = m.actions.size(); i-- > 0;) {
            if (i >= m.actions.size()) {
                continue;
            }
            const Action& a = m.actions[i];
            if (a.type != Action::Type::FollowPath || a.path != index) {
                continue;
            }
            if (i == 0) {
                m.speed = 0;
                queue_action_call(MissionCall::Kind::AbortAction, m, a);
            }
            remove_finished_action(m, i, false);
        }
        if (m.object_path == static_cast<std::int32_t>(index)) {
            m.object_path = -1;
            m.object_path_speed = 0;
        }
    }
    MapPath& path = paths_[index];
    path = {};
    path.made = path.removed = true;
}

bool Simulation::apply_runtime_map(const CommandMessage& msg) {
    return MapCommands::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (!MapCommands::contains<T>) {
                return false;
            } else {
                auto reject = [&](std::string why) {
                    rejection_ = why;
                    events_.push_back(event::CommandRejected{
                        msg.issuer, static_cast<std::uint16_t>(msg.command.index()), std::move(why)});
                };
                if (msg.issuer != kSystemPlayer) {
                    reject("only the game may do this");
                    return true;
                }
                // The first area or path of this name that a mod made and has not removed.
                [[maybe_unused]] const auto made_area = [&]() -> std::optional<std::uint32_t> {
                    for (std::uint32_t i = 0; i < virtual_areas_.size(); ++i) {
                        if (virtual_areas_[i].made && is_virtual_object_named(i, c.name)) {
                            return i;
                        }
                    }
                    return std::nullopt;
                };
                [[maybe_unused]] const auto made_path = [&]() -> std::optional<std::uint32_t> {
                    for (std::uint32_t i = 0; i < paths_.size(); ++i) {
                        if (paths_[i].made && !paths_[i].removed && same_command_name(paths_[i].name, c.name)) {
                            return i;
                        }
                    }
                    return std::nullopt;
                };
                if constexpr (std::is_same_v<T, cmd::CreateArea>) {
                    std::size_t live = 0, ever = 0;
                    for (const VirtualArea& area : virtual_areas_) {
                        ever += area.made;
                        live += area.made && !area.removed;
                    }
                    std::vector<Vec3> polygon = area_polygon(c);
                    if (!good_name(c.name) || polygon.empty()) {
                        reject("bad area");
                    } else if (has_virtual_object(c.name)) {
                        reject("there is already an area named '" + c.name + "'");
                    } else if (live >= kMaxAreas || ever >= kMaxAreasMade) {
                        reject("too many areas");
                    } else {
                        add_virtual_area(c.name, std::move(polygon), {});
                        virtual_areas_.back().made = true;
                    }
                } else if constexpr (std::is_same_v<T, cmd::RemoveArea>) {
                    if (const auto i = made_area()) {
                        wait_for_routes();
                        set_made_area_terrain(*i, {});
                        remove_virtual_area(*i);
                    } else {
                        reject("no made area named '" + c.name + "'");
                    }
                } else if constexpr (std::is_same_v<T, cmd::CreatePath>) {
                    std::size_t live = 0, ever = 0;
                    for (const MapPath& path : paths_) {
                        ever += path.made;
                        live += path.made && !path.removed;
                    }
                    if (!good_name(c.name)) {
                        reject("bad path name");
                    } else if (find_map_path(c.name)) {
                        reject("there is already a path named '" + c.name + "'");
                    } else if (live >= kMaxPaths || ever >= kMaxPathsMade) {
                        reject("too many paths");
                    } else {
                        wait_for_routes(); // the list may move
                        MapPath path;
                        path.name = c.name;
                        path.made = true;
                        paths_.push_back(std::move(path));
                    }
                } else if constexpr (std::is_same_v<T, cmd::AddPathPoint>) {
                    const auto i = made_path();
                    if (!i || !good_point(c.point) || paths_[*i].points.size() >= kMaxPathPoints) {
                        reject("cannot add a point to path '" + c.name + "'");
                    } else {
                        wait_for_routes();
                        paths_[*i].points.push_back(c.point);
                    }
                } else if constexpr (std::is_same_v<T, cmd::SetPathLoop>) {
                    if (const auto i = made_path()) {
                        paths_[*i].mode = c.loop ? 2 : 0;
                    } else {
                        reject("no made path named '" + c.name + "'");
                    }
                } else if constexpr (std::is_same_v<T, cmd::RemovePath>) {
                    const auto i = made_path();
                    if (!i) {
                        reject("no made path named '" + c.name + "'");
                    } else if (std::ranges::any_of(spawners_, [&](const Spawner& sp) {
                                   return !sp.removed && sp.path == *i;
                               })) {
                        reject("a spawner uses path '" + c.name + "'");
                    } else {
                        wait_for_routes();
                        remove_made_path(*i);
                    }
                } else if constexpr (std::is_same_v<T, cmd::CreateSpawner>) {
                    std::size_t live = 0, ever = 0;
                    for (const Spawner& sp : spawners_) {
                        ever += sp.made;
                        live += sp.made && !sp.removed;
                    }
                    const MapPath* path = find_map_path(c.path);
                    const bool taken = std::ranges::any_of(spawn_points_, [&](const SpawnPointInfo& p) {
                        return !p.removed && same_command_name(p.name, c.name);
                    });
                    if (!good_name(c.name) || !path || !(c.interval >= 1 && c.interval <= kMaxSpawnInterval) ||
                        c.limit < 0 || c.limit > kMaxSpawnLimit) {
                        reject("bad spawner");
                    } else if (taken) {
                        reject("there is already a spawn point named '" + c.name + "'");
                    } else if (live >= kMaxSpawners || ever >= kMaxSpawnersMade) {
                        reject("too many spawners");
                    } else {
                        Spawner sp;
                        sp.name = c.name;
                        sp.path = static_cast<std::uint32_t>(path - paths_.data());
                        sp.interval = c.interval;
                        sp.limit = static_cast<float>(c.limit);
                        sp.made = true;
                        spawn_points_.push_back({c.name, path->points.empty() ? Vec3{} : path->points.front()});
                        spawners_.push_back(std::move(sp));
                    }
                } else if constexpr (std::is_same_v<T, cmd::AddSpawnPrototype>) {
                    if (!(c.weight > 0 && c.weight <= 1e6f) || c.prototype.empty() || c.prototype.size() > 260) {
                        reject("bad spawn prototype");
                        return true;
                    }
                    if (!spawner_state(c.name)) {
                        reject("no spawner named '" + c.name + "'");
                        return true;
                    }
                    ensure_prototype(c.prototype);
                    const auto unit = setup_.units.find(folded(c.prototype));
                    if (unit == setup_.units.end()) {
                        reject("cannot read prototype '" + c.prototype + "'");
                        return true;
                    }
                    const model::UnitPrototype& u = unit->second;
                    const bool vehicle = !u.person && u.mover_class != MoverClass::Civilian &&
                                         u.mover_class != MoverClass::Squad && u.mover_class != MoverClass::Animal;
                    const auto wanted = [&](const Spawner& sp) {
                        return !sp.removed && same_command_name(sp.name, c.name);
                    };
                    for (const Spawner& sp : spawners_) {
                        if (wanted(sp) && (sp.choices.size() >= kMaxChoices ||
                                           (!sp.choices.empty() && sp.vehicles != vehicle))) {
                            reject("a spawner makes either people or vehicles, up to 32 prototypes");
                            return true;
                        }
                    }
                    for (Spawner& sp : spawners_) {
                        if (wanted(sp)) {
                            model::MapSpawnChoice choice;
                            choice.prototype = c.prototype;
                            choice.weight = c.weight;
                            sp.vehicles = vehicle;
                            sp.total_weight += c.weight;
                            sp.choices.push_back(std::move(choice));
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::SetSpawnerInterval> ||
                                     std::is_same_v<T, cmd::SetSpawnerLimit>) {
                    bool good = false;
                    if constexpr (std::is_same_v<T, cmd::SetSpawnerInterval>) {
                        good = c.seconds >= 1 && c.seconds <= kMaxSpawnInterval;
                    } else {
                        good = c.limit >= 0 && c.limit <= kMaxSpawnLimit;
                    }
                    if (!good || !spawner_state(c.name)) {
                        reject("cannot change spawner '" + c.name + "'");
                        return true;
                    }
                    for (Spawner& sp : spawners_) {
                        if (sp.removed || !same_command_name(sp.name, c.name)) {
                            continue;
                        }
                        if constexpr (std::is_same_v<T, cmd::SetSpawnerInterval>) {
                            sp.interval = c.seconds;
                            sp.timer = std::min(sp.timer, c.seconds);
                        } else {
                            sp.limit = static_cast<float>(c.limit);
                        }
                    }
                } else if constexpr (std::is_same_v<T, cmd::RemoveSpawner>) {
                    bool removed = false;
                    for (Spawner& sp : spawners_) {
                        if (sp.made && !sp.removed && same_command_name(sp.name, c.name)) {
                            // What it made stays and still counts down its own entry.
                            sp.removed = removed = true;
                            sp.enabled = false;
                            sp.name.clear();
                            sp.choices.clear();
                        }
                    }
                    for (SpawnPointInfo& point : spawn_points_) {
                        if (removed && !point.removed && same_command_name(point.name, c.name)) {
                            point = {};
                            point.removed = true;
                        }
                    }
                    if (!removed) {
                        reject("no made spawner named '" + c.name + "'");
                    }
                }
                return true;
            }
        },
        msg.command, false);
}

} // namespace oe::sim

// Ambient free play trains use the map's vehicles and the ordinary track mover.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <cmath>

namespace oe::sim {
namespace {
constexpr float kTrainSpeed = 30 * 50; // world units per second
constexpr std::size_t kMaxCars = 10;

Vec3 extend(Vec3 end, Vec3 neighbour, float distance) {
    const Vec3 d = end - neighbour;
    const float length = std::hypot(d.x, d.y, d.z);
    return length > 0 ? end + d * (distance / length) : end;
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
        if (train->cars.size() == kMaxCars) continue;
        train->cars.push_back(mover.id);
        const Vec3 at = world_.position(mover.slot);
        const Vec3 staging = at + (extend(points[0], points[1], 8000) - points[0]);
        execute(cmd::SetMoverClass{mover.id, static_cast<std::uint8_t>(MoverClass::TrackVehicle)});
        execute(cmd::SetPosition{mover.id, staging});
    }
}

void Simulation::update_freeplay_trains() {
    const float cycle = setup_.freeplay_params->train_cycle;
    for (auto& train : freeplay_.trains) {
        const ObjectId lead = train.cars.front();
        const auto* mover = world_.mover(lead);
        if (!mover) continue;
        if (train.run) {
            if (std::ranges::any_of(mover->actions, [&](const Action& a) { return a.serial == train.run; })) {
                continue;
            }
            train.run = 0;
            train.stopped = tick_;
        }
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
        if (!mover->actions.empty()) train.run = mover->actions.front().serial;
    }
}
} // namespace oe::sim

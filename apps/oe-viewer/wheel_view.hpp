#pragma once
// Wheels torn off in a crash (docs/presentation.md "Dents"). Follows from the dents in the snapshot
// alone and never sends anything (D-093): a loose wheel bumps into nothing.

#include "game_link.hpp"
#include "scene.hpp"

#include "oe/render/dents.hpp"
#include "oe/render/loose_wheel.hpp"

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class LooseWheels {
  public:
    // For the vehicle about to be drawn. `seconds`: game time since the last frame.
    void next_vehicle(std::uint32_t id, const MapStream::PlacedObject& vehicle, std::span<const render::Dent> dents,
                      const Mat4& world, const GameLink& link, float seconds);
    // What takes the place of the vehicle's transform for this wheel part, or null while it is on.
    const Mat4* world(const Scene::Part& part) const;
    // After the last vehicle: forgets those that are gone.
    void end_frame();
    // After a jump in a replay: wheels already lost in the state shown lie at rest, as on a join.
    void restart() {
        off_.clear();
        current_ = nullptr;
        started_ = false;
    }

  private:
    struct Off {
        Vec3 hub{};               // which wheel, in the vehicle's space
        render::LooseWheel wheel;
        bool seen = true;
    };
    std::unordered_map<std::uint32_t, Off> off_; // by vehicle: at most one each
    std::vector<Vec3> hubs_;
    const Off* current_ = nullptr;
    Mat4 world_;
    bool started_ = false; // the first frame shows wheels lost before it (a join) where they lie
};

} // namespace oe::viewer

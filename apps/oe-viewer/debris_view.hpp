#pragma once
// Debris of vehicles in the viewer (docs/presentation.md "Debris"): every event::VehicleDebris,
// thrown by a script (OEDamage::ThrowDebris), makes one render::CrashDebris. Looks only: it reads
// the snapshot and never sends anything (D-093). The sparks, dust and glass are CombatView's.

#include "game_link.hpp"
#include "scene.hpp"

#include "oe/render/crash_debris.hpp"
#include "oe/sim/snapshot.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace oe::viewer {

class DebrisView {
  public:
    // Once per frame after the movers were placed. `shown`: the snapshot on screen (at a blow, the
    // later one of the two only once it is nearer); `seconds`: game time since the last frame.
    void update(const sim::Snapshot& previous, const sim::Snapshot& latest, const sim::Snapshot& shown,
                const GameLink& link, const MapStream& stream, Scene& scene, drivers::Renderer& renderer,
                float seconds);
    // After a jump in a replay: the heaps are gone, and the next update() throws none of the debris
    // from before it.
    void restart(Scene& scene);

  private:
    struct Heap {
        std::unique_ptr<render::CrashDebris> debris;
        std::uint32_t mesh = 0;
        render::InstanceSet::Id instance = 0;
    };
    static constexpr std::size_t kMaxHeaps = 16; // the oldest makes room
    void spill(const sim::event::VehicleDebris& e, std::uint64_t seq, const sim::Snapshot& previous,
               const sim::Snapshot& latest, const GameLink& link, const MapStream& stream, Scene& scene,
               drivers::Renderer& renderer);

    std::vector<Heap> heaps_;
    std::size_t next_ = 0, used_ = 0; // heaps_ past used_ are hidden, for reuse
    std::uint64_t last_seq_ = 0;
    bool seen_ = false;
};

} // namespace oe::viewer

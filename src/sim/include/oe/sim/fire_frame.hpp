#pragma once
// Fire for graphics and sound: turns a Snapshot's fire state into the device-free
// model::FireFrame that render::FireEffects and audio::FireSounds read (docs/fire.md,
// "Logic -> graphics and sound"; docs/presentation.md, "Fire"). No GPU and no state: the
// viewer calls it once per frame with the latest snapshot.

#include "oe/model/fire.hpp"
#include "oe/sim/simulation.hpp"

#include <functional>

namespace oe::sim {

// How a burning thing looks: the particle type for the fire's category.
model::FireType fire_type(FireCategory category);
// The agent a jet shows as, and how wide it sprays (0 a straight jet .. 1 a fog).
model::AgentKind agent_kind(Agent agent);
float agent_spray(Agent agent);

// Where an event that only names an object happened, and how big the object is.
struct EventPlace {
    Vec3 position;
    float radius = 300;
};
using PlaceOf = std::function<std::optional<EventPlace>(ObjectId)>;

// Fills `out` (cleared first) from the snapshot: emitters from `fire_emitters`, streams from
// `agent_jets`, and the fire events of `recent_fire_events` numbered above `seen` (explosion,
// collapse, flashover, flare-up, a thrown molotov). Events only name the object; `place_of` finds
// where it is (none: the event is dropped). Returns the number of the newest event the snapshot
// holds (or `seen`): pass it as `seen` next time so that each event is drawn once, however often
// frames and ticks come. Pass UINT64_MAX to leave events out.
std::uint64_t write_fire_frame(const Snapshot& snapshot, const PlaceOf& place_of, std::uint64_t seen,
                               model::FireFrame& out);

} // namespace oe::sim

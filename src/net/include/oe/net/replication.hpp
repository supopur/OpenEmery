#pragma once
// The game's state on the wire (docs/multiplayer.md "Replication"): each tick a client
// gets what changed since the state it has. A join is a change from nothing, so there is
// one code path. The payload of a State message has two parts: what every player sees
// the same (encoded once for all of them) and what is the player's own.

#include "oe/core/result.hpp"
#include "oe/sim/interface_state.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/world.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oe::net {

// An object of the world as a view needs it. What moves has its place in the snapshot
// (Snapshot::objects); everything else here.
struct WorldObject {
    sim::ObjectId id;
    sim::ObjectKind kind = sim::ObjectKind::Object;
    bool moves = false;
    sim::PlayerId owner = sim::kNoPlayer;
    std::uint32_t flags = 0; // not moving: ObjectFlag
    Vec3 position;           // not moving
    Mat3 rotation;           // not moving
    std::string name;
    std::string prototype;
    std::string model; // a model a script set; "" for the prototype's
    bool operator==(const WorldObject&) const = default;
};
// Sorted by id; never changed once shared.
using ObjectList = std::vector<WorldObject>;

// The server keeps two sorted tables for one world, replaying missed changes on
// the older table. A reader holding onto a snapshot keeps its list immutable.
class ObjectTable {
  public:
    std::shared_ptr<const ObjectList> update(const sim::World& world);

  private:
    struct Buffer {
        std::shared_ptr<ObjectList> list;
        std::uint64_t revision = 0;
    };
    Buffer current_, spare_;
    std::vector<sim::ObjectId> changes_;
};

// What every player sees: the snapshot without its player parts, and the objects.
struct SharedState {
    sim::Snapshot snapshot;
    std::shared_ptr<const ObjectList> objects = std::make_shared<const ObjectList>();
};

// The changes from `base` (null: from nothing) to `next`.
void write_shared(const SharedState* base, const SharedState& next, Bytes& out);
// Player parts: the groups, selection, messages, camera and watched object of the
// snapshot (Simulation::write_player), and the navigator panel.
void write_player(const sim::Snapshot* base, const sim::NavigatorState* base_navigator,
                  const sim::Snapshot& next, const sim::NavigatorState& navigator, Bytes& out);

// Applies a payload (write_shared, then write_player) to the client's state. `state`
// and navigator hold the base. If supplied, base replaces state.snapshot as the delta
// source so the decoder can merge directly into pooled storage. A full update ignores both.
// `changed` gets the ids of the objects that are new, different or gone.
Result<void> read_state(ByteView payload, bool full, SharedState& state, sim::NavigatorState& navigator,
                        std::vector<sim::ObjectId>* changed = nullptr, const sim::Snapshot* base = nullptr);

} // namespace oe::net

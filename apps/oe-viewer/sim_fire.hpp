#pragma once
// The simulation's fire in the viewer (--sim): what burns, the water on it, explosions, and how far
// objects have burnt. The sim computes it (docs/fire.md); this reads the latest snapshot and
//   - builds the model::FireFrame that FireDemo's particle effects and FireSounds draw and play
//     (sim::write_fire_frame; the same path as --fire-demo, D-071),
//   - chars the instances of burning objects (InstanceSet::set_burn) by their burn amount.
// The sim's fire is a thermal model: a burning house is four fires, each 600 units wide, at ground
// level. Drawn as they are they would be giant flames hanging in the air. So each fire is drawn as
// a few small flames whose bases lie on the burning object's own surface (sampled from its
// triangles, never the ground), growing in number with the fire, with its strength smoothed so
// that nothing pulses.
// It owns no game state.

#include "scene.hpp"

#include "oe/model/fire.hpp"
#include "oe/sim/fire_frame.hpp"
#include "oe/sim/runner.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class SimFire {
  public:
    // Reads what can burn from the simulation (call before the stream places objects). Returns the
    // map ids of the placed objects that can burn: the stream keeps their instances for char.
    std::vector<std::uint32_t> init(const sim::World& world, const sim::FireSystem& fire);

    // --fire-demo <n>: sets the n burnable objects nearest to `centre` on fire (a house or a tree
    // each), through the simulation like any other fire.
    void ignite_near(sim::SimRunner& runner, Vec3 centre, std::uint32_t n);

    // Once per frame: the frame for the effects and the char of burning objects;
    // each event of the fire is given once.
    void update(const sim::Snapshot& latest, const MapStream& stream, Scene& scene);
    const model::FireFrame& frame() const { return frame_; }
    // Counts for the window title: burning places, jets, objects charred.
    std::string status() const;

  private:
    struct Body {
        Vec3 position;
        float radius = 140;
        bool house = false; // a building: worth lighting for --fire-demo
    };
    // Where and how big the object is, from its instances or else the world.
    std::optional<sim::EventPlace> place_of(sim::ObjectId id, const MapStream& stream, const Scene& scene);
    const MapStream::PlacedObject* placed(sim::ObjectId id, const MapStream& stream);

    // Points spread over an object's surface, in the object's own frame (before its placement), that
    // face up or sideways and lie above its lower part: where its flames may start.
    struct Surface {
        std::vector<Vec3> points;
        bool ready = false;
    };
    const Surface* surface_of(const MapStream::PlacedObject& object);
    // Replaces `frame_.emitters` (one per snapshot emitter) by the flames on the object surfaces.
    void anchor(const sim::Snapshot& latest, const MapStream& stream, float dt);

    std::unordered_map<std::uint32_t, Surface> surfaces_; // by object id
    std::unordered_map<std::uint32_t, float> smooth_;     // fire id -> smoothed intensity
    double last_time_ = -1;
    std::vector<model::FireEmitter> anchored_;            // scratch
    std::vector<std::pair<std::uint32_t, std::uint32_t>> chosen_; // scratch: (hash, sample)
    std::unordered_map<std::uint32_t, Body> bodies_; // objects that can burn and do not move
    std::unordered_map<std::uint32_t, std::size_t> placed_index_; // object id -> index in stream.placed_objects()
    std::size_t indexed_upto_ = 0;
    std::unordered_map<std::uint32_t, float> heat_; // scratch: strongest fire of each object this frame
    std::uint64_t last_event_ = 0; // the newest event drawn (Snapshot::recent_fire_events)
    bool seen_events_ = false;
    model::FireFrame frame_;
    std::uint32_t fires_ = 0, jets_ = 0, charred_ = 0;
};

} // namespace oe::viewer

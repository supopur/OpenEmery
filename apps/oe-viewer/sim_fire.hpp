#pragma once
// The simulation's fire in the viewer (--sim): what burns, the water on it, explosions, and how far
// objects have burnt. The sim computes it (docs/fire.md); this reads the latest snapshot and
//   - builds the model::FireFrame that FireDemo's particle effects and FireSounds draw and play
//     (sim::write_fire_frame; the same path as --fire-demo, D-071),
//   - chars the instances of burning objects (InstanceSet::set_burn) by their burn amount.
// The sim's fire is a thermal model: a burning house is a few fires (its prototype's fire points,
// one per room), each 600 units wide, inside the building. Drawn as they are they would be giant
// flames hanging in the air. So the viewer draws what such a room fire looks like from outside
// (docs/presentation.md "Fire", docs/fire-visual-plan.md):
//   - the openings of the building (windows found in its textures, assets/openings.hpp) near a
//     burning room glow from the fire inside, pour smoke, and once the room is well alight send
//     flames out that bend up the facade; the room's fire spreads to openings farther away as it
//     grows, and soot stains the facade above every opening that flamed;
//   - late, flames break through the roof above the room;
//   - a burning vehicle burns from its cabin (a tall flame mass, flames out of its windows), with a
//     burning pool and tyres under it, and its paint burns off around the fire;
//   - anything else (trees, persons, buildings without openings found) shows small flames on its
//     own surface around the fire point, spreading from there.
// The sim's strength is smoothed so that nothing pulses.
// It owns no game state.

#include "fire_openings.hpp"
#include "game_link.hpp"
#include "scene.hpp"

#include "oe/model/fire.hpp"
#include "oe/sim/fire_frame.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace oe::viewer {

class SimFire {
  public:
    bool original = false;
    std::vector<model::MapFireObject> map_fires;

    // Takes what can burn from the server's welcome (call before the stream places objects). Returns
    // the map ids of the placed objects that can burn: the stream keeps their instances for char.
    std::vector<std::uint32_t> init(const std::vector<net::Burnable>& burnables);

    // --fire-demo <n>: sets the n burnable objects nearest to `centre` on fire (a house or a tree
    // each), through the simulation like any other fire.
    void ignite_near(GameLink& game, Vec3 centre, std::uint32_t n);

    // Pose the vehicle attachment before drawing its stream in update().
    Mat4 pose_monitor(const sim::Snapshot& latest, sim::ObjectId id, const Mat4& world,
                      const Mat4& mount, const render::RenderMesh& mesh, float dt);

    // The time the effects run on, in seconds (SimView::set_presentation_time): while it stands
    // still nothing moves. Never called: the steady clock.
    void set_time(double seconds) { time_ = seconds; }
    // The next update() draws none of the events that came before it (as the first one does).
    void skip_events() { seen_events_ = false; }
    // After a jump in a replay: everything remembered is forgotten; the next apply_damage() and
    // update() build it from the state shown.
    void restart();

    // Once per frame: the frame for the effects and the char of burning objects;
    // each event of the fire is given once.
    // `hands`: where hose holders' nozzles are, by person id; their jets start there.
    void apply_damage(const sim::Snapshot& latest, MapStream& stream, Scene& scene);
    void update(const sim::Snapshot& latest, MapStream& stream, Scene& scene,
                const std::unordered_map<std::uint32_t, Vec3>& hands);
    // After update(): the effects scripts placed (OEEffect), put into the frame where their objects are
    // drawn, between `previous` and `latest` by `alpha`.
    void add_placed(const sim::Snapshot& previous, const sim::Snapshot& latest, float alpha, const GameLink& link);
    // The same for particle objects (clouds, fountains; docs/sim.md "Particle objects").
    void add_particles(const sim::Snapshot& previous, const sim::Snapshot& latest, float alpha, const GameLink& link,
                       const MapStream& stream);
    const model::FireFrame& frame() const { return frame_; }
    // The map ids of the objects fire has touched (they show char). Their windows follow the fire
    // (the glow of FireVent), not the night schedule (render/night_windows.hpp).
    const std::unordered_set<std::uint32_t>& burnt_objects() const { return gated_; }
    // Counts for the window title: burning places, jets, objects charred.
    std::string status() const;

  private:
    struct Monitor {
        float yaw = 0;
        Vec3 tip{}, nozzle{};
        bool seen = false;
    };
    std::unordered_map<std::uint32_t, Monitor> monitors_;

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
        Vec3 lo{0, 0, 0}, hi{0, 0, 0}; // bounds of the object's vertices, in its own frame
        bool ready = false;
    };
    const Surface* surface_of(const MapStream::PlacedObject& object);
    // Replaces `frame_.emitters` (one per snapshot emitter) by the flames on the object surfaces and
    // grows the char patches.
    void anchor(const sim::Snapshot& latest, const MapStream& stream, float dt, float sim_dt, Scene& scene);
    // Where one fire's flames are, in its object's frame (chosen when the fire is first seen).
    struct Placement {
        bool ready = false;
        std::vector<Vec3> points; // nearest to the fire point first
        float radius = 40;
    };
    // The char around one fire: where it burnt and how much (kept when the fire is out).
    struct Char {
        Vec3 position;
        float radius = 0, amount = 0, heat = 0;
    };
    // The openings of one object, how hot the room behind each is now and how black the facade
    // above it is (kept when the fire is out).
    struct Openings {
        bool ready = false;
        std::vector<Opening> list;
        std::vector<float> heat, soot;
        Vec3 lo{0, 0, 0}, hi{0, 0, 0}; // bounds of the object, in its own frame
        Mat4 world;                    // where it is this frame
        float smoke = 0.7f;
        model::FireType type = model::FireType::Solid;
        bool seen = false; // touched by a fire this frame
    };
    Openings& openings_of(const MapStream::PlacedObject& object);
    void add_vents(Scene& scene, float sim_dt);
    void add_vehicle(const model::FireEmitter& base, const Openings& op, float share);
    void add_roof(const model::FireEmitter& base, const MapStream::PlacedObject& object, const Mat4& world, Vec3 at,
                  float share);

    std::unordered_map<std::uint32_t, Surface> surfaces_; // by object id
    std::unordered_map<std::uint32_t, float> smooth_;     // fire id -> smoothed intensity
    std::unordered_map<std::uint32_t, Placement> placements_; // by fire id
    std::unordered_map<std::uint32_t, Char> chars_;           // by fire id
    std::unordered_map<std::uint32_t, Openings> openings_;    // by object id
    OpeningFinder finder_;
    std::vector<render::FireVent> vents_;                     // scratch
    std::unordered_map<std::uint32_t, bool> damaged_; // present in this frame’s snapshot
    std::unordered_set<std::uint32_t> gated_;                 // objects whose instances show char
    std::unordered_map<std::uint32_t, bool> hot_;             // burning objects: still burning this frame
    double last_time_ = -1, last_sim_time_ = -1;
    std::vector<model::FireEmitter> anchored_;            // scratch
    std::unordered_map<std::uint32_t, Body> bodies_; // objects that can burn and do not move
    std::uint64_t last_event_ = 0; // the newest event drawn (Snapshot::recent_fire_events)
    bool seen_events_ = false;
    bool uncharr_ = false; // restart(): the instances charred by flames are cleared first
    bool settle_ = false;  // restart(): char and soot are as of a fire that has burnt a while
    std::optional<double> time_; // set_time()
    model::FireFrame frame_;
    std::uint32_t fires_ = 0, jets_ = 0, charred_ = 0;
};

} // namespace oe::viewer

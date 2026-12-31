#pragma once
// Fire in the viewer (--fire, --fire-demo): drives the fire effects and sounds by
// hand on any map, until the simulation's fire (docs/fire.md) feeds them. A few
// lines of stand-in logic: a burning object's fire grows, chars it, burns out; an
// agent put on it puts it out; water on a fuel fire flares up and on an electrical
// fire arcs. Not the game's fire model.
//
// Keys: X sets the object under the cursor burning (again: puts it out), M changes
// the type of the next fire, C sets off an explosion at the cursor, U turns a hose
// onto the fire under the cursor; again: water spray, foam, powder, CO2, off.

#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/fire.hpp"
#include "oe/render/fire.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace oe::viewer {

struct FireTestConfig {
    bool enabled = false;
    bool all_types = false;
    bool has_fire = false;
    model::FireType type = model::FireType::Solid;
    std::optional<model::AgentKind> agent;
    bool agent_spray = false;
    std::optional<model::FireEventKind> event;
};

class FireDemo {
  public:
    // `quality`: --fire; `demo_fires`: fires lit across the map when it has loaded.
    void load_effects(AssetLoader& loader, drivers::Renderer& renderer, bool own_fires = false);
    void configure(render::FireQuality quality, std::uint32_t demo_fires, FireTestConfig test = {});
    bool enabled() const { return quality_ != render::FireQuality::Off; }
    render::FireQuality quality() const { return quality_; }
    void set_quality(render::FireQuality quality) {
        quality_ = quality;
        effects_.settings().quality = quality;
    }
    // The user's fire settings (render::GraphicsSettings::fire): quality and the particle and light
    // budgets. The wind and the rest of FireSettings stay as they are.
    void apply_settings(const render::FireSettings& settings) {
        quality_ = settings.quality;
        render::FireSettings& own = effects_.settings();
        own.quality = settings.quality;
        own.budget_high = settings.budget_high;
        own.budget_low = settings.budget_low;
        own.lights_high = settings.lights_high;
        own.lights_low = settings.lights_low;
    }
    std::uint32_t demo_fires() const { return demo_fires_; }
    void retrigger_demo(Scene& scene, std::uint32_t count) {
        demo_fires_ = count;
        demo_started_ = false;
        start_demo(scene);
    }
    model::FireType next_type() const { return next_type_; }
    void set_next_type(model::FireType type) { next_type_ = type; }

    // For the debug HUD (--fire-test and the U key, without a cursor): puts out and uncharrs
    // every demo fire; starts a --fire-test scene at the camera target; turns a hose of `agent`
    // on every fire, or all hoses off.
    void clear(Scene& scene);
    void start_test(Scene& scene, const FireTestConfig& test);
    void hose_all(const Scene& scene, std::optional<model::AgentKind> agent, bool spray);
    std::size_t fire_count() const { return burning_.size(); }

    // After a jump in a replay (--sim): the effects of the fire shown before are forgotten; call
    // before the next update_from_frame().
    void restart();
    // Lights the demo fires (call once after the map has loaded).
    void start_demo(Scene& scene);
    // Keys and the mouse.
    void control(const drivers::InputFrame& input, Scene& scene, std::uint32_t width, std::uint32_t height);
    // Advances the stand-in fire logic, writes burn amounts into the scene's
    // instances and builds this frame's particles and lights.
    void update(Scene& scene, float aspect, std::uint32_t height, double time, float dt);
    // --sim: the same effects and sounds, fed by the simulation's fire (sim::write_fire_frame)
    // instead of the stand-in logic above. `frame` holds this frame's emitters, streams and events.
    void update_from_frame(Scene& scene, const model::FireFrame& frame, float aspect, std::uint32_t height,
                           double time, float dt);
    // Adds particles and fire lights to the frame.
    void apply(render::FrameParams& frame) const;

    const model::FireFrame& fire_frame() const { return frame_; }
    const render::FireEffects& effects() const { return effects_; }
    render::FireEffects& effects() { return effects_; }
    std::string status() const;

    // Lights a fire of `type` on the instance `id` (and the parts inside its sphere).
    void ignite(Scene& scene, render::InstanceSet::Id id, model::FireType type);
    void explode(Vec3 position, float radius, model::FireType type);

  private:
    struct Burning {
        std::vector<render::InstanceSet::Id> parts;
        Vec4 sphere; // the object's bounds
        model::FireType type = model::FireType::Solid;
        std::vector<model::FireEmitter> emitters; // offsets from the sphere's centre, ground height
        float growth = 0;                         // 0 .. 1: how far the fire has developed
        float burn = 0;                           // 0 .. 1: char
        float water = 0;                          // agent on it, 0 .. 1
        bool out = false;                         // put out or burned out
        bool collapsed = false;
    };

    void update_effects(Scene& scene, float aspect, std::uint32_t height, double time, float dt);
    Burning* fire_under(const Scene& scene, Vec3 origin, Vec3 dir);
    float ground(const Scene& scene, float x, float y, float fallback) const;

    render::FireQuality quality_ = render::FireQuality::Off;
    std::uint32_t demo_fires_ = 0;
    FireTestConfig test_;
    bool demo_started_ = false;
    bool test_event_fired_ = false;
    double next_test_event_ = 49.4;
    model::FireType next_type_ = model::FireType::Solid;
    std::vector<Burning> burning_;
    std::vector<model::AgentStream> hoses_; // target: the hose's fire, by index into burning_
    std::vector<std::size_t> hose_fire_;
    model::FireFrame frame_;
    std::vector<model::FireEvent> pending_events_;
    render::FireEffects effects_;
    std::uint32_t next_id_ = 1;
    double last_time_ = 0;
    double next_demo_explosion_ = 8;
    double next_reaction_ = 0;
    float knockdown_seconds_ = 12; // agent on a fire puts it out in this time
    std::uint32_t rng_ = 0x2545F491u;
};

} // namespace oe::viewer

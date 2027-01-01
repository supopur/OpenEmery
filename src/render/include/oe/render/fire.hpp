#pragma once
// Fire, smoke and explosions for the renderer, without a GPU (D-070,
// docs/presentation.md "Fire").
//
// FireEffects turns a model::FireFrame (fires, extinguishing streams, events) and
// the camera into a ParticleFrame: a short list of particle emitters that the GPU
// expands into particles by itself, plus fire lights for the frame's light list.
//
// The particles are stateless: a particle's position, size and colour are
// functions of its emitter, its index and the time, evaluated in the vertex
// shader. Nothing is simulated or stored per particle, nothing is read back, and a
// frame uploads only the emitters (176 bytes each). A continuous emitter of N
// particles with lifetime L gives birth every L / N seconds; particle n's random
// numbers come from a hash of (emitter seed, n), so the same particle looks the
// same in every frame. Bursts (explosions) give birth to all their particles
// within a short time after the event.
//
// Level of detail: an emitter's particle count is a power of two, halved for each
// step of distance. Particles are named in units of the finest count, so the
// coarser level keeps exactly every second particle of the finer one and nothing
// jumps when the level changes. A fixed particle budget per quality is never
// exceeded: when the visible emitters ask for more, the farthest are coarsened first.
//
// Order: emitters are sorted from far to near, and each emitter draws its youngest
// particles first, so smoke (alpha blended) and flames (added) can share one draw
// with premultiplied blending.

#include "oe/core/math.hpp"
#include "oe/model/fire.hpp"
#include "oe/model/image.hpp"
#include "oe/model/particle.hpp"

#include <memory>
#include <unordered_map>
#include "oe/render/culling.hpp"
#include "oe/render/frame.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

// oe-viewer --fire: Off draws no fire effects; Low: fewer particles, four fire
// lights, no heat haze; High: everything.
enum class FireQuality : std::uint8_t { Off, Low, High };
const char* to_string(FireQuality quality);

// How one fire type looks. Linear colours; flame colours are emitted light
// (HDR, before exposure), smoke colours are the smoke's albedo. Values are
// placeholders chosen by eye until docs/fire-research.md has approved ones.
struct FireLook {
    Vec3 flame_core{1.0f, 0.68f, 0.14f};  // the hot base of the flames
    Vec3 flame_tip{0.82f, 0.09f, 0.01f};  // the cooler tips
    float flame_brightness = 2.6f;        // emission scale of the flames
    float flame_absorption = 0.18f;       // optical opacity in the flame core (prevents blowout)
    float flame_height = 2.1f;            // flame height in fire radii
    float flame_density = 1;              // flame particles relative to other types
    float flame_spread = 0.8f;            // horizontal spawn radius in fire radii
    float flame_speed = 1.0f;             // upward speed relative to other types
    Vec3 flame_base{0, 0, 0};             // gas / electrical: base tint added near the bottom
    Vec3 smoke_color{0.20f, 0.18f, 0.16f};
    float smoke_opacity = 0.58f;
    float smoke_rise = 1;                 // rise speed relative to other types
    float smoke_size = 1;                 // puff size relative to other types
    float smoke_start = 0.45f;            // height in flame_h where smoke begins
    float embers = 1.2f;                  // glowing embers carried up, relative
    float sparks = 0;                     // fast sparks that fall back (electrical, metal)
    Vec3 spark_color{1.0f, 0.9f, 0.7f};
    Vec3 light_color{1.0f, 0.45f, 0.12f};
    float light_power = 1;
    float flicker = 0.35f;                // 0 steady .. 1 strong
    float flicker_speed = 1;              // relative
    float haze = 0.55f;                   // heat haze strength
};

// The built-in look of a fire type (a table in fire.cpp).
const FireLook& default_fire_look(model::FireType type);

// How an extinguishing agent looks: the jet or spray from the nozzle, the cloud
// where it lands (larger over fire: steam for water), and for foam a blanket that
// settles on the surfaces and stays. Colours are albedo, lit by the sun and sky.
struct AgentLook {
    Vec3 color{0.7f, 0.78f, 0.85f}; // the jet
    float opacity = 0.35f;
    float speed = 1400;             // exit speed (world units per second)
    float gravity = 1;              // share of gravity acting on the jet
    float size0 = 8, size1 = 40;    // particle diameters at the nozzle and on landing
    float scatter = 25;             // random speed added to each particle
    float stretch = 0.03f;          // streaks along the motion (0: round puffs)
    std::uint32_t particles = 128;  // at full flow, a power of two
    float spray_scatter = 6;        // a full spray (AgentStream::spray = 1): scatter times this,
    float spray_size = 1.5f;        //   size times this, no streaks
    Vec3 cloud_color{0.85f, 0.86f, 0.88f}; // where it lands
    float cloud_opacity = 0.25f;
    float cloud_size = 140;
    float cloud_rise = 30;
    float cloud_lifetime = 2.5f;
    float fire_cloud_opacity = 0.45f; // where it lands on fire (water: steam)
    float fire_cloud_size = 260;
    float fire_cloud_rise = 160;
    float fire_cloud_lifetime = 3.5f;
    float blanket = 0;              // foam: 1 lays a blanket where it lands (0: none)
    Vec3 blanket_color{0.92f, 0.92f, 0.88f};
    float blanket_seconds = 5;      // seconds of full flow to cover a spot completely
    float blanket_life = 240;       // seconds a full blanket takes to decay
};

// The built-in look of an agent (a table in fire.cpp).
const AgentLook& default_agent_look(model::AgentKind kind);

// What the vertex shader draws a particle as (ParticleEmitterGpu::misc.x).
enum class ParticleKind : std::uint8_t {
    Flame,  // added light, rises and shrinks
    Smoke,  // blended, lit by the sun and the fires, grows
    Ember,  // small added light, drifts up with turbulence
    Spark,  // stretched along its velocity, added light, falls
    Glow,   // one large soft added light around a fire, flickering
    Haze,   // writes a screen-space offset (heat haze), nothing visible
    Scorch, // a mark on what is under it, projected from the scene's depth: soot
            // (black) or foam (its colour, lit)
    Spray,  // water, foam or powder: stretched, blended, falls
    Debris, // dark chunks, blended, fall
    Mark,   // a mark projected along a normal (render/combat.hpp): blood pools and drops, bullet
            // holes, cracked glass; its texture layer, rotation and depth come with the emitter
    Authored, // sampled colour and motion curves from the mounted game
};

// Layers of the particle texture array (build_particle_textures). The last four are marks of
// combat (render/combat.hpp): a puddle of blood, a few drops, a bullet hole, cracked glass.
enum class ParticleTexture : std::uint8_t {
    FlameA, FlameB, SmokeA, SmokeB, Dot, Haze, Scorch, Streak, Pool, Drops, Hole, Crack
};
inline constexpr std::uint32_t kParticleTextureLayers = 12;

// One emitter as the GPU reads it (std430, eleven vec4). See particles.vert.
struct ParticleEmitterGpu {
    float origin[4];   // xyz: base position; w: spawn radius (horizontal)
    float velocity[4]; // xyz: mean start velocity; w: random speed added in any direction
    float accel[4];    // xyz: acceleration (buoyancy, gravity, wind * drag); w: drag (1/s)
    float shape[4];    // x: start size; y: end size; z: lifetime (s); w: particle count
    float color0[4];   // rgb at birth; a: opacity at birth (0 for added light)
    float color1[4];   // rgb at death; a: opacity at death
    float misc[4];     // x: kind; y: seed (bits); z: first block; w: flags (bits, kFlag*)
    float timing[4];   // x: newest birth index (bits); y: continuous: phase 0..1 of the
                       // next birth, burst: age of particle 0; z: seconds between births;
                       // w: share of particles alive (intensity)
    float light[4];    // rgb: light of the emitter's fire on its particles; w: turbulence
    float extra[4];    // x: vertical spawn extent; y: spin (rad/s); z: stretch; w: LOD shift
    float wall[4];     // xyz: out of the wall the particles leave and then hug (unit, horizontal; zero:
                       // none): they spawn along a line of half width w across it, never pass behind
                       // the wall's plane, and flames lean along their motion
};
static_assert(sizeof(ParticleEmitterGpu) == 176);

inline constexpr std::uint32_t kParticleBlock = 16; // particles per entry of ParticleFrame::blocks
inline constexpr std::uint32_t kFlagBurst = 1;      // all particles born at once (misc.w)
inline constexpr std::uint32_t kFlagTexB = 2;       // second texture variant for half the particles

// A read-only table shared by every instance of a layer. The integral of speed over
// normalized age lets the GPU position a particle without stepping its history.
struct ParticleProfile {
    Vec4 color[16];
    Vec4 motion[16]; // diameter, integral of speed, size variation, spin
    Vec4 variation;  // initial and final spin variation, speed variation, random initial angle
};
static_assert(sizeof(ParticleProfile) == 33 * 16);

struct ParticleLibrary {
    struct Layer {
        model::ParticleLayer spec;
        std::uint32_t profile = 0, tile = 0;
        Aabb travel; // displacement from the rotated layer centre, in world axes
        float radius = 0; // billboard corners at the coarsest detail
    };
    std::unordered_map<std::string, std::vector<Layer>> effects;
    // Fires, jets and explosions use these effects too (the original's fire). Otherwise only what
    // names an effect does: particle objects, scans, rotor dust.
    bool fires = true;
    std::vector<ParticleProfile> profiles;
    std::uint32_t atlas = 0xffffffff;
    void add(const std::string& name, model::ParticleLayer layer, std::uint32_t tile);
};

// What the renderer draws in one frame.
struct ParticleFrame {
    std::shared_ptr<const ParticleLibrary> library;
    std::vector<ParticleEmitterGpu> emitters; // far to near
    std::vector<std::uint32_t> blocks;        // per block of kParticleBlock particles: its emitter
    std::uint32_t particles = 0;              // blocks.size() * kParticleBlock
    bool haze = false;                        // haze particles present (and quality allows)
    Vec3 sun_direction{-0.4f, -0.3f, -0.85f}; // direction the sunlight travels (unit)
    Vec3 sun_color{1.35f, 1.3f, 1.2f};
    Vec3 ambient{0.26f, 0.29f, 0.34f};
    float time = 0; // seconds, for flicker and turbulence (wraps)

    void clear() {
        library.reset();
        emitters.clear();
        blocks.clear();
        particles = 0;
        haze = false;
    }
};

// The camera as FireEffects needs it.
struct FireView {
    Vec3 eye;
    Vec3 focus; // the point looked at: lights near it are preferred
    Frustum frustum;
    float pixels_per_unit_at_1 = 800; // viewport height / (2 tan(fov / 2)): projected size scale
};

struct FireSettings {
    FireQuality quality = FireQuality::High;
    std::uint32_t budget_high = 24576; // particles per frame
    std::uint32_t budget_low = 8192;
    std::uint32_t lights_high = 8; // fire lights in the light list
    std::uint32_t lights_low = 4;
    Vec3 wind{60, 25, 0};          // world units per second
    float light_merge_distance = 600; // fires closer than this share a light
    std::uint32_t max_scorches = 256;
    std::uint32_t max_blankets = 128; // foam patches
    float blanket_cell = 200;         // foam landing within this grid cell builds one patch
};

struct FireStats {
    std::uint32_t fires = 0, fires_visible = 0;
    std::uint32_t emitters = 0;
    std::uint32_t particles = 0;     // drawn this frame (including unused slots of blocks)
    std::uint32_t wanted = 0;        // particles the visible emitters asked for at full detail
    std::uint32_t lights = 0;
    std::uint32_t bursts = 0;        // events still playing
    bool budget_limited = false;
};

// A fire light chosen for this frame.
struct FireLight {
    Vec3 position;
    Vec3 color; // linear, times intensity (for the light list)
    float range = 1000;
    float score = 0;
    bool placed = false; // a script's light (model::PlacedEffect): never merged, its colour is exact
};

class FireEffects {
  public:
    explicit FireEffects(FireSettings settings = {});
    void set_library(std::shared_ptr<const ParticleLibrary> library) {
        library_ = std::move(library);
        starts_.clear();
    }

    // The look of each type; replace entries to try other values.
    std::array<FireLook, model::kFireTypeCount>& looks() { return looks_; }
    std::array<AgentLook, model::kAgentKindCount>& agent_looks() { return agent_looks_; }
    FireSettings& settings() { return settings_; }
    const FireSettings& settings() const { return settings_; }

    // Builds this frame's particles and lights. `time` in seconds (monotonic),
    // `dt` the time since the previous call. Events in `fires` start now. Does not
    // allocate once its arrays have grown to the scene's needs.
    void update(const model::FireFrame& fires, const FireView& view, double time, float dt);

    const ParticleFrame& particles() const { return frame_; }
    std::span<const FireLight> lights() const { return {lights_.data(), light_count_}; }
    // Appends the fire lights to the frame's light list (as many as fit).
    void add_lights(FrameParams& frame) const;
    // Takes the sun and ambient light for lighting smoke from the frame's lights.
    void set_sky(const FrameParams& frame);
    const FireStats& stats() const { return stats_; }

    // Foam blankets on surfaces (for tests and overlays).
    std::size_t blankets() const { return blankets_.size(); }
    // Forgets running bursts, scorch marks and foam (a new map). With `warm_seconds`, what the next
    // update() finds burning has been doing so for that long (a jump in a replay).
    void reset(float warm_seconds = 0);

  private:
    struct Burst {
        model::FireEvent event;
        double start = 0;
    };
    struct Scorch {
        std::uint32_t id = 0;
        Vec3 position;
        float radius = 0;
        float amount = 0; // 0..1
        bool active = false;
    };
    struct Blanket {
        std::int64_t key = 0; // grid cell of the landing point
        Vec3 position;
        float radius = 0;
        float amount = 0; // 0..1
        Vec3 color;
        float life = 240;
    };
    struct Pending { // an emitter before sorting and budgeting
        ParticleEmitterGpu e;
        float distance = 0;
        std::uint32_t full = 0; // particle count at full detail (power of two)
        std::uint32_t lod = 0;  // halvings
        std::uint32_t group = 0; // emitters of one fire stay together in the order
        std::uint8_t order = 0;  // within the group
        float lifetime = 1;      // seconds
        bool burst = false;      // all born at once: then burst_age and spread time them
        float burst_age = 0;     // age of the first particle
        float spread = 0;        // seconds over which a burst's particles are born
    };

    bool add_effect(const std::string& name, std::uint32_t seed, Vec3 position, float heading,
                    const FireView& view, std::uint32_t group, float age = -1, Vec3 jet = {}, float flow = 1,
                    Vec2 widths = {-1, -1});
    bool authored_fires() const { return library_ && library_->fires; }
    void add_fire(const model::FireEmitter& f, const FireView& view, std::uint32_t group);
    void add_vent(const model::FireEmitter& f, const FireView& view, std::uint32_t group);
    void add_stream(const model::AgentStream& s, const FireView& view, std::uint32_t group);
    void add_burst(const Burst& b, const FireView& view, double time, std::uint32_t group);
    void add_placed(const model::PlacedEffect& p, const FireView& view, std::uint32_t group);
    void add_scorch(const Scorch& s, const FireView& view, std::uint32_t group);
    void add_mark(std::uint32_t seed, Vec3 position, float radius, Vec3 color, float alpha, const FireView& view,
                  std::uint32_t group);
    void update_blankets(const model::FireFrame& fires, float dt);
    Pending& push(ParticleKind kind, std::uint32_t seed, std::uint32_t full, float distance, std::uint32_t group,
                  std::uint8_t order);
    std::uint32_t lod_for(float size, float distance, const FireView& view) const;
    void choose_lights(const model::FireFrame& fires, const FireView& view, double time);
    void finish(double time);

    struct Start {
        double time;
        bool active;
    };
    std::unordered_map<std::uint64_t, Start> starts_;
    std::shared_ptr<const ParticleLibrary> library_;
    double now_ = 0;
    float warm_ = 0; // of reset(), for one update()
    FireSettings settings_;
    std::array<FireLook, model::kFireTypeCount> looks_;
    ParticleFrame frame_;
    std::vector<Pending> pending_;
    std::vector<std::uint32_t> order_;
    std::vector<Burst> bursts_;
    std::vector<Scorch> scorches_;
    std::array<AgentLook, model::kAgentKindCount> agent_looks_;
    std::vector<Blanket> blankets_;
    std::vector<FireLight> candidates_;
    std::array<FireLight, 16> lights_{};
    std::uint32_t light_count_ = 0;
    FireStats stats_;
};

// Hash used for particle random numbers, the same on the CPU and in the shader
// (particles.vert): a 32-bit integer mix (lowbias32).
std::uint32_t particle_hash(std::uint32_t x);

// Where particle `index` (0 = youngest) of a continuous emitter is: its birth
// number and age. Used by tests to check the shader's arithmetic.
struct ParticleAge {
    std::uint32_t birth = 0;
    float age = 0;
};
ParticleAge continuous_particle(const ParticleEmitterGpu& e, std::uint32_t index);

// The particle texture array, generated (no game data needed): kParticleTextureLayers
// images of `size` x `size`, RGBA8, in ParticleTexture order. Colour layers hold a
// grey shape in rgb (the shader tints it) and coverage in alpha; the haze layer holds
// a signed offset (rg around 128); the scorch layer soot (alpha). The same images
// every time.
std::vector<model::Image> build_particle_textures(std::uint32_t size);

// Distance-independent flicker factor of a fire light: about 1, between 1 - strength
// and 1 + strength, smooth, different for every seed.
float fire_flicker(double time, std::uint32_t seed, float strength, float speed = 1);

} // namespace oe::render

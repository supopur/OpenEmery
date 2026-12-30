#pragma once
// What combat looks like (docs/presentation.md "Combat"), without a GPU: blood pools and trails,
// hit effects, bullet holes, muzzle flashes and tracers.
//
// It rides on the fire's particle system (render/fire.hpp, D-070): every effect is a handful of
// stateless particle emitters, and every lasting mark (a pool, a few drops, a bullet hole, cracked
// glass) is one emitter of kind ParticleKind::Mark that the particle pass projects along its normal
// onto whatever the scene shows there (terrain, a road, a wall, a car). Nothing new is drawn: no
// pass, no pipeline, no buffer; a frame uploads the emitters (176 bytes each) with the fire's.
//
// Marks are kept in fixed pools sized by CombatSettings (one per kind: pools, drops, holes): when
// one is full the oldest mark starts to fade and its slot is reused when it has gone, or at once
// when a burst of shots wants more than the slack. Short effects (spurts, sparks, dust, flashes,
// tracers) live in a bounded list of bursts. No allocation once the arrays have grown.
//
// Who calls it (the viewer's CombatView) turns the simulation's replicated combat events into calls
// here; this class knows nothing of the simulation (D-093: looks only, on the client).

#include "oe/core/math.hpp"
#include "oe/render/fire.hpp"
#include "oe/render/frame.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace oe::render {

enum class Weapon : std::uint8_t { Pistol, Rifle };

// What a bullet hit, for its effect and sound.
enum class HitSurface : std::uint8_t {
    None,   // nothing near: it flew on (no impact shown)
    Flesh,  // a person: a spurt of blood (no blood when the shot was stopped)
    Metal,  // a vehicle or a metal object: bright sparks
    Glass,  // a window: glittering splinters and cracked glass
    Hard,   // a wall, concrete, stone: dust and chips
    Ground, // terrain, a road: a kick of dust
    Crash,  // a vehicle threw debris, not a bullet: a shower of sparks and glass in a cloud of dust
};

// Where a person was hit (sim::event::ShotFired::hit_zone).
enum class HitZone : std::uint8_t { None = 0, Head = 1, Torso = 2, Arms = 3, Legs = 4 };
// Height of a zone above a standing person's feet, in world units (about 50 a metre).
float hit_zone_height(HitZone zone);

struct CombatSettings {
    bool blood = true;          // pools, drops and spurts
    bool decals = true;         // bullet holes and cracked glass
    bool muzzle_lights = true;  // a short light at every shot
    bool tracers = true;        // a faint streak along a rifle's shot
    std::uint32_t max_pools = 32;  // blood pools kept
    std::uint32_t max_drops = 256; // drop marks of blood trails kept
    std::uint32_t max_holes = 96;  // bullet holes and cracked glass kept
    std::uint32_t max_bursts = 96; // short effects playing at once
    std::uint32_t max_lights = 2;  // muzzle lights in the frame's light list
    std::uint32_t budget = 6144;   // particles per frame for the short effects (marks not counted)
    float drop_distance = 6000;    // drops and holes farther than this from the eye are not drawn
    float pool_seconds = 40;       // a pool takes this long to reach its size
    float dry_seconds = 240;       // and this long to dry dark
    float fade_seconds = 3;        // a mark pushed out by newer ones fades over this
    float blood_seconds = 120;     // a pool or drops nobody keeps start to fade after this
};

// One shot as the view saw it: from the gun's muzzle to where it hit, `travel` seconds later.
struct ShotEffect {
    Vec3 muzzle;
    Vec3 impact;
    Vec3 normal{0, 0, 1}; // of the surface hit, out of it (towards the shooter for walls and cars)
    float ground = 0;     // height of the ground under the impact (blood drops land there)
    float travel = 0;     // seconds from the shot to the impact
    Weapon weapon = Weapon::Pistol;
    HitSurface surface = HitSurface::None;
    HitZone zone = HitZone::None; // Flesh: where
    bool stopped = false;         // Flesh: armour stopped it (no blood, a puff of fabric)
    std::uint32_t seed = 0;
};

struct CombatStats {
    std::uint32_t pools = 0, drops = 0, holes = 0; // marks kept
    std::uint32_t marks_drawn = 0;
    std::uint32_t bursts = 0;   // short effects playing
    std::uint32_t emitters = 0; // this frame
    std::uint32_t particles = 0;
    std::uint32_t lights = 0;
    bool budget_limited = false;
};

class CombatEffects {
  public:
    explicit CombatEffects(CombatSettings settings = {});

    CombatSettings& settings() { return settings_; }
    const CombatSettings& settings() const { return settings_; }

    // A shot at `time` (seconds, the clock update() runs on): the flash, smoke and tracer now, the
    // impact (blood, sparks, dust, a hole) when the bullet arrives.
    void shot(const ShotEffect& shot, double time);
    // Only the impact of a shot (no muzzle: a shooter out of view), at `time`.
    void impact(const ShotEffect& shot, double time);
    // A pool of blood under a person: `key` names it (the person's id), so calling again for the
    // same key keeps the one pool (it may grow to a larger `radius`). It grows from `time` over
    // pool_seconds and darkens as it dries. Each call near it keeps it; blood_seconds after the last
    // one it fades slowly and is removed (newer pools may push it out sooner). A call away from the
    // key's pool (the person bleeds elsewhere now) starts a new one and leaves the old to age.
    void pool(std::uint32_t key, Vec3 at, float radius, double time);
    bool has_pool(std::uint32_t key) const;
    // A few drops of blood on the ground (a trail), `radius` world units.
    void drops(Vec3 at, float radius, std::uint32_t seed, double time);

    // Builds this frame's emitters and lights. `view` as for the fire (eye, frustum).
    void update(const FireView& view, double time);
    // Takes the sun and ambient light for lighting the marks and the smoke.
    void set_sky(const FrameParams& frame);

    // This frame's particles: the marks first (they lie on surfaces), then the short effects.
    const ParticleFrame& particles() const { return frame_; }
    bool empty() const { return frame_.emitters.empty(); }
    // One frame of particles from the combat's and the fire's (null: none): the combat's marks, the
    // fire's frame as it is, then the combat's short effects. `out` keeps its arrays between calls.
    void compose(const ParticleFrame* fire, ParticleFrame& out) const;
    // Appends the muzzle lights to the frame's light list (as many as fit).
    void add_lights(FrameParams& frame) const;

    const CombatStats& stats() const { return stats_; }
    // Forgets every mark and effect (a new map).
    void reset();

  private:
    enum class MarkKind : std::uint8_t { Pool, Drops, Hole, Crack };
    struct Mark {
        Vec3 position;
        Vec3 normal{0, 0, 1};
        float radius = 0;    // full size
        float depth = 10;    // world units from its plane it still shows on
        Vec3 color;          // fresh
        float alpha = 1;
        double born = 0;
        double kept = 0;     // blood: when it was placed or last kept by pool()
        double fading = -1;  // the time it started to fade; -1: not fading
        bool aged = false;   // fading slowly because nobody kept it, not pushed out
        std::uint32_t key = 0;
        std::uint32_t seed = 0;
        MarkKind kind = MarkKind::Pool;
        bool used = false;
    };
    struct Burst {
        ShotEffect shot;
        double start = 0;      // the shot
        bool muzzle = true;    // false: impact only
        bool impacted = false; // its marks are placed
    };
    struct Pending {
        ParticleEmitterGpu e;
        float distance = 0;
        std::uint32_t count = 1;
        bool mark = false;
    };
    struct MuzzleLight {
        Vec3 position;
        Vec3 color;
        float range = 0;
        float score = 0;
    };

    // A slot for a new mark in `marks` (about `limit` of them): a free one, else the one that has
    // faded longest, else the oldest. The caller fills it in.
    Mark& place(std::vector<Mark>& marks, std::uint32_t limit);
    void add(const ShotEffect& shot, double time, bool muzzle);
    void age_marks(std::vector<Mark>& marks, std::uint32_t limit, double time);
    void add_mark(const Mark& m, const FireView& view, double time);
    float fade_duration(const Mark& m) const;
    void add_burst(const Burst& b, const FireView& view, double time);
    void add_hole(const ShotEffect& s, double time);
    Pending& push(ParticleKind kind, std::uint32_t seed, std::uint32_t count, float distance);
    // A burst of `count` particles born over `spread` seconds, the first `age` seconds ago; null when
    // none is alive (all dead, or none born yet).
    Pending* burst(ParticleKind kind, std::uint32_t seed, std::uint32_t count, float distance, float age,
                   float spread, float lifetime);
    void finish();

    CombatSettings settings_;
    std::vector<Mark> pools_, drops_, holes_;
    std::vector<Burst> bursts_;
    std::vector<Pending> pending_;
    std::vector<std::uint32_t> order_;
    std::vector<MuzzleLight> lights_;
    std::array<MuzzleLight, 4> chosen_{};
    std::uint32_t light_count_ = 0;
    ParticleFrame frame_;
    std::uint32_t marks_in_frame_ = 0; // emitters of frame_ that are marks (the first ones)
    CombatStats stats_;
};

} // namespace oe::render

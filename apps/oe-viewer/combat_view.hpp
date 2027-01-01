#pragma once
// Combat in the viewer (--sim; docs/presentation.md "Combat"): what the replicated state says of
// shots, fist hits, wounds, bleeding and vehicle debris becomes render::CombatEffects (blood, hit effects, holes,
// muzzle flashes, tracers) and audio cues (shots, impacts, fights). Looks and sound only: it reads
// the snapshot and the client's object table, and never sends anything (D-093).
//
// Each event of Snapshot::recent_combat_events is shown once (the view keeps the number of the last
// one), however many ticks pass between frames; the first frame shows none of those from before it.

#include "game_link.hpp"
#include "scene.hpp"

#include "oe/audio/combat.hpp"
#include "oe/render/combat.hpp"
#include "oe/render/frame.hpp"
#include "oe/sim/snapshot.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class CombatView {
  public:
    // Once per frame after the movers were placed. `hands`: where persons' right hands are this
    // frame (by id), for the muzzle. `width`, `height`: the view, for culling.
    void update(const sim::Snapshot& latest, const GameLink& link,
                const std::unordered_map<std::uint32_t, Vec3>& hands, const Scene& scene, std::uint32_t width,
                std::uint32_t height);
    // The time the effects run on, in seconds (SimView::set_presentation_time): while it stands
    // still nothing moves. Never called: the steady clock.
    void set_time(double seconds) { time_ = seconds; }
    // The next update() draws none of the events that came before it (as the first one does).
    void skip_events() { seen_ = false; }
    // After a jump in a replay: marks and effects are forgotten; pools under those lying in the
    // state shown are there at once.
    void restart() {
        reset();
        settle_ = true;
    }
    // Puts this frame's combat particles and muzzle lights into `frame`, merged with the fire's
    // particles already there. Call after the fire's apply(); `frame` must not outlive this.
    void apply(render::FrameParams& frame);

    // The sounds of this frame's events, for ViewerAudio::combat (cleared by the next update()).
    const std::vector<audio::CombatCue>& cues() const { return cues_; }

    void set_settings(const render::CombatSettings& settings) { effects_.settings() = settings; }
    const render::CombatEffects& effects() const { return effects_; }
    std::string status() const;
    // Forgets the marks and what was seen (a new map).
    void reset();
    // --combat-demo: around `centre`, pools of three ages, a trail of drops, and shots every 0.2 s
    // at a person, a vest, a car, a window, a wall and the ground, in turn. Looks and sound only.
    void start_demo(Vec3 centre) {
        demo_ = true;
        demo_centre_ = centre;
        demo_next_ = -1;
    }

  private:
    struct Wound {
        double time = 0;               // when it was last hit
        render::HitZone zone = render::HitZone::None;
    };
    struct Trail {
        Vec3 last;          // where the last drops fell
        double next = 0;    // when a person standing still drips next
        bool started = false;
    };

    void shot(const sim::event::ShotFired& e, std::uint64_t seq, const sim::Snapshot& latest, const GameLink& link,
              const std::unordered_map<std::uint32_t, Vec3>& hands, double now);
    // Sparks, dust and the sound of glass where a vehicle threw debris.
    void debris(const sim::event::VehicleDebris& e, std::uint64_t seq, const sim::Snapshot& latest,
                const GameLink& link, double now);
    void pool_under(const sim::ObjectState& person, float radius, double now);
    // 0 open ground .. 1 a street between houses, from the houses of the object table near `at`.
    float enclosure(const GameLink& link, Vec3 at);

    struct Shower {
        Vec3 point;
        double time = 0; // simulated seconds
    };
    static constexpr float kShowerReach = 60;
    static constexpr double kShowerSeconds = 0.1;
    std::vector<Shower> showers_;
    render::CombatEffects effects_;
    render::ParticleFrame merged_;
    std::vector<audio::CombatCue> cues_;
    std::unordered_map<std::uint32_t, Wound> wounds_; // persons hit, by id
    std::unordered_map<std::uint32_t, Trail> trails_; // persons bleeding, by id
    std::uint64_t last_seq_ = 0;
    bool seen_ = false;
    bool settle_ = false; // restart(): the next update()'s pools are full size
    std::optional<double> time_; // set_time()
    // Houses per cell of a coarse grid, built when the object table changes.
    std::shared_ptr<const net::ObjectList> houses_of_;
    std::unordered_map<std::int64_t, std::uint16_t> houses_;
    double last_time_ = -1;
    void run_demo(const GameLink& link, double now);
    bool demo_ = false;
    Vec3 demo_centre_;
    double demo_next_ = -1;
    std::uint32_t demo_shots_ = 0;
};

} // namespace oe::viewer

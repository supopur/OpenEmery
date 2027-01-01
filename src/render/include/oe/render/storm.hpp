#pragma once
// Thunderstorm looks (graphics plan stage 3, docs/presentation.md "Weather"): when lightning strikes,
// the flash that lights the scene, and the darker sky of a storm. Looks only, nothing of it is
// simulation state (D-093): every client runs its own `Lightning` from the same seed and the sim's
// storm intensity, so flashes agree well enough without a message.
//
// `Lightning` is a seeded schedule: time is cut into short slots; every slot rolls once (from the
// seed and the slot number only) whether a bolt strikes in it, with a chance that grows with the
// storm intensity and is zero below a threshold. A bolt has a place within a few km of the camera,
// 1 to 3 quick pulses over about 0.3 s and a strength. No GPU, no audio: the viewer feeds the bolts
// to `apply_flash()` (through `flash()`) and to audio::ThunderSounds.

#include "oe/core/math.hpp"
#include "oe/render/frame.hpp"
#include "oe/render/graphics_settings.hpp"

#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace oe::render {

struct LightningSettings {
    // The storm intensity (0..1, sim::WeatherValues::storm) below which there is no lightning.
    float threshold = 0.2f;
    // Bolts per minute on average, at the threshold and at a storm of 1 (linear in between).
    float rate_low = 1.5f;
    float rate_high = 14.0f;
    // A slot rolls once; at most one bolt per slot, so rates are capped at 60 / slot_seconds.
    float slot_seconds = 0.5f;
    // Bolts strike between these distances from the centre (the camera), in metres; area-uniform.
    float min_distance_m = 250.0f;
    float max_distance_m = 4000.0f;
    // World units per metre (the audio engine's value too, audio/engine.hpp).
    float units_per_metre = 50.0f;
    // One pulse: a quick rise, then an exponential fall; pulses of a bolt follow within ~0.3 s.
    float pulse_rise_seconds = 0.01f;
    float pulse_decay_seconds = 0.035f;
    // A far bolt flashes this much of a near one's strength (the sky still lights up).
    float far_strength = 0.3f;
};

// One bolt. Its place is fixed when it is rolled (the centre of that moment plus the bearing and
// distance the seed gave), so a moving camera does not drag it along.
struct Strike {
    double start = 0;        // seconds on the clock given to update(); may be a little ahead of it
    Vec3 position;           // on the ground, world units
    float distance = 0;      // from the centre when rolled, world units
    Vec3 to_strike;          // horizontal unit vector from the centre towards it
    float strength = 1;      // 0.6..1, how bright (before distance)
    std::uint32_t seed = 0;  // for choices of sound
    std::uint8_t pulses = 1; // 1..3
    std::array<float, 3> pulse_at{};     // seconds after `start`
    std::array<float, 3> pulse_amount{}; // 0..1
    float length = 0;                    // seconds until the last pulse has died away
};

// The light of the sky now: 0 none, 1 the brightest flash; and where it comes from.
struct Flash {
    float amount = 0;
    Vec3 to_strike{0, 1, 0}; // horizontal unit vector towards the brightest bolt
};

class Lightning {
  public:
    explicit Lightning(std::uint64_t seed = 1, LightningSettings settings = {});

    // A seed from a map name: the same on every client and every run (FNV-1a, not std::hash).
    static std::uint64_t seed_from(std::string_view text, std::uint64_t salt = 0);

    // Call once per frame. `time` is the shared clock (the sim's time), `storm` its intensity, `centre`
    // where the camera looks. Rolls every slot that began since the last call (a jump of more than a
    // few slots skips the slots in between) and appends the new bolts to `fresh` when it is not null.
    // Returns how many bolts began.
    std::size_t update(double time, float storm, Vec3 centre, std::vector<Strike>* fresh = nullptr);

    // The brightest light at `time`, from the bolts that are active.
    Flash flash(double time) const;

    // Bolts per minute at this storm intensity (0 below the threshold).
    float rate_per_minute(float storm) const;

    // Starts again: no bolts, and the next update begins at its own time.
    void reset();

    const std::vector<Strike>& active() const noexcept { return active_; }
    const LightningSettings& settings() const noexcept { return settings_; }
    std::uint64_t total() const noexcept { return total_; } // bolts rolled so far

    // The pure part, for tests: the bolt that `slot` rolls at this chance, or none. `centre` is where
    // the camera is; the result does not depend on any earlier call.
    bool roll(std::int64_t slot, float chance, Vec3 centre, Strike& out) const;

  private:
    std::uint64_t seed_;
    LightningSettings settings_;
    std::int64_t next_slot_ = 0;
    bool started_ = false;
    std::uint64_t total_ = 0;
    std::vector<Strike> active_;
};

// A bolt that somebody placed: strength 1, its pulses from the seed, `start` 0.
Strike placed_strike(Vec3 position, Vec3 eye, std::uint32_t seed, const LightningSettings& settings = {});
// The light of one bolt `seconds` after it began.
Flash strike_flash(const Strike& strike, float seconds, const LightningSettings& settings = {});

// How bright one pulse is `seconds` after it began (0..1): a quick rise, an exponential fall.
float pulse_shape(float seconds, const LightningSettings& settings) noexcept;

// Looks of the flash, in the units of FrameParams (linear). Constants to tune in screenshots.
//
// A flash is a short, cold light from one side, not a change of weather: at night a strong key light
// (surfaces that face the bolt get bright, the rest stays dark) and almost no ambient light, so the
// contrast is high and colours stay dim; by day the sun and sky already light everything, so the
// flash is a modest brightening. Every value has a night and a day end; `day_low`..`day_high` is
// how bright the scene's own light is (luminance of the brightest time-of-day column, or of the sun)
// at which the look has moved from the night end to the day end.
struct FlashLook {
    Vec3 colour{0.66f, 0.76f, 1.0f};     // cold blue-white light
    Vec3 sky_colour{0.65f, 0.55f, 0.95f}; // the sky behind: pale violet-white
    float key_night = 0.7f;               // intensity of the directional light at amount 1
    float key_day = 0.35f;
    float elevation_degrees = 35.0f; // the light comes from this high up, from the bolt's side
    float ambient_night = 0.06f;     // added to the ambient light and the time-of-day light
    float ambient_day = 0.15f;
    float sky_night = 0.22f; // added to the background (and the distance fog's colour, which it is)
    float sky_day = 0.10f;
    float day_low = 0.08f;
    float day_high = 0.6f;
};

// Adds the flash to `frame`: a directional light in the light list (the last free slot; the last
// light if it is full), the ambient terms and the sky. Does nothing when `settings.flashes` is false,
// `settings.flash_strength` is 0 or the flash is out.
void apply_flash(FrameParams& frame, const Flash& flash, const StormSettings& settings,
                 const FlashLook& look = {});

// How dark the weather makes the day, 0..1: the storm, or rain alone at a little over half.
float storm_darkness(float storm, float rain) noexcept;

// A storm's sky: the sun, ambient light, time-of-day light and the sky dim and turn grey, and the
// fog comes closer. Call once on a fresh frame, before apply_flash().
void apply_storm_sky(FrameParams& frame, float storm, float rain);

} // namespace oe::render

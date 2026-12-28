#pragma once
// Arrests, fist fights and resisting (docs/sim.md "Arrests and fights"). The original's arrest
// is a short timed action: the officer walks up, takes hold of the suspect while its `arrest`
// clip plays, then leads it. OpenEmery keeps that as the default and lets scripts make a
// suspect resist (OEPolice): shove the officer off, fight it (the officer has to win first) or
// run. Everything here is state of the world; it changes through commands (cmd::Arrest,
// cmd::SetArrestValue, cmd::FistFight).

#include "oe/sim/ids.hpp"

#include <cstdint>

namespace oe::sim {

// Rules of arrests and fights for the whole game (SimSetup::arrest). Distances are world units,
// times seconds. The values were chosen reading a unit as 1 cm; how long a unit really is, is open
// (docs/assumptions.md).
struct ArrestRules {
    // How long the officer takes to take hold of the suspect: the `arrest` clip of
    // Models/Persons/adult_anim.vmo is 999 ms (tools/vmo_survey.py, **confirmed**).
    float take_hold_time = 1.0f;
    // The officer takes hold from at most this far (it walks up first).
    float reach = 150;
    // Where the held person stands, from the officer's middle along its heading: straight in
    // front. In `arrest` and `arrestidle` the officer's hands reach about 31 ahead (right at
    // shoulder height, left at the hips; measured from adult_anim.vmo) and a person's back is
    // about 7 behind its middle. The views draw the held person at the same point
    // (render::kLeadForward), so keep the two equal.
    float hold_forward = 38;
    float hold_side = 0; // + left, - right
    // false (the original, CombatRules-style legacy option): every arrest succeeds and the
    // scripts' resistance (cmd::SetArrestValue) is ignored. true: a suspect may resist.
    bool resistance = true;
    // A legacy `PushActionArrest(..., fight = true)` (the base game sets it for gangsters) makes
    // the suspect fight when no script gave it a resistance. Off: the original's arrest just
    // happens (play observation, 2026-12-17: arrests always succeed by default).
    bool fight_flag_resists = false;
    // Each further resistance against the same arrest is this much less likely (a tiring suspect).
    float resist_decay = 0.5f;
    // A shove: how long both stagger and how far the officer is pushed back.
    float shove_time = 0.8f;
    float shove_distance = 120;
    // A suspect that runs goes this far from the officer (the officer follows and tries again).
    float flee_range = 2500;
    // How often an officer goes after a suspect that got out of reach before it gives up.
    std::int32_t max_tries = 4;
    // A suspect that runs (it resisted by fleeing, or bailed out of a getaway) is chased instead:
    // the officer runs at this many times its walking speed (a fleeing person runs at 2.2), heads
    // for where the suspect is now, and loses it only once it is `lose_range` away. Before
    // 2026-12-21 the officer walked to where the suspect had been and gave up after `max_tries`
    // such walks, about 5 s behind a running suspect.
    float chase_run_factor = 2.4f;
    float lose_range = 3500;
    // A suspect that breaks free by running gets this head start before the officer follows.
    float flee_head_start = 1.0f;
    // Fists: a person that is not of the squad gives up a fight (hands up) when its health falls
    // below this share, and stands so for `give_up_time`. Squad members never give up; they fight
    // until they go down.
    float give_up_share = 0.5f;
    float give_up_time = 10;
    // A strike shows for this long after each hit (Struggle::FistStrike, then FistGuard).
    float strike_time = 0.4f;
    // An attacked person with nothing to do fights back if it is a gangster or of the squad (an
    // OpenEmery improvement, like CombatRules::return_fire; off in legacy()).
    bool fight_back = true;
    // A fight follows a person that walks off for this long before it is broken off.
    float chase_time = 8;

    // The original's behaviour: arrests always succeed, nobody fights back by itself.
    static ArrestRules legacy() {
        ArrestRules r;
        r.resistance = false;
        r.fight_back = false;
        return r;
    }
};

// What a suspect does when an arrest begins (cmd::SetArrestValue NextOutcome; event user number).
enum class ArrestOutcome : std::uint8_t {
    Roll = 0,   // as its resistance chance says
    Comply = 1, // lets itself be taken
    Shove = 2,  // shoves the officer off; the arrest fails, the suspect stays
    Fight = 3,  // fights; the officer has to win before it takes hold
    Flee = 4,   // runs; the officer follows and tries again
};
inline constexpr std::uint8_t kArrestOutcomeCount = 5;

// Ways a suspect may resist (bits of PersonState::resist_modes).
enum ArrestResist : std::uint8_t {
    kResistShove = 1u << 0,
    kResistFight = 1u << 1,
    kResistFlee = 1u << 2,
    kResistAny = kResistShove | kResistFight | kResistFlee,
};

// Why an arrest failed (the ArrestFailed event's user number).
enum class ArrestFail : std::uint8_t {
    None = 0,
    Invalid = 1,     // the suspect is gone, dead, in a vehicle, carried or held by someone else
    Escaped = 2,     // it got out of reach too often
    OfficerDown = 3, // the officer went down (lost the fight, was shot)
    Shoved = 4,      // it shoved the officer off
    Refused = 5,     // a mod's hook refused it (OEHook, "Arrest")
};

// A value of a person's arrest state that cmd::SetArrestValue changes.
enum class ArrestValue : std::uint8_t {
    ResistChance, // 0..1: how likely it resists an arrest
    ResistModes,  // ArrestResist bits it picks from (0: all)
    NextOutcome,  // ArrestOutcome of its next arrest (then back to Roll)
    GiveUp,       // > 0: gives up now for that many seconds (hands up); 0: no longer
};
inline constexpr std::uint8_t kArrestValueCount = 4;

// What a person does in a struggle, for drawing (ObjectState::struggle; docs/sim.md "Arrests and
// fights"). Only append: views and the network know the numbers.
enum class Struggle : std::uint8_t {
    None = 0,
    Arresting,     // officer: takes hold of `partner` (the `arrest` clip, ArrestRules::take_hold_time)
    BeingArrested, // suspect: stands still while `partner` takes hold of it
    Leading,       // officer: holds and leads `partner` (`arrestidle` while standing)
    Led,           // suspect: hands behind its back, led by `partner`
    Shoving,       // suspect: shoves `partner` off
    Shoved,        // officer: staggers back from `partner`'s shove
    FistStrike,    // fist fight: strikes `partner` (a hit landed this moment)
    FistGuard,     // fist fight: faces `partner` between strikes
    FistHit,       // fist fight: is hit by `partner` (and is not striking itself)
    GaveUp,        // lost a fight or surrendered: hands up, stands (`partner`: who beat it)
};

} // namespace oe::sim

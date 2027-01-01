#pragma once
// Which animation clip a person plays, from what it is doing. The clip names are those
// of the shared person animations (Models/Persons/adult_anim.vmo; mods ship copies with
// the same names). The engine chooses these itself; scripts only add clips by name
// (SwitchAnim). The choice is ours from the clip names and their poses (docs/legacy/animations.md;
// which clip the original plays when is mostly likely, not confirmed).

#include "oe/model/animation.hpp"
#include "oe/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace oe::model {
struct CompatRules;
}

namespace oe::render {

// What a person is busy with (the front of its action list), for the clip choice.
enum class PersonActivity : std::uint8_t {
    None,
    Extinguish,   // spraying with the held hose or extinguisher
    Cool,         // the same, on a hot object
    UseEquipment, // axe, chainsaw, shears…
    Heal,         // treating a casualty
    Lift,         // picking a casualty up
    Unload,       // putting a casualty down (paramedicput)
    EnterVehicle, // getting in (once arrived)
    Shoot,        // aiming at and shooting someone (the Shoot action)
    FistFight,    // fighting with fists
    Arrest,       // taking hold of a person (the Arrest action, once there)
    Throw,        // winding up to throw (a grenade, a stone, a molotov)
    HaltPersons,  // Order Halt of civilians: stopperson
    HaltVehicles, // Order Halt of vehicles, or Redirect (directing traffic): stopvehicle
    SendVehicle,  // Order RedirectCar: sendvehicle
    SendPeople,   // Order SendPeople: sendperson
    Negotiate,    // talks to a person: talkmegaphone with a megaphone, else talkto
    Talk,         // AskPerson: talkto
};

struct PersonPoseInput {
    float speed = 0;            // world units per second along the heading
    std::uint32_t equipment = 0; // model::Equipment bits held
    PersonActivity activity = PersonActivity::None;
    bool hand_prop = false; // a script attached a model without assigning equipment
    bool running = false; // selected by movement, independent of current speed
    bool injured = false, dead = false;
    bool carried = false;  // carried by another person
    bool carrying = false; // carrying a person
    bool stretcher = false; // carried lying on a paramedic team's stretcher (sim::kPoseStretcher)
    std::string_view scripted; // the last SwitchAnim, or empty
    std::string_view action_clip; // a temporary clip owned by the current action
    bool loop_action = false;     // action_clip goes on for as long as the action does (OEAction)
    std::uint8_t anim_serial = 0; // changes even when the new clip has the same name
    bool led = false;      // held by an officer (arrested or linked): its own walk or idle
    bool leading = false;  // holds a person: the officer's arrest clips
    bool aim = false;      // points its weapon at someone (also between shots, or while moving)
    bool kneel = false;    // a rifleman that has taken aim (PrepareAim)
    bool light_gun = false; // its rifle is an MP5 or G36: aims and shoots standing, never kneels
    bool hostage = false;  // a civilian with the hostage behaviour
    bool panic = false;    // a civilian with the panic behaviour, or fleeing
    bool police = false;   // a police squad member
    bool contaminated = false; // lies in its own pose when injured
    bool coughing = false;     // a contaminated person in the middle of a cough
    bool swimming = false, diver = false, drowning = false;
    std::uint32_t variant = 0; // a number per person (its id): picks among equal clips
};

// How many names person_clips may give.
inline constexpr std::size_t kPersonClipChoices = 8;

// The clip to play, best first: play the first one the model has. `out` holds up to
// kPersonClipChoices names; the result is a part of it. The whole body, without one-shot clips
// (PersonAnimator).
std::span<const std::string_view> person_clips(const PersonPoseInput& in, std::span<std::string_view> out);

// The clip whose upper body (spine_2 and below, render::layer_upper_body) goes over the legs of
// person_clips while the person moves and aims (shooting while moving), or while a light gun aims
// standing (targetrifle over idlerifle: there is no standing rifle aim clip), or empty.
std::string_view person_upper_clip(const PersonPoseInput& in);

// Whether a rifleman kneels: it has taken aim, or it aims or shoots while standing (the rifle's
// aim and shot clips kneel; likely). A light gun never kneels.
bool person_kneels(const PersonPoseInput& in);

// A clip a script switched a person to (SwitchAnim), as the original plays it: a looping one
// until something replaces it, a one-shot one (Specs/animationinfo.xml mode 0: KH's
// "putobj03_b" setting a standpipe) once and held until the person moves on. The
// simulation keeps the last switch; this follows it per drawn person.
class ScriptedClip {
public:
    // `scripted`: the last SwitchAnim ("" none); `loops` and `duration_ms` describe that clip
    // (a duration of 0: the model has no such clip); `dt_ms`: since the last call; `active`: the
    // person does something of its own (walks, works). Returns what to pass as
    // PersonPoseInput::scripted. A looping clip plays whenever the person is idle. A one-shot clip
    // plays once and holds its last frame (BFERF's medic stays kneeling until its script plays
    // "standup"; play observation, 2026-12-17) until the person does something else, which ends it. A
    // clip the model lacks gives "" (the person's own clips). `serial`
    // (sim::PoseState::anim_serial) restarts the same clip when a script sets it again.
    std::string_view update(std::string_view scripted, bool loops, double duration_ms, double dt_ms,
                            std::uint8_t serial = 0, bool active = false);
    // A temporary clip occupies the snapshot name slot and shares the switch counter.
    // Its serial must not replay a cancelled one-shot when the recorded name returns.
    void cover(std::uint8_t serial, bool active) {
        serial_ = serial;
        ended_ = ended_ || active;
    }
    // How far into the clip it is, in milliseconds.
    double played_ms() const { return played_ms_; }

private:
    std::string name_;
    double played_ms_ = 0;
    std::uint8_t serial_ = 0;
    bool ended_ = false; // a one-shot clip the person moved on from
};

// The counters of sim::PoseState a view follows (they wrap).
struct PoseCounters {
    std::uint8_t shots = 0, blows = 0, hits = 0, throws = 0;
};

// What the model has: a view answers from its clips (no allocation expected).
class ClipSource {
public:
    virtual ~ClipSource() = default;
    // Length in milliseconds of the clip of this name (ASCII case ignored), or < 0 if the model
    // has none.
    virtual double clip_length(std::string_view name) const = 0;
    // Whether it loops (Specs/animationinfo.xml mode 1, and clips the file does not list); a clip
    // that does not loop holds its last frame.
    virtual bool clip_loops(std::string_view name) const = 0;
    virtual float clip_speed(std::string_view) const { return 1; }
};

// A clip at a time. Names are views of string literals (or of the scripted name the caller keeps).
struct ClipPlay {
    std::string_view name; // empty: none
    double time_ms = 0;
};

// What to sample for a person this frame: the body clip, optionally blended from the last one,
// and an upper-body clip layered over it (render::layer_upper_body), turned toward the target.
struct PersonFrame {
    ClipPlay body;
    ClipPlay fade_from;     // the clip `body` fades in over (empty: none)
    float fade = 1;         // weight of `body` against `fade_from`
    ClipPlay upper;         // over body's legs (empty: none)
    bool aim_upper = false; // turn the upper body toward the person's target (the view knows where)
};

// The animation state of one drawn person: the base clip and its time, one-shot clips that what it
// does or suffers starts (a shot, a blow, a hit, going down, a throw, kneeling down and standing up)
// and short cross-fades between clips. No allocation per frame once its names are set.
class PersonAnimator {
public:
    // `in`: what the person does now; `counters`: sim::PoseState's; `dt_ms`: since the last call.
    // The first call only takes the counters and the state in (no one-shot for what happened
    // before the person was first drawn).
    PersonFrame update(const PersonPoseInput& in, PoseCounters counters, double dt_ms,
                       const ClipSource& clips);

    // Milliseconds a clip change blends over.
    static constexpr double kFadeMs = 250;

private:
    struct Shot {
        std::string_view name;
        double time_ms = 0, length_ms = 0;
        int priority = 0;
        bool upper = false; // over the moving legs, not the whole body
    };
    void start(std::string_view name, int priority, bool upper, const ClipSource& clips);
    std::string_view pick(std::span<const std::string_view> names, const ClipSource& clips) const;

    bool started_ = false;
    PoseCounters counters_;
    bool down_ = false, kneeling_ = false;
    ScriptedClip scripted_;
    std::uint8_t anim_serial_ = 0;
    Shot shot_;              // the one-shot clip playing (name empty: none)
    std::string body_;       // the base clip and its time
    double body_ms_ = 0;
    std::string fade_name_;  // the clip faded from
    double fade_ms_ = 0, fade_left_ = 0;
    std::string upper_;
    double upper_ms_ = 0;
};

// Times (ms) in a fist fight clip where a fist lands (the hand furthest ahead; read from
// adult_anim.vmo, likely), empty for other clips. A blow of the simulation moves the clip to the
// next of them, so the fists meet the hits.
std::span<const double> fist_strikes_ms(std::string_view clip);

// The prototype drawn in a person's right hand (bone hand_r, the model's origin at the
// grip) for held equipment, or empty. `hose_connected`: the hose is connected, the
// nozzle shows instead of the rolled hose. From the equipment prototypes'
// names (Prototypes/Objects/Equipment/, which mods replace); likely, the engine's own
// table is not known.
std::string_view equipment_prototype(std::uint32_t equipment, bool hose_connected,
                                     const model::CompatRules* rules = nullptr);

// Local rotation applied on top of bone `hand_r` so Z-up equipment models (emcase,
// fireextinguisher, chainsaw, jawsoflife, firehose01/02, starterflag, …) hang and point
// right under clips whose `hand_r` +X points down (`idleequipped`, `walkequipped`,
// `runequipped`, `usehose`, `waveflag`) or whose wrist is rolled 90° (`useextinguis`,
// `usesaw`, `usescissors`). Guns, `useaxe`, `idleequipped2` and `talkmegaphone` already
// match `hand_r` and return identity (docs/legacy/animations.md).
// Pass the held equipment for model-specific grip corrections, zero for a script prop.
Mat4 hand_attachment_offset(std::string_view clip, std::uint32_t equipment = 0);

// Where a held (arrested or linked) person is drawn: this far straight ahead of the officer who
// holds it, with the officer's heading. The officer's arrest clips reach 31 units ahead with both
// hands and a person's back is about 7 behind its origin (adult_anim.vmo; likely). Keep it equal to
// sim::ArrestRules::hold_forward, where the simulation holds the person.
inline constexpr float kLeadForward = 38;
// Seconds a person takes to move into the held place when the officer takes hold of it.
inline constexpr float kLeadBlendSeconds = 0.4f;
// Where a casualty on a paramedic team's stretcher has its origin, in the team's space: the
// stretcher bone (Dummy03 of paramedic_injured.vmo, at 6, 0.6, 44 while carried) less the
// lying clip's own reach, so its body lies along the stretcher (docs/legacy/animations.md,
// "Paramedic team").
inline constexpr float kStretcherX = -12, kStretcherY = 0.6f, kStretcherZ = 40;

// The wind-up of a throw (sim::CombatRules::throw_time by default): throwgrenade01 is played this
// fast; throwgrenade02 follows when the thing lands.
inline constexpr double kThrowWindupMs = 800;

} // namespace oe::render

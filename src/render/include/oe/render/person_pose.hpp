#pragma once
// Which animation clip a person plays, from what it is doing. The clip names are those
// of the shared person animations (Models/Persons/adult_anim.vmo; mods ship copies with
// the same names). The engine chooses these itself; scripts only add clips by name
// (SwitchAnim). The choice is ours from the clip names (docs/presentation.md "Person
// animation"; which clip the original plays when is mostly likely, not confirmed).

#include <cstdint>
#include <span>
#include <string_view>

namespace oe::render {

// What a person is busy with (the front of its action list), for the clip choice.
enum class PersonActivity : std::uint8_t {
    None,
    Extinguish,   // spraying with the held hose or extinguisher
    Cool,         // the same, on a hot object
    UseEquipment, // axe, chainsaw, shears…
    Heal,         // treating a casualty
    Lift,         // picking a casualty up
    EnterVehicle, // getting in (once arrived)
};

struct PersonPoseInput {
    float speed = 0;            // world units per second along the heading
    std::uint32_t equipment = 0; // model::Equipment bits held
    PersonActivity activity = PersonActivity::None;
    bool injured = false, dead = false;
    bool carried = false;  // carried by another person
    bool carrying = false; // carrying a person
    std::string_view scripted; // the last SwitchAnim, or empty
};

// The clip to play, best first: play the first one the model has. `out` holds up to
// four names; the result is a part of it.
std::span<const std::string_view> person_clips(const PersonPoseInput& in, std::span<std::string_view, 4> out);

// How fast to play a walk or run clip at `speed`, so the feet roughly keep up.
float person_clip_rate(std::string_view clip, float speed);

// The prototype drawn in a person's right hand (bone hand_r, the model's origin at the
// grip) for held equipment, or empty. `hose_connected`: the hose is connected, the
// nozzle shows instead of the rolled hose. From the equipment prototypes'
// names (Prototypes/Objects/Equipment/, which mods replace); likely, the engine's own
// table is not known.
std::string_view equipment_prototype(std::uint32_t equipment, bool hose_connected);

// Above this a moving person runs (world units per second; walking is about 110).
inline constexpr float kPersonRunSpeed = 190;

} // namespace oe::render

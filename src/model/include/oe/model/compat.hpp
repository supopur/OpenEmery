#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace oe::model {

// A collapse the original engine runs itself at a mission's start: no script and no map record
// says so. When the trigger object stands there, the falling pieces are thrown off, the person
// beside them is struck where they stand, and the trigger catches fire. The mission, trigger and
// victim names ignore ASCII case, the debris name compares as written, and prototype parts are
// looked for in the path in ASCII lower case.
struct CompatCollapse {
    std::string mission;          // campaign mission name
    std::string trigger;          // name of the object that sets it off and burns
    std::string trigger_prototype; // part of its prototype path
    std::string victim;           // name of the person struck; may be absent from the map
    std::string debris;           // name of the falling pieces
    std::string debris_prototype; // part of their prototype path
    // Pieces whose prototype path holds this fall at the trigger, the others at the victim
    // (at the trigger too when there is none). Empty: none.
    std::string at_trigger_prototype;
};

// The test squad (--squad) where the mod offers no unit that fits, as prototypes.
struct CompatSquad {
    std::string engine, ambulance, helicopter, firefighter, paramedic;
};

struct RotorAnimations {
    std::string start = "start", loop = "fly", stop = "stop", idle = "still";
};

// What the original engine knows by name and the game's files do not say. Read from
// OpenEmery/compat.toml (data/engine holds ours, built into the program); a mod's file at the
// same path lies over it key by key (codec::native::apply_compat). No such name belongs in C++.
struct CompatRules {
    // Prototype of one floating section of a deployed bridge, its length along the bridge and
    // the height of its deck above its origin. 0: not given (the server then takes the length
    // from the prototype's model).
    std::string bridge_segment;
    float bridge_segment_length = 0;
    float bridge_segment_height = 0;
    std::string deployed_jumppad, packed_jumppad;
    // Sound of a vehicle door shutting.
    std::string door_close_sound;
    // Transport places of a vehicle type whose prototype and seat table give none.
    std::map<std::int32_t, std::int32_t> default_transports;
    // Most calls of one free play event open at once, by event class name.
    std::map<std::string, std::int32_t> max_open_events;
    // Other named lists, by key.
    std::map<std::string, std::vector<std::string>> lists;
    std::vector<CompatCollapse> collapses;
    CompatSquad squad;
    RotorAnimations rotor_animations;
};

} // namespace oe::model

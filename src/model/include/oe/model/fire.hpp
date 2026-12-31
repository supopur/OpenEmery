#pragma once
// What graphics and sound need to know about fire: the input of render::FireEffects
// and audio::FireSounds (docs/fire.md, "Logic -> graphics and sound"; D-070).
//
// These types know nothing about the simulation, a GPU or an audio device. The
// viewer fills them by hand (--fire-demo); later it translates the simulation's
// snapshot into them. Positions are world units (about 50 per metre), Z up.

#include "oe/core/math.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace oe::model {

// What burns. Graphics and sound look each type up in a table (render::fire_look,
// audio::fire_voice) so that research findings change data, not code. The kinds
// follow how real fires differ to the eye and ear, not the legal fire classes.
enum class FireType : std::uint8_t {
    Solid,      // wood, paper, furniture, buildings: orange flames, grey-brown smoke
    Plastic,    // plastics, rubber, tyres, car interiors: sooty flames, thick black smoke
    Liquid,     // petrol, diesel, oil pools: tall rolling flames, black smoke
    Gas,        // gas leaks and jets: blue-white base, roaring jet, little smoke
    Electrical, // switchgear, cables: arcs and sparks, small flames, acrid grey smoke
    Vegetation, // grass, bushes, trees: fast, many embers, light grey-white smoke
    Metal,      // magnesium and other metals: white-hot, sparks, white smoke
};
inline constexpr std::size_t kFireTypeCount = 7;

// One place where something burns. A large burning object is several emitters
// (a house: one per burning window or roof part), as the original's fire children are.
struct FireEmitter {
    std::uint32_t id = 0;  // stable while the fire burns: keeps its particles and sound
    Vec3 position;         // the base of the flames
    float radius = 50;     // horizontal extent of the burning area
    float intensity = 1;   // 0 (embers only) .. 1 (fully developed)
    float smoke = 0.5f;    // 0 (clean burning) .. 1 (thick smoke)
    FireType type = FireType::Solid;
    bool inside = false;   // burning inside a building: smoke and glow from openings, few flames
    // Burning out of an opening (a window or door of a burning room), when vent_normal is not zero:
    // `position` is the middle of the opening on the facade, vent_normal points out of the
    // building (horizontal). Flames leave through the upper part of the opening, bend upwards and
    // lick up the wall above; smoke pours from its top. `intensity` is how far the room's fire has
    // come: low values give glow and smoke only, flames come out from about a quarter.
    Vec3 vent_normal{0, 0, 0};
    float vent_width = 0;  // the opening's size
    float vent_height = 0;
    std::string effect{}; // a named particle effect at this point
    float heading = 0;    // radians

};

// Short events.
inline constexpr double kBurstLifetime = 12.0;
enum class FireEventKind : std::uint8_t {
    Explosion, // a blast: fireball, debris, shock, smoke
    Collapse,  // a burned structure falls in: dust, embers, rumble
    Flashover, // a room ignites at once: flames out of the openings
    // Reactions of a fire to an agent that does not suit it (the logic decides when):
    FlareUp,   // water on burning fat or fuel: a fireball of burning droplets and steam
    RotorDust, // one cloud per aircraft, at startup or touchdown
    AirDrop,
    Arc,       // water on live electrical equipment: a flash, sparks and a crackle
};

struct FireEvent {
    FireEventKind kind = FireEventKind::Explosion;
    Vec3 position;
    float radius = 200; // how big: an explosion's fireball, a collapse's footprint
    FireType type = FireType::Solid;
    std::uint32_t source = 0; // a new rotor burst replaces the previous one from this aircraft
    float age = 0;
};

// An extinguishing agent being applied. Graphics and sound look each kind up in a
// table (render::AgentLook, audio::FireSoundSet::agents); old mods only use water.
enum class AgentKind : std::uint8_t {
    Water,  // hose or monitor: a jet, or a spray (AgentStream::spray)
    Foam,   // foam from a branch pipe or a truck's monitor: settles as a blanket
    Powder, // dry chemical extinguisher: a white cloud
    CO2,    // carbon dioxide extinguisher: a cold white cloud that vanishes
};
inline constexpr std::size_t kAgentKindCount = 4;

struct AgentStream {
    std::uint32_t id = 0;
    AgentKind kind = AgentKind::Water;
    Vec3 nozzle;
    Vec3 target;
    float flow = 1;          // 0 .. 1
    float spray = 0;         // nozzle pattern: 0 a straight jet .. 1 a wide spray (water fog)
    bool monitor = false;    // a vehicle's water cannon or a ground monitor, not a hand line
    bool hits_fire = false;  // the target is burning: steam (water) or a cloud (powder)
    bool extinguisher = false;
    float start_width = -1, end_width = -1; // world units, negative uses the effect profile
};

// Effects a script placed in the world (OEEffect, docs/sim.md "Script effects"): looks only, they
// never burn, hurt or light anything on fire. Light is a point light, the others particles.
enum class PlacedKind : std::uint8_t { Light, Smoke, Steam, Dust, Sparks, Flames };

struct PlacedEffect {
    std::uint32_t id = 0; // stable while it lasts
    PlacedKind kind = PlacedKind::Smoke;
    Vec3 position;
    Vec3 color;          // 0 .. 1: a light's colour, or the particles' when `tinted`
    bool tinted = false; // particles: use `color` instead of the kind's own look
    float size = 50;     // world units: the particles' radius, a light's range
    float strength = 1;  // particles 0 .. 1; a light 0 .. 10
};

// Everything for one frame. Emitters and streams describe the current state;
// events are those that happened since the previous frame.
struct FireFrame {
    std::vector<FireEmitter> emitters;
    std::vector<AgentStream> streams;
    std::vector<FireEvent> events;
    struct Scan {
        std::uint32_t source;
        Vec3 position;
    };
    std::vector<Scan> scans;
    // Particle objects of the map and of scripts (clouds, fountains): effects of the game's own files.
    struct Authored {
        std::uint32_t source = 0;             // stable while it runs; starts the effect anew when it returns
        const std::string* effect = nullptr;  // file name, folded; the prototype holds it
        Vec3 position;
        float heading = 0;
    };
    std::vector<Authored> authored;
    std::vector<PlacedEffect> placed; // OEEffect, those to draw
    double simulation_time = -1; // snapshot clock for rotor dust, negative for standalone views

    void clear() {
        emitters.clear();
        streams.clear();
        events.clear();
        scans.clear();
        authored.clear();
        placed.clear();
        simulation_time = -1;
    }
};

} // namespace oe::model

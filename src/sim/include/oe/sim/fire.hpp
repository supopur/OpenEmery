#pragma once
// Fire: what burns, how fire grows, spreads and is put out (docs/fire.md).
//
// A *fire* (FireId) is one place that can burn: a fire child of an object (a
// prototype's FireChild), an object's own fire (its prototype's Material: vehicles,
// persons, small objects) or a FireObject of the map. Each fire has heat, fuel, an
// intensity while it burns, smoke, and a material that says how it burns.
//
// - Heat: a fire takes heat from burning fires near it (radiation within their
//   reach, stronger downwind, weaker through a building's wall), less what its
//   material resists; without heat it cools down. At its material's ignition heat it
//   ignites.
// - Burning: the intensity grows to full over the growth time; fuel burns at the
//   intensity; when the fuel is gone the fire is burnt out. Materials that explode
//   explode then.
// - Extinguishing: an agent (water, foam, CO2, powder) knocks the intensity down and
//   takes heat away by how well it suits the fire's class; the wrong agent does
//   little or makes it worse. Below a small intensity the fire goes out; with heat
//   left it can flare up again.
// - Damage: vehicles lose energy, persons life, from heat beyond their resistance,
//   from their own fire and from smoke; buildings burn down (burn status).
//
// Everything here is read-only: state changes are commands (commands.hpp). The
// FireSystem lives inside the Simulation and runs on its tick; every rate and
// threshold is a named parameter (FireParams), changed at run time by command.

#include "oe/core/result.hpp"
#include "oe/model/fire_data.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace oe::sim {

class World;
using model::FireClass;
using model::kFireClassCount;

// Extinguishing agents.
enum class Agent : std::uint8_t { Water, Foam, CO2, Powder, Count };
inline constexpr std::size_t kAgentCount = static_cast<std::size_t>(Agent::Count);
std::string_view agent_name(Agent a);

// Burn status of an object, values as the legacy ObjectBurnStatus.
enum class BurnStatus : std::uint8_t { Normal = 1, HalfBurned = 2, FullBurned = 4 };

// How an extinguishing action delivers its agent.
enum class ExtinguishMode : std::uint8_t {
    Hand,   // a person with an extinguisher or a hose
    Cannon, // a vehicle's or a ladder's water cannon
    Air,    // an aircraft dropping its load on a point
};

// Values a SetFireValue command changes.
enum class FireValue : std::uint8_t {
    Energy,             // object: energy (vehicles)
    MaxEnergy,          // object: maximum energy
    Life,               // object: life (persons)
    Heat,               // fire (or every fire of the object): heat, may ignite it
    Fuel,               // fire (or every fire of the object): fuel left, 0 to 1
    Class,              // fire (or every fire of the object): FireClass as a number
    Active,             // fire: may burn (FireObject::SetActive); 0 or 1
    Smoking,            // object: smokes (vehicles), 0 or 1
    SmokeLevelDuration, // object: the prototype's SmokeLevelDuration
    IgnoreEnergy,       // object: + 1 or - 1 to the count of PushIgnoreEnergy (no damage while > 0)
    BurnStatus,         // object: sets the burn status (BurnStatus as a number), e.g. back to normal
};

// --- Parameters --------------------------------------------------------------

struct AgentParams {
    float knockdown = 0; // intensity taken per unit of agent on a fire of reference size
    float cooling = 0;   // heat taken per unit, as a share of the fire's ignition heat
    float cover_time = 0; // seconds a fire stays covered (foam blanket, inert gas): it cannot grow or take heat
    std::array<float, kFireClassCount> effect{}; // per FireClass: 1 works fully, 0 not at all, < 0 makes it worse
};

// Every rate, threshold and constant of fire. Placeholder values until the
// maintainer approves those of the research session (docs/fire.md). Names, units and
// meaning: FireParams::table(); docs/fire.md lists them.
struct FireParams {
    // Spread
    float spread_scale = 1.0f;     // multiplies the heat every fire gives off to others
    float range_scale = 1.0f;      // multiplies the reach (outer radius) of every fire
    float target_extent = 0.5f;    // share of a target's inner radius taken off the distance (big targets are reached at their edge)
    float wall_factor = 0.25f;     // heat passing a building's wall (inside to outside or back)
    float wind_spread = 0.06f;     // per m/s of wind: more heat downwind, less upwind
    float wind_min_factor = 0.2f;  // upwind heat never drops below this share
    float spread_interval = 0.25f; // seconds between spread passes (heat is recomputed then)
    float grid_cell = 2048.0f;     // world units: cell of the spatial grid used by spread
    // Ignition and burning
    float ignition_scale = 1.0f;   // multiplies every material's ignition heat
    float resistance_scale = 1.0f; // multiplies every material's heat resistance
    float cooling_scale = 1.0f;    // multiplies every material's cooling
    // Share of its heat a fire that does not burn loses per second, heated or not: heat
    // levels off where gain equals loss, so a fire catches only if the heat it receives
    // is at least ignition heat × this rate (plus its resistance).
    float heat_loss_rate = 1.0f / 60.0f;
    // Upper bound of a material's heat output (maxtemp): the original's Car has 70000,
    // which would set everything near a burning car alight.
    float max_heat_output = 6000.0f;
    float burn_time_scale = 1.0f;  // multiplies every material's burn time
    float min_burn_time = 30.0f;   // seconds: shortest burn time (materials with 0 or 1 s)
    float vehicle_min_burn_time = 300.0f; // seconds: a vehicle's fire burns at least this long
    float person_burn_time = 60.0f;       // seconds: a burning person's own fire, if it is not put out
    float growth_time_scale = 1.0f; // multiplies every material's growth time
    float min_growth_time = 2.0f;   // seconds: shortest growth time
    float start_intensity = 0.15f;  // intensity of a fire when it ignites
    float out_below = 0.03f;        // a fire whose intensity drops below this goes out
    float reignite_share = 0.8f;    // an extinguished fire with heat above this share of its ignition heat flares up again
    float relight_delay = 10.0f;    // seconds after it was put out that a fire flares up again if still hot
    float burn_ignites_all = 1.0f;  // Burn() on an object: 1 ignites all its fires, 0 only the first
    float default_ignition_heat = 20000.0f; // materials missing or unknown
    float default_heat_output = 2000.0f;
    float default_burn_time = 300.0f;
    float default_growth_time = 60.0f;
    float default_cooling = 50.0f;
    // Reach of fires without radii of their own (an object's own fire)
    float object_inner_radius = 120.0f;
    float object_outer_radius = 400.0f;
    float vehicle_inner_radius = 250.0f;
    float vehicle_outer_radius = 700.0f;
    float person_inner_radius = 40.0f;
    float person_outer_radius = 150.0f;
    // Burn status
    float half_burned_at = 0.5f;   // share of an object's fuel burnt for OBS_HALFBURNED
    float full_burned_at = 0.98f;  // share burnt for OBS_FULLBURNED
    // Smoke
    float smoke_decay_time = 45.0f; // seconds for smoke to clear after a fire is out
    std::array<float, kFireClassCount> class_smoke{1.0f, 1.5f, 0.3f, 0.6f, 1.2f, 1.3f}; // smoke per intensity
    float vehicle_smoke_below = 0.5f; // a vehicle smokes below this share of its energy
    // Damage
    float vehicle_max_energy = 100.0f;
    float vehicle_heat_damage = 0.0005f; // energy per unit of heat beyond resistance
    float vehicle_burn_damage = 0.5f;    // energy per second at full fire of its own
    float person_max_life = 100.0f;
    float person_heat_damage = 0.004f;   // life per unit of heat beyond resistance
    float person_burn_damage = 5.0f;     // life per second while the person burns, at full fire
    float person_smoke_damage = 1.0f;    // life per second in smoke of strength 1
    float person_ignites = 1.0f;         // 1: persons catch fire from heat, 0: they only take damage
    // Explosions
    float explosion_heat = 20.0f;       // heat per unit of force at the centre
    float explosion_damage = 0.05f;     // energy and life per unit of force at the centre
    float explosion_min_radius = 300.0f; // world units
    float explosion_default_force = 1000.0f; // Explode() of an object whose material has no force
    // Extinguishing
    float agent_per_energy = 1.0f;  // units of agent per second for each unit of a script's "energy" (PushActionExtinguish)
    float reference_heat = 3000.0f; // heat output of a fire of reference size (agent knockdown is for this size)
    float hand_range = 450.0f;      // world units a person reaches with an extinguisher or a hose
    float cannon_range = 2500.0f;   // world units a cannon reaches
    float air_radius = 800.0f;      // world units an air drop covers
    float shock_damage = 0.5f;      // life per unit of water a person puts on a burning electrical fire
    float flare_up_heat = 0.3f;     // heat added (share of ignition heat) per unit of a wrong agent's negative effect
    std::array<AgentParams, kAgentCount> agents{{
        // Water: cools well; useless on gas, dangerous on cooking oil and metal, conducts on electrical
        {0.020f, 0.030f, 0.0f, {1.0f, 0.1f, 0.05f, -1.0f, 0.6f, -1.0f}},
        // Foam: covers liquids; fair on solids
        {0.020f, 0.010f, 20.0f, {0.8f, 1.0f, 0.1f, -0.5f, 0.2f, 0.6f}},
        // CO2: knocks down, hardly cools (flare-ups on solids)
        {0.030f, 0.001f, 5.0f, {0.3f, 0.8f, 0.5f, 0.0f, 1.0f, 0.3f}},
        // Powder (ABC): fast knock-down, little cooling
        {0.040f, 0.003f, 3.0f, {0.8f, 1.0f, 1.0f, 0.1f, 0.8f, 0.4f}},
    }};
    // Agents a legacy action uses when the script does not say
    float hand_agent = 0.0f;    // Agent as a number: persons (hose or extinguisher)
    float cannon_agent = 0.0f;  // vehicles and ladders
    float air_agent = 0.0f;     // aircraft

    struct Info {
        std::string name; // "spread_scale", "agent.water.solid"
        std::string unit;
        std::string doc;
    };
    // Every parameter, in a fixed order.
    static const std::vector<Info>& table();
    std::optional<float> get(std::string_view name) const;
    bool set(std::string_view name, float value); // false: unknown name or not finite

    // "name = value" lines (a subset of TOML: '#' comments, blank lines, and
    // [section] headers that prefix the names that follow as "section.name").
    std::string write_text() const;
    Result<std::size_t> read_text(std::string_view text); // number of values set
};

// --- Setup -------------------------------------------------------------------

struct FireSetup {
    const model::FireMaterials* materials = nullptr; // Specs/materials.xml
    // Fire part of prototypes, keyed by the prototype path in ASCII lower case.
    std::unordered_map<std::string, model::FirePrototype> prototypes;
    std::vector<model::MapFireObject> map_fires;
    FireParams params;
};

// --- Snapshot data -------------------------------------------------------------

// One burning (or smoking) fire, as graphics and sound draw it.
struct FireEmitter {
    FireId fire;
    ObjectId object; // owner, or none for a map FireObject
    Vec3 position;
    float size = 0;      // world units: the flames' radius at full intensity
    float intensity = 0; // 0 to 1
    float smoke = 0;     // 0 to 1
    FireClass fire_class = FireClass::Solid;
    bool inside = false; // inside a building
};

// How far an object has burnt, for burnt textures and models.
struct BurnAmount {
    ObjectId object;
    float amount = 0; // 0 (intact) to 1 (burnt out)
    BurnStatus status = BurnStatus::Normal;
};

namespace event {
struct Ignited {
    FireId fire;
    ObjectId object;
};
struct Extinguished {
    FireId fire;
    ObjectId object;
};
struct BurntOut {
    FireId fire;
    ObjectId object;
};
struct BurnStatusChanged {
    ObjectId object;
    BurnStatus status = BurnStatus::Normal;
};
struct Exploded {
    ObjectId object; // or none
    Vec3 position;
    float radius = 0;
    float force = 0;
};
// A building burnt down (its burn status became OBS_FULLBURNED).
struct Collapsed {
    ObjectId object;
};
// A wrong agent made a fire worse (water on cooking oil or metal).
struct FlaredUp {
    FireId fire;
    ObjectId object;
};
// A vehicle's energy reached 0.
struct Destroyed {
    ObjectId object;
};
// A person's life reached 0 from fire or smoke.
struct Injured {
    ObjectId object;
    bool smoke = false; // from smoke, else from heat or fire
};
} // namespace event

using FireEvent = std::variant<event::Ignited, event::Extinguished, event::BurntOut, event::BurnStatusChanged,
                               event::Exploded, event::Collapsed, event::FlaredUp, event::Destroyed,
                               event::Injured>;

// Cost of the last fire update.
struct FireStats {
    double ms = 0;
    double spread_ms = 0, objects_ms = 0; // parts of ms: the spread slice, damage and burn status
    std::uint32_t fires = 0, active = 0, burning = 0, spread_pairs = 0;
};

// --- The fire system -------------------------------------------------------------

class FireSystem {
  public:
    // A fire's state, for queries.
    struct FireInfo {
        FireId id;
        ObjectId object;
        std::string name;
        Vec3 position;
        FireClass fire_class = FireClass::Solid;
        std::string material;
        float heat = 0, ignition_heat = 0, heat_output = 0;
        float intensity = 0, fuel = 1, smoke = 0;
        float inner_radius = 0, outer_radius = 0;
        bool burning = false, burnt_out = false, inside = false, active = true;
    };

    FireSystem() = default;
    // Fires for every object of the world with a fire prototype, and the map's fires.
    void build(const World& world, FireSetup setup);
    // Adds the fires of an object created after build() (spawned).
    void add_object(const World& world, ObjectId id);

    // One tick of dt seconds. Fires of objects that no longer exist are dropped.
    void update(const World& world, float dt, std::vector<FireEvent>& events);

    // State changes (called by the simulation for commands).
    void ignite(const World& world, ObjectId object, FireId fire, float heat, std::vector<FireEvent>& events);
    void stop_burning(ObjectId object, FireId fire, std::vector<FireEvent>& events);
    // Puts `amount` units of `agent` on the object's burning fires (or one fire);
    // `at` (if given) weighs fires near it. Returns the intensity knocked down.
    float extinguish(ObjectId object, FireId fire, Agent agent, float amount, const Vec3* at, ObjectId by,
                     std::vector<FireEvent>& events);
    // Puts agent on every fire within `radius` of `at` (air drops).
    void extinguish_area(Vec3 at, float radius, Agent agent, float amount, std::vector<FireEvent>& events);
    void explode(const World& world, ObjectId object, float force, std::vector<FireEvent>& events);
    void explode_at(Vec3 at, float force, float radius, ObjectId source, std::vector<FireEvent>& events);
    bool set_value(const World& world, ObjectId object, FireId fire, FireValue what, float value,
                   std::vector<FireEvent>& events);
    void set_wind(Vec3 direction, float speed);
    bool set_param(std::string_view name, float value) { return params_.set(name, value); }
    void extinguish_all(std::vector<FireEvent>& events);

    // Queries.
    const FireParams& params() const { return params_; }
    Vec3 wind_direction() const { return wind_dir_; }
    float wind_speed() const { return wind_speed_; }
    const FireStats& stats() const { return stats_; }
    std::size_t size() const { return ids_.size(); }

    bool has_fire(ObjectId object) const; // the object can burn
    bool is_burning(ObjectId object) const;
    // Put out but still hot enough to flare up again: needs more cooling.
    bool is_smouldering(ObjectId object) const;
    bool is_burning_inside(ObjectId object) const;
    bool is_burning_outside(ObjectId object) const;
    bool is_completely_burning(ObjectId object) const; // every fire of the object burns
    BurnStatus burn_status(ObjectId object) const;
    float burn_amount(ObjectId object) const; // 0 to 1
    std::size_t num_fire_children(ObjectId object) const;
    std::size_t num_active_fire_children(ObjectId object) const; // burning
    FireId fire_child(ObjectId object, std::size_t index) const;
    FireId fire_child(ObjectId object, std::string_view name) const;
    FireId own_fire(ObjectId object) const; // the object's own fire (its prototype's Material), if any
    std::optional<FireInfo> fire(FireId id) const;
    FireId map_fire(std::string_view name) const; // a map FireObject by name (ASCII case ignored)
    std::vector<FireId> map_fires() const;
    std::size_t num_burning_objects() const;
    void burning_objects(std::vector<ObjectId>& out) const;

    float energy(ObjectId object) const;
    float max_energy(ObjectId object) const;
    float life(ObjectId object) const;
    bool is_smoking(ObjectId object) const;
    float smoke_level_duration(ObjectId object) const;
    float heat(ObjectId object) const;      // highest heat of the object's fires
    float smoke_at(Vec3 p) const;           // smoke strength at a point (from the last spread pass)
    float intensity(ObjectId object) const; // highest intensity of the object's fires
    float fuel(ObjectId object) const;      // mean fuel left
    FireClass fire_class(ObjectId object) const;
    bool exploded(ObjectId object) const;

    // Snapshot data: burning or smoking fires, and objects that have burnt.
    void write_emitters(std::vector<FireEmitter>& out) const;
    void write_burn_amounts(std::vector<BurnAmount>& out) const;

  private:
    static constexpr std::uint32_t kNone = 0xffffffffu;
    enum Flag : std::uint8_t {
        kBurning = 1,
        kBurntOut = 2,
        kInside = 4,
        kDisabled = 8,   // FireObject::SetActive(false)
        kListed = 16,    // in the active list
        kOwnFire = 32,   // the object's own fire, not a fire child
        kMovable = 64,   // owner moves: position recomputed
    };
    struct Material {
        std::string name;
        float ignition_heat, heat_output, burn_time, growth_time, cooling, heat_resistance, force, force_radius;
        bool explodes;
        FireClass fire_class;
    };
    struct ObjectFire {
        ObjectId id;
        ObjectKind kind = ObjectKind::Object;
        FireId own;                   // its own fire (prototype Material), if any
        std::vector<FireId> children; // fire children, in prototype order
        float energy = 0, max_energy = 0, life = 0, max_life = 0;
        float smoke_level_duration = 0;
        float burnt = 0; // share of its fuel burnt (never decreases, except a restore)
        std::int32_t ignore_energy = 0;
        BurnStatus status = BurnStatus::Normal;
        bool exploded = false, destroyed = false, injured = false, smoking = false, collapses = false;
        bool touched = false; // in touched_
    };

    std::uint32_t material_index(const std::string& name);
    std::uint32_t add_fire(ObjectId owner, const std::string& name, Vec3 local, Vec3 world, float inner,
                           float outer, std::uint32_t material, bool inside, std::uint8_t flags);
    void add_object_fires(const World& world, std::uint32_t slot);
    std::uint32_t index_of(FireId id) const;
    ObjectFire* object(ObjectId id);
    const ObjectFire* object(ObjectId id) const;
    template <class Fn> void for_fires(ObjectId object, FireId fire, Fn&& fn); // every fire of the object, or the one
    template <class Fn> void visit_fires(ObjectId object, Fn&& fn) const;
    template <class Fn> bool any_fire(ObjectId object, Fn&& fn) const;
    void list(std::uint32_t i);
    void touch(ObjectFire& o);
    void remove_dead(const World& world);
    void rebuild_cells(const World& world);
    void start_burning(std::uint32_t i, std::vector<FireEvent>& events);
    void put_out(std::uint32_t i, std::vector<FireEvent>& events);
    void burn_out(std::uint32_t i, std::vector<FireEvent>& events);
    // One slice of the spread pass: the burning fires whose index falls in this tick's
    // share. A whole pass takes spread_interval; its heat counts once it is complete.
    void spread(const World& world, float dt);
    void update_objects(const World& world, float dt, std::vector<FireEvent>& events);
    void update_status(ObjectFire& o, std::vector<FireEvent>& events);
    float effective_burn_time(std::uint32_t i) const;
    float effective_growth_time(std::uint32_t i) const;
    float ignition_of(std::uint32_t i) const;
    float output_of(std::uint32_t i) const; // heat given off per second at full intensity

    FireParams params_;
    const model::FireMaterials* source_materials_ = nullptr;
    std::unordered_map<std::string, model::FirePrototype> prototypes_;
    std::vector<Material> materials_;
    std::unordered_map<std::string, std::uint32_t> material_by_name_; // lower case

    // Fires, in flat arrays by index (swap-removed).
    std::vector<FireId> ids_;
    std::vector<ObjectId> owners_;
    std::vector<std::string> names_;
    std::vector<Vec3> local_, pos_;
    std::vector<float> inner_, outer_;
    std::vector<std::uint32_t> material_;
    std::vector<FireClass> class_;
    std::vector<std::uint8_t> flags_;
    std::vector<float> heat_, intensity_, fuel_, smoke_, cover_, received_, smoke_in_, relight_;
    std::unordered_map<FireId, std::uint32_t> index_;
    std::uint32_t next_fire_ = 1;

    std::vector<std::uint32_t> active_; // fires burning, heated, smoking or covered
    std::vector<ObjectFire> objects_;
    std::unordered_map<ObjectId, std::uint32_t> object_index_;

    // Spread: fires sorted by grid cell. Fires that stay put are sorted once (again
    // after fires are added or removed); fires that move at every spread pass.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> static_cells_, moving_cells_;
    bool static_dirty_ = true;
    float cells_size_ = 0;
    std::vector<std::uint32_t> heated_; // fires that received heat or smoke in the last pass
    // The pass being built, spread over the ticks of one spread_interval.
    std::vector<float> received_next_, smoke_next_;
    std::vector<std::uint32_t> heated_next_;
    std::uint32_t spread_phase_ = 0, spread_slices_ = 1, pairs_next_ = 0;
    std::vector<ObjectId> touched_;     // objects with something going on (damage, status)
    std::vector<ObjectId> pending_explosions_;
    std::vector<std::uint32_t> scratch_;
    std::vector<float> weights_;
    float max_inner_ = 0;

    Vec3 wind_dir_{1, 0, 0};
    float wind_speed_ = 0;
    FireStats stats_;
};

} // namespace oe::sim

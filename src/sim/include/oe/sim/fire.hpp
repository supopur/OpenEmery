#pragma once
// Fire: physical combustion, spread, smoke, damage and extinguishing (docs/fire.md).
//
// A *fire* (FireId) is one place that can burn: a fire child of an object (a
// prototype's FireChild), an object's own fire (its prototype's Material: vehicles,
// persons, small objects) or a FireObject of the map. Each fire belongs to a
// FireCategory (giving peak MW, time to peak, fuel MJ, critical flux, ignition energy,
// knockdown/overhaul times, soot yield and toxicity), scaled relative to the base
// game's Specs/materials.xml for mods.
//
// Everything here is read-only: state changes are commands (commands.hpp). The
// FireSystem lives inside the Simulation and runs on its tick; every rate and
// threshold is a named parameter (FireParams), changed at run time by command.

#include "oe/core/result.hpp"
#include "oe/model/fire_data.hpp"
#include "oe/sim/damage_event.hpp"
#include "oe/sim/ids.hpp"
#include "oe/sim/vec.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace oe::sim {

class PersonSystem;
class World;
class Weather;
using model::FireCategory;
using model::FireClass;
using model::kFireCategoryCount;
using model::kFireClassCount;

// Extinguishing agents (docs/fire-research.md, "Agents against classes").
enum class Agent : std::uint8_t {
    WaterJet,
    WaterSpray,
    FoamA,
    FoamB,
    CO2,
    Powder,
    PowderD,
    WetChemical,
    Count
};
inline constexpr std::size_t kAgentCount = static_cast<std::size_t>(Agent::Count);
std::string_view agent_name(Agent a);
std::optional<Agent> parse_agent(std::string_view name);

// Burn status of an object, values as the legacy ObjectBurnStatus.
enum class BurnStatus : std::uint8_t { Normal = 1, HalfBurned = 2, FullBurned = 4 };

// How an extinguishing action delivers its agent.
enum class ExtinguishMode : std::uint8_t {
    Hand,   // a person with an extinguisher or a hose
    Cannon, // a vehicle's or a ladder's water cannon
    Air,    // an aircraft dropping its load on a point
};

// Cause of a person's injury or endangerment.
enum class InjuryCause : std::uint8_t { Heat, Smoke, Shock, Blast };
std::string_view injury_cause_name(InjuryCause c);

// Values a SetFireValue command changes.
enum class FireValue : std::uint8_t {
    Energy,             // object: energy (vehicles)
    MaxEnergy,          // object: maximum energy
    Life,               // object: life (persons)
    Temperature,        // fire (or every fire of the object): temperature on script scale (0..maxtemp)
    Fuel,               // fire (or every fire of the object): fuel left, 0 to 1
    Class,              // fire (or every fire of the object): declared FireClass (0..5), or <0 to clear
    Active,             // fire: may burn (FireObject::SetActive); 0 or 1
    Smoking,            // object: smokes (vehicles), 0 or 1
    SmokeLevelDuration, // object: the prototype's SmokeLevelDuration
    IgnoreEnergy,       // object: + 1 or - 1 to the count of PushIgnoreEnergy (no damage while > 0)
    BurnStatus,         // object: sets the burn status (BurnStatus as a number), e.g. back to normal
    HeatRelease,        // fire (or every fire of the object): heat release rate Q in MW
    Live,               // fire (or every fire of the object): powered electrics or open gas valve, 0 or 1
    Category,           // fire (or every fire of the object): FireCategory as a number
    ClearReceivedEnergies, // object: a person's heat dose and smoke fed back to 0 (Person::ClearReceivedEnergies)
    Large,              // select the large effects of a burning fire point
    DestroyVehicle,
    DamageVehicle,
};

// --- Parameters --------------------------------------------------------------

struct CategoryParams {
    FireClass fire_class = FireClass::Solid;
    float peak_mw = 0.5f;         // peak heat release rate (MW)
    float time_to_peak_s = 180.0f; // real-world t^2 growth time to peak (s)
    float fuel_mj = 200.0f;       // total real-world fuel load (MJ)
    float critical_flux = 12.5f;  // minimum flux for ignition dose accumulation (kW/m^2)
    float ignition_energy = 800.0f; // absorbed dose above critical flux to ignite (kJ/m^2)
    float knockdown_time_s = 20.0f; // knockdown time constant (s)
    float overhaul_time_s = 60.0f;  // overhaul cooling time constant (s)
    float soot_yield = 0.015f;    // g soot per g fuel burnt
    float toxicity = 0.5f;        // smoke toxicity factor for ISO 13571 FED
};

struct AgentParams {
    float cools = 1.0f; // 1: water/foam/wet-chemical cool residual heat and wet surfaces; 0: non-cooling
    std::array<float, kFireClassCount> power{}; // suppression power (MW per L/s or kg/s) by FireClass
};

// Every rate, threshold and constant of fire. Names, units and meaning:
// FireParams::table(); docs/fire.md lists them.
struct FireParams {
    // Scale and approved time scales (D-033)
    float metres_per_unit = 0.016f;           // 1 world unit in metres
    float fire_growth_time_scale = 1.5f;      // ignition, t^2 growth, spread, BLEVE countdown
    float fire_burnout_time_scale = 3.0f;     // fuel consumption rate
    float fire_extinguish_time_scale = 1.0f;  // suppression and overhaul speed
    float mod_ratio_min = 0.25f;              // lower clamp for mod/base material attribute ratio
    float mod_ratio_max = 4.0f;               // upper clamp for mod/base material attribute ratio
    float fireproof_combustion = 1000000.0f;  // materials at or above this combustion never ignite from heat
    float fireproof_heat_resistance = 99999.0f; // combined with >=999999 combustion (e.g. Train)
    // Spread and radiation
    float radiated_fraction = 0.3f;           // share of Q radiated: q = 0.3 * Q_kW / (4*pi*r^2)
    float flame_contact_flux = 60.0f;         // kW/m^2 when flames touch a target
    float min_flux = 0.5f;                    // kW/m^2 cutoff setting the radiation search radius
    float target_extent = 0.5f;               // share of target inner radius subtracted from distance
    float wall_factor = 0.35f;                // flux/smoke attenuation across a building wall
    float wind_spread = 0.03f;                // per km/h of wind: 1 + 0.03 * wind_kmh * cos(theta)
    float wind_min_factor = 0.2f;             // upwind floor
    float spread_interval = 0.25f;            // seconds between complete spread passes
    // Rain slows fires outdoors only (docs/fire.md "Rain"): vehicles, trees, other things in the open and
    // the roof of a burning building. Fire inside a building's rooms and fire on a person are not slowed.
    float rain_spread_slow = 0.7f;            // share of heat flux an outdoor target loses when fully wet
    float rain_growth_slow = 0.6f;            // share of t^2 growth an outdoor fire loses when fully wet
    float rain_direct_share = 0.8f;           // share of the rain intensity that wets things in the open at once
    float grid_cell = 2048.0f;                // world units: spatial grid cell size
    // Smoke and visibility
    float heat_of_combustion = 20.0f;         // kJ/g (Delta H) for soot g/s = soot_yield * Q_kW / Delta H
    float smoke_extinction_per_soot = 8.7f;   // m^2/g: K = 8.7 * soot_density
    float smoke_dilution_inside = 25.0f;      // m^3/s baseline indoor dilution volume flow
    float smoke_dilution_outside = 40.0f;     // m^3/s baseline outdoor plume dilution flow
    float smoke_plume_spread = 4.0f;          // outdoor plume dilution growth per m^2 distance
    float smoke_inside_spread = 0.5f;         // indoor dilution growth per m^2 distance
    float smoke_min_toxic_k = 0.05f;          // cutoff setting the person smoke search radius
    float smoke_emitter_full_soot = 40.0f;    // g/s soot mapped to emitter smoke = 1.0
    float smoke_decay_time = 45.0f;           // seconds for lingering smoke to clear after put out
    float vehicle_smoke_below = 0.5f;         // a vehicle smokes below this share of max energy
    // Ignition, growth and burnout
    float ignition_dose_half_life = 60.0f;    // seconds for ignition dose decay below critical flux
    float wetted_no_ignition_time = 60.0f;    // seconds a wetted place cannot ignite
    float cool_litres = 20.0f;                // litres of cooling (PushActionCool) per e-fold of gathered ignition dose
    float start_q_fraction = 0.01f;           // initial Q/peak on ignition (1%)
    float decay_fuel_fraction = 0.30f;        // fuel share below which Q decays linearly with fuel
    float burnt_out_fuel_fraction = 0.02f;    // fuel share at which fire burns out cleanly
    float burn_ignites_all = 1.0f;            // Burn() on object: 1 ignites all fires, 0 only first
    float default_heat_output = 2000.0f;      // fallback script maxtemp when material is unknown
    float object_inner_radius = 120.0f;       // fallback flame radius for own fire (world units)
    float object_outer_radius = 400.0f;
    float vehicle_inner_radius = 100.0f;
    float vehicle_outer_radius = 700.0f;
    float person_inner_radius = 40.0f;
    float person_outer_radius = 150.0f;
    float half_burned_at = 0.5f;              // burnt share for OBS_HALFBURNED
    float full_burned_at = 0.995f;            // burnt share for OBS_FULLBURNED
    // Extinguishing and overhaul
    float agents_enabled = 1.0f;              // 0: off (every agent works as water on class A, no hazards); 1: on (where content declares a class)
    float critical_fraction = 0.3f;           // S < 0.3*Q only slows growth; above knocks down
    float knockdown_below_fraction = 0.005f;  // Q/peak below this during suppression -> knocked down
    float reignite_residual_heat = 0.3f;      // re-ignites if residual > 0.3 after reignite_delay without cooling
    float reignite_delay = 30.0f;             // seconds without cooling before hot residual re-ignites
    float reignite_peak_fraction = 0.2f;      // Q/peak on re-ignition (20%)
    float residual_cooldown_time = 300.0f;    // natural residual heat decay half-life (s)
    float foam_blanket_time = 900.0f;         // max Class B foam blanket duration (15 min)
    float foam_blanket_per_litre = 4.5f;      // blanket seconds built per L of Class B foam
    float hand_range = 450.0f;                // world units a person reaches with extinguisher/hose
    float cannon_range = 2500.0f;             // world units a monitor/cannon reaches
    float air_radius = 800.0f;                // world units an air drop covers
    float air_drop_litres = 1500.0f;          // default litres dropped by PushActionAirExtinguish
    float legacy_flow_per_energy = 3.333f / 20.0f; // L/s per legacy PushActionExtinguish energy unit
    float legacy_cannon_flow = 33.33f;        // L/s at legacy cannon value 0.25 (or 25)
    float hand_agent = 1.0f;                  // Agent for legacy hand actions (WaterSpray)
    float cannon_agent = 0.0f;                // Agent for legacy cannon actions (WaterJet)
    float air_agent = 1.0f;                   // Agent for legacy air drops (WaterSpray)
    // Wrong-agent hazards, gas and BLEVE
    float fryer_fireball_radius_m = 4.0f;     // fireball radius on water/foam on cooking oil (m)
    float fryer_fireball_duration = 2.0f;     // s
    float fryer_fireball_flux = 100.0f;       // kW/m^2
    float metal_flare_fraction = 0.5f;        // +50% Q on water/foam on metal
    float metal_blast_interval = 5.0f;        // s of water/foam on metal before small hydrogen blast
    float metal_blast_force = 500.0f;
    float metal_blast_radius_m = 2.0f;        // m
    float liquid_spread_rate = 0.02f;         // area growth per second of WaterJet (+20% per 10 s)
    float liquid_spread_ref_flow = 3.333f;    // L/s reference flow converting burst amount to seconds
    float shock_distance_jet = 10.0f;         // m: VDE 0132 unknown voltage jet shock distance
    float shock_distance_spray = 5.0f;        // m: VDE 0132 unknown voltage spray shock distance
    float shock_damage_per_litre = 25.0f;     // person life lost per L inside shock distance
    float co2_indoor_fed_per_kg = 0.04f;      // FED added to unmasked user per kg CO2 discharged indoors (0.2 / 5 kg)
    float gas_cloud_delay = 20.0f;            // s before unburnt gas cloud explodes if live flame put out
    float gas_valve_close_time = 5.0f;        // s for gas flame to burn out after valve closes
    float bleve_time_100l = 240.0f;           // s real flame impingement to BLEVE (divided by growth scale)
    float bleve_cool_flow = 1.667f;           // L/s (~100 L/min) cooling stops/reverses BLEVE
    float bleve_impingement_flux = 20.0f;     // kW/m^2 external flux counting as flame impingement
    float bleve_default_mass_kg = 11.0f;      // default LPG mass for fireball diameter/duration
    float bleve_fireball_k_diam = 5.8f;       // diameter = 5.8 * M^(1/3) m
    float bleve_fireball_k_dur = 0.45f;       // duration = 0.45 * M^(1/3) s
    float bleve_fireball_flux = 100.0f;       // kW/m^2
    // Persons (ISO 13571 smoke FED + SFPE heat dose)
    float person_max_life = 100.0f;
    float person_heat_dose_threshold = 1.5f;  // kW/m^2 below which no thermal dose accumulates
    float person_heat_burn_dose = 290.0f;     // fallback burn dose (TDU) if material lacks heatres
    float person_heat_flee_fraction = 0.3f;   // Endangered pain threshold (fraction of burn dose)
    float person_heat_recovery_half_life = 30.0f; // s cooling below threshold
    float person_burn_flux = 60.0f;           // kW/m^2 heat flux on a person whose clothes burn
    float person_smoke_fed_per_min = 0.22f;   // FED/min per (K * toxicity)
    float person_smoke_cough_fed = 0.3f;      // Endangered cough threshold (FED)
    float person_smoke_collapse_fed = 1.0f;   // Injured collapse threshold (FED)
    float person_smoke_recovery_half_life = 300.0f; // s recovery in clean air
    float mask_heatres = 800.0f;              // heatres >= this counts as wearing a breathing mask (FED rate 0)
    float person_ignites = 0.0f;              // 1: persons catch fire from external heat; 0: dose only
    // Vehicles and explosions
    float vehicle_max_energy = 100.0f;
    float explosion_heat = 2.0f;              // ignition dose kJ/m^2 at centre per unit of force
    float explosion_damage = 0.05f;           // energy (vehicles) and life (persons) at centre per unit of force
    float explosion_min_radius = 300.0f;      // world units
    float explosion_default_force = 1000.0f;  // Explode() when material has force 0

    // Per-category parameters (research table, real-world before time scaling).
    // Gaps filled with clearly marked logic placeholders (Person, Explosion, Gas/Fryer critical flux).
    std::array<CategoryParams, kFireCategoryCount> categories{{
        // Standard
        {FireClass::Solid, 0.5f, 180.0f, 200.0f, 12.5f, 800.0f, 20.0f, 60.0f, 0.015f, 0.5f},
        // Room (interior child)
        {FireClass::Solid, 7.5f, 300.0f, 12000.0f, 12.5f, 300.0f, 30.0f, 60.0f, 0.10f, 1.5f},
        // Building (exterior child)
        {FireClass::Solid, 10.0f, 600.0f, 20000.0f, 12.5f, 1500.0f, 45.0f, 120.0f, 0.03f, 1.0f},
        // Car
        {FireClass::Solid, 5.0f, 360.0f, 5000.0f, 15.0f, 1500.0f, 45.0f, 180.0f, 0.10f, 1.5f},
        // Lorry
        {FireClass::Solid, 25.0f, 720.0f, 40000.0f, 15.0f, 2000.0f, 60.0f, 240.0f, 0.10f, 1.5f},
        // Tree (conifer)
        {FireClass::Solid, 10.0f, 30.0f, 2500.0f, 10.0f, 600.0f, 20.0f, 60.0f, 0.015f, 0.5f},
        // Bush / hedge
        {FireClass::Solid, 2.0f, 60.0f, 600.0f, 10.0f, 400.0f, 15.0f, 30.0f, 0.015f, 0.5f},
        // Grass
        {FireClass::Solid, 0.2f, 5.0f, 7.0f, 10.0f, 50.0f, 5.0f, 0.0f, 0.015f, 0.5f},
        // Petrol (20 m^2 thin spill placeholder: 8 MW, 320 MJ)
        {FireClass::Liquid, 8.0f, 3.0f, 320.0f, 5.0f, 10.0f, 10.0f, 0.0f, 0.04f, 1.0f},
        // Oil / diesel pool
        {FireClass::Liquid, 1.5f, 30.0f, 360.0f, 20.0f, 500.0f, 15.0f, 30.0f, 0.10f, 1.0f},
        // Gas leak flame (critical flux / ignition energy: logic placeholder)
        {FireClass::Gas, 1.5f, 1.0f, 500.0f, 15.0f, 300.0f, 5.0f, 0.0f, 0.005f, 0.2f},
        // Electrical cabinet
        {FireClass::Electrical, 0.5f, 180.0f, 300.0f, 15.0f, 1000.0f, 20.0f, 60.0f, 0.17f, 2.0f},
        // Fryer (critical flux / ignition energy: logic placeholder)
        {FireClass::CookingOil, 1.0f, 30.0f, 600.0f, 20.0f, 500.0f, 10.0f, 120.0f, 0.10f, 1.0f},
        // Metal (magnesium)
        {FireClass::Metal, 1.0f, 60.0f, 500.0f, 30.0f, 3000.0f, 30.0f, 120.0f, 0.0f, 1.0f},
        // Tyres
        {FireClass::Solid, 1.0f, 180.0f, 1000.0f, 15.0f, 1500.0f, 60.0f, 240.0f, 0.16f, 1.5f},
        // Plastic
        {FireClass::Solid, 0.5f, 120.0f, 200.0f, 15.0f, 1000.0f, 20.0f, 60.0f, 0.16f, 1.5f},
        // Explosion (logic placeholder)
        {FireClass::Solid, 2.0f, 1.0f, 5.0f, 15.0f, 200.0f, 5.0f, 0.0f, 0.05f, 1.0f},
        // Person (logic placeholder)
        {FireClass::Solid, 0.2f, 10.0f, 30.0f, 15.0f, 290.0f, 5.0f, 0.0f, 0.05f, 1.0f},
    }};

    // Per-agent suppression power (MW per L/s or kg/s) by FireClass: {Solid, Liquid, Gas, Metal, Electrical, CookingOil}.
    std::array<AgentParams, kAgentCount> agents{{
        // WaterJet: cools; fails on declared Electrical & CookingOil, Liquid spreads, Metal hydrogen blast, CookingOil fireball
        {1.0f, {0.9f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}},
        // WaterSpray: cools; fails on petrol/Electrical/CookingOil (Liquid 0.5 heavy oil)
        {1.0f, {1.6f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f}},
        // FoamA: class A wetting agent
        {1.0f, {2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}},
        // FoamB: class B AFFF / fluorine-free blanket
        {1.0f, {1.6f, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f}},
        // CO2: non-cooling gas
        {0.0f, {3.0f, 15.0f, 15.0f, 0.0f, 15.0f, 0.0f}},
        // Powder (ABC): non-cooling
        {0.0f, {6.0f, 30.0f, 30.0f, 0.0f, 20.0f, 0.0f}},
        // PowderD: class D metal powder / dry sand
        {0.0f, {0.0f, 2.0f, 0.0f, 10.0f, 0.0f, 0.0f}},
        // WetChemical: class F cooking oil
        {1.0f, {1.6f, 0.5f, 0.0f, 0.0f, 0.0f, 8.0f}},
    }};

    struct Info {
        std::string name; // "fire_growth_time_scale", "agent.water_jet.solid", "cat.room.peak_mw"
        std::string unit;
        std::string doc;
    };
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
    const model::FireMaterials* materials = nullptr;      // active Specs/materials.xml (base or mod)
    const model::FireMaterials* base_materials = nullptr; // base game's Specs/materials.xml for mod ratios
    // Fire part of prototypes, keyed by the prototype path in ASCII lower case.
    std::unordered_map<std::string, model::FirePrototype> prototypes;
    std::vector<model::MapFireObject> map_fires;
    FireParams params;
    bool original = false; // game sessions select the mode, standalone physical experiments keep SI units
};

// --- Snapshot data -------------------------------------------------------------

// One burning (or smoking) fire, as graphics and sound draw it.
struct FireEmitter {
    FireId fire;
    ObjectId object; // owner, or none for a map FireObject
    Vec3 position;
    float size = 0;         // world units: the flames' radius at full intensity
    float intensity = 0;    // 0 to 1 (Q / peak)
    float smoke = 0;        // 0 to 1 (from soot rate)
    float heat_release = 0; // MW
    FireClass fire_class = FireClass::Solid;
    FireCategory category = FireCategory::Standard;
    bool inside = false; // inside a building
    std::uint32_t effect_index = 0; // 1-based child or map fire, zero for the object itself
    bool large = false;
    bool operator==(const FireEmitter&) const = default;
};

// Agent being delivered this tick (a hose, an extinguisher, a cannon), for drawing the jet
// and playing its sound. One per deliverer, none while nothing comes out.
struct AgentJet {
    ObjectId source;         // the person or vehicle delivering
    Vec3 nozzle;             // where it leaves
    Vec3 target;             // where it lands
    Agent agent = Agent::WaterJet;
    ExtinguishMode mode = ExtinguishMode::Hand;
    float flow = 0;          // litres (or kg) per second
    bool hits_fire = false;  // the target burns now
    std::optional<float> cone_degrees; // adjustable native nozzle
    bool extinguisher = false;
    float start_width = -1, end_width = -1;
    bool operator==(const AgentJet&) const = default;
};

// How far an object has burnt, for burnt textures and models.
struct BurnAmount {
    ObjectId object;
    float amount = 0; // 0 (intact) to 1 (burnt out)
    BurnStatus status = BurnStatus::Normal;
    bool operator==(const BurnAmount&) const = default;
};

// An unburning fire being heated toward ignition (debug overlay / snapshots).
struct IgnitionProgress {
    FireId fire;
    ObjectId object;
    Vec3 position;
    float dose = 0; // ignition_dose / ignition_energy (0..1)
    bool operator==(const IgnitionProgress&) const = default;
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
struct RotorDust {
    ObjectId aircraft;
    Vec3 position;
    double time;
};
struct AirDrop { Vec3 position; };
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
// An inside fire reached peak heat release (flashover).
struct Flashover {
    FireId fire;
    ObjectId object;
};
// A wrong agent made a fire worse (fryer fireball, metal flare, oil spread, shock).
struct FlaredUp {
    FireId fire;
    ObjectId object;
};
// A vehicle was destroyed by damage or an explicit command.
struct Destroyed {
    ObjectId object;
};
// A person's heat or smoke dose crossed the endangered threshold (0.3).
struct Endangered {
    ObjectId object;
    InjuryCause cause = InjuryCause::Heat;
};
// A person was injured or collapsed from heat, smoke, electric shock or blast.
struct Injured {
    ObjectId object;
    InjuryCause cause = InjuryCause::Heat;
};
} // namespace event

using FireEvent = std::variant<event::Ignited, event::Extinguished, event::BurntOut, event::BurnStatusChanged,
                               event::Exploded, event::Collapsed, event::Flashover, event::FlaredUp,
                               event::Destroyed, event::Endangered, event::Injured, event::DamageDone>;

// Cost of the last fire update.
struct FireStats {
    double ms = 0;
    double spread_ms = 0, objects_ms = 0;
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
        std::optional<FireClass> declared_class; // set only when content or script opted in
        FireCategory category = FireCategory::Standard;
        std::string material;
        float heat_release = 0, peak = 0;           // MW
        float fuel = 1, fuel_mj = 0, start_fuel_mj = 0;
        float ignition_dose = 0, ignition_energy = 0; // kJ/m^2
        float residual_heat = 0;                    // 0..1
        float temperature = 0, max_temperature = 0; // script scale (Q/peak * maxtemp)
        float intensity = 0, smoke = 0;             // 0..1
        float inner_radius = 0, outer_radius = 0;
        bool burning = false, burnt_out = false, inside = false, active = true, live = false;
        bool operator==(const FireInfo&) const = default;
    };

    FireSystem() = default;
    // Whether lost vehicle energy is noted (event::DamageDone), and who is damaging it now.
    void set_damage_report(bool on) { report_ = on; }
    DamageSource& damage_source() { return source_; }
    // Hooks (hooks.hpp): how much may be taken of a person or a vehicle, and whether an object
    // that does not burn yet may catch fire.
    using IgniteGate = std::function<bool(ObjectId)>;
    void set_damage_gate(DamageGate gate) { damage_gate_ = std::move(gate); }
    void set_ignite_gate(IgniteGate gate) { ignite_gate_ = std::move(gate); }
    // A hook refused the collapse of a person the fire brought down: they stand again, weak.
    void stand_up(ObjectId person);
    // What last took life from a person: its cause, who and where.
    DamageSource harm(ObjectId person) const;
    // Fires for every object of the world with a fire prototype, and the map's fires.
    void build(const World& world, FireSetup setup);
    // Adds the fires of an object created after build() (spawned).
    void add_object(const World& world, ObjectId id);
    // Rebind an existing person's or vehicle's own point, not its attached fires.
    void change_body_material(ObjectId id, const std::string& prototype);
    // A prototype that was not in FireSetup (keyed like it); kept if there is one already.
    void add_prototype(std::string key, model::FirePrototype prototype) {
        prototypes_.try_emplace(std::move(key), std::move(prototype));
    }

    // One tick of dt seconds. Fires of objects that no longer exist are dropped.
    void update(const World& world, const PersonSystem& persons, float dt, std::vector<FireEvent>& events);
    // Level of detail: gives every fire that is active now its step period (ticks between its
    // steps; 1 = every tick) from where it is. Fires that become active later start at 1 and are
    // set at the next call. Unset: all 1.
    struct LodStep {
        std::uint32_t period = 1;  // ticks between the fire's steps
        bool far = false;          // its spread is sent once in `far_cycles` passes (kept between)
    };
    void set_lod(const std::function<LodStep(Vec3)>& step_of, std::uint32_t far_cycles);

    // State changes (called by the simulation for commands).
    void ignite(const World& world, ObjectId object, FireId fire, float heat, std::vector<FireEvent>& events);
    void stop_burning(ObjectId object, FireId fire, std::vector<FireEvent>& events);
    // Puts `amount` litres/kg of `agent` on the object's burning fires (or one fire);
    // `at` (if given) weighs fires near it. Returns suppression energy (MJ) delivered.
    float extinguish(ObjectId object, FireId fire, Agent agent, float amount, const Vec3* at, ObjectId by,
                     std::vector<FireEvent>& events);
    // Puts agent on every fire within `radius` of `at` (air drops).
    // Cools an object that does not burn (legacy PushActionCool): with a cooling agent its places
    // gather no ignition dose for wetted_no_ignition_time and lose what they gathered (one e-fold
    // per cool_litres); burning, smouldering or hot places get the agent as with extinguish().
    // Returns the MW delivered to burning places.
    float cool(ObjectId object, FireId fire, Agent agent, float amount, const Vec3* at, ObjectId by,
               std::vector<FireEvent>& events);
    void extinguish_area(Vec3 at, float radius, Agent agent, float amount, std::vector<FireEvent>& events);
    // Mission scripts may change the world. Ask outside the fire and movement loops.
    // A caller tracking a single charge receives only damage caused by that
    // charge, even if other explosions happen during the same fixed step.
    struct BlastDamage {
        std::vector<ObjectId> fires, injured;
    };
    void watch_blast(ObjectId charge) { watched_blasts_.try_emplace(charge); }
    const BlastDamage* blast_damage(ObjectId charge) const {
        const auto it = watched_blasts_.find(charge);
        return it == watched_blasts_.end() ? nullptr : &it->second;
    }
    void forget_blast(ObjectId charge) { watched_blasts_.erase(charge); }

    void defer_explosions(bool enabled) { defer_explosions_ = enabled; }
    void resolve_explosions(const World& world, std::vector<FireEvent>& events,
                            const std::function<bool(ObjectId)>& allow);
    void explode(const World& world, ObjectId object, float force, std::vector<FireEvent>& events);
    void explode_at(Vec3 at, float force, float radius, ObjectId source, std::vector<FireEvent>& events);
    bool set_value(const World& world, ObjectId object, FireId fire, FireValue what, float value,
                   std::vector<FireEvent>& events);
    bool set_material(ObjectId object, FireId fire, const std::string& name);
    // Takes `amount` energy from a vehicle (shots; docs/sim.md "Violence"): nothing while it
    // ignores energy (PushIgnoreEnergy) or is destroyed; at 0 it is destroyed. False if the
    // object has no energy.
    bool damage_energy(ObjectId object, float amount, std::vector<FireEvent>& events);
    bool set_position(FireId id, Vec3 position);
    void relocate(const World& world, ObjectId object);
    void set_wind(Vec3 direction, float speed);
    // The weather that slows outdoor fires (null: none). The simulation sets it before each update;
    // it only reads it.
    void set_weather(const Weather* weather) { weather_ = weather; }
    bool set_param(std::string_view name, float value);
    void extinguish_all(std::vector<FireEvent>& events);
    // Adds thermal dose (ENERGYTYPE_FIRE) or water cooling (ENERGYTYPE_WATER) to a person.
    void receive_person_energy(ObjectId person, bool is_water, float amount, std::vector<FireEvent>& events);

    // Queries.
    bool original() const { return original_; }
    const FireParams& params() const { return params_; }
    Vec3 wind_direction() const { return wind_dir_; }
    float wind_speed() const { return wind_speed_; }
    const FireStats& stats() const { return stats_; }
    std::size_t size() const { return ids_.size(); }

    bool has_fire(ObjectId object) const; // the object can burn
    bool is_burning(ObjectId object) const;
    // Put out but still hot enough to flare up again: needs more cooling.
    bool is_smouldering(ObjectId object) const;
    bool needs_extinguish(ObjectId object, FireId fire, bool agent_cools) const;
    bool is_burning_inside(ObjectId object) const;
    bool is_burning_outside(ObjectId object) const;
    bool is_completely_burning(ObjectId object) const; // every fire of the object burns
    BurnStatus burn_status(ObjectId object) const;
    float burn_amount(ObjectId object) const; // 0 to 1
    std::size_t num_fire_children(ObjectId object) const;
    std::size_t num_active_fire_children(ObjectId object) const; // enabled, including exhausted points
    FireId fire_child(ObjectId object, std::size_t index) const;
    FireId fire_child(ObjectId object, std::string_view name) const;
    FireId own_fire(ObjectId object) const; // the object's own fire (its prototype's Material), if any
    std::optional<FireInfo> fire(FireId id) const;
    // Visit individual burning points without building snapshots or scanning cold objects.
    template <class Fn> void for_each_burning(Fn&& visit) const {
        for (const auto i : active_) {
            if ((flags_[i] & (kBurning | kDisabled | kBurntOut)) == kBurning) {
                visit(ids_[i], owners_[i], pos_[i]);
            }
        }
    }
    FireId map_fire(std::string_view name) const; // a map FireObject by name (ASCII case ignored)
    std::vector<FireId> map_fires() const;
    std::size_t num_burning_objects() const;
    void burning_objects(std::vector<ObjectId>& out) const;

    float energy(ObjectId object) const;
    float max_energy(ObjectId object) const;
    float life(ObjectId object) const;
    float max_life(ObjectId object) const;
    bool injured(ObjectId object) const; // a person injured or collapsed
    bool is_smoking(ObjectId object) const;
    float smoke_level_duration(ObjectId object) const;
    float temperature(ObjectId object) const;   // highest script temperature across the object's fires
    float heat_release(ObjectId object) const;  // sum of Q (MW) across burning fires
    float ignition_dose(ObjectId object) const; // highest ignition dose / energy ratio (0..1)
    // Radiant exposure at the firefighter and a bounded sweep of one object's active fire points.
    float radiant_flux(Vec3 point) const;
    FireId sweep_target(ObjectId object, std::uint64_t pass) const;
    float smoke_at(Vec3 p) const;               // extinction K * toxicity at a point
    float intensity(ObjectId object) const;     // highest Q / peak of the object's fires
    float fuel(ObjectId object) const;          // mean fuel share (0..1)
    FireClass fire_class(ObjectId object) const;
    FireCategory category(ObjectId object) const;
    bool is_live(ObjectId object) const;
    bool destroyed(ObjectId object) const;
    bool exploded(ObjectId object) const;
    float heat_dose(ObjectId object) const;
    float smoke_fed(ObjectId object) const;

    // Snapshot data: burning or smoking fires, objects that have burnt, and heated targets.
    void write_emitters(std::vector<FireEmitter>& out) const;
    void write_burn_amounts(std::vector<BurnAmount>& out) const;
    void write_ignition_progress(std::vector<IgnitionProgress>& out) const;
    void write_object_fires(ObjectId object, std::vector<FireInfo>& out) const;

  private:
    static constexpr std::uint32_t kNone = 0xffffffffu;
    enum Flag : std::uint8_t {
        kBurning = 1,
        kBurntOut = 2,
        kInside = 4,
        kDisabled = 8,    // FireObject::SetActive(false)
        kListed = 16,     // in the active list
        kOwnFire = 32,    // the object's own fire, not a fire child
        kMovable = 64,    // owner moves: position recomputed
        kPersonFire = 128 // own fire of a Person (receives smoke in spread)
    };
    struct Material {
        std::string name;
        float max_temp = 2000.0f;
        float heat_resistance = 0; // persons: TDU burn threshold
        float force = 0;
        float force_radius = 0;
        bool explodes = false;
        bool fireproof = false;
        bool script_burns = false; // fireproof against heat, but made to burn when told to
        float ignition = 0, duration = 0, charge = 0, cooling = 0;
        float burn_ratio = 1.0f;    // mod burntime / base
        float growth_ratio = 1.0f;  // mod chargetime / base
        float ignition_ratio = 1.0f; // mod combustion / base
        float cooling_ratio = 1.0f; // mod cooling / base
        std::optional<FireClass> declared_class;
    };
    struct CategoryMedians {
        float burn_time = 0, growth_time = 0, ignition_heat = 0, cooling = 0;
    };
    struct ObjectFire {
        ObjectId id;
        ObjectKind kind = ObjectKind::Object;
        FireId own;                   // its own fire (prototype Material), if any
        std::vector<FireId> children; // fire children, in prototype order
        float energy = 0, max_energy = 0, life = 0, max_life = 0;
        float heat_dose = 0, smoke_fed = 0;
        float smoke_level_duration = 0;
        double smoke_elapsed = -1; // explicit script smoke only, negative when disarmed
        float smoke_cooling = 0;   // litres delivered during this warning
        float burnt = 0; // share of its fuel burnt
        std::int32_t ignore_energy = 0;
        BurnStatus status = BurnStatus::Normal;
        bool exploded = false, destroyed = false, injured = false, smoking = false, collapses = false;
        // Energy lost to fire, an explosion or a hit since the last status update: only that starts
        // a vehicle smoking, not a script setting the energy (BFERF uses an ambulance's energy bar
        // as the treatment progress, docs/fire.md "Vehicles").
        bool damaged = false;
        bool heat_endangered = false, smoke_endangered = false;
        bool touched = false; // in touched_
        std::uint8_t harm_cause = 0; // DamageCause of the latest loss of a person's life
        ObjectId harm_by;
        Vec3 harm_point{};
    };
    struct Fireball {
        Vec3 pos;
        float radius_m = 4.0f;
        float flux = 100.0f;
        float time_left = 2.0f;
        ObjectId source;
    };

    void compute_base_medians();
    std::uint32_t material_index(const std::string& name);
    void replace_material(std::uint32_t i, std::uint32_t mat, std::optional<FireClass> override_class);
    std::uint32_t add_fire(ObjectId owner, const std::string& name, Vec3 local, Vec3 world, float inner,
                           float outer, std::uint32_t material, bool inside, std::uint8_t flags,
                           std::optional<FireClass> declared_class = std::nullopt, float model_radius = 0);
    FireClass agent_class_of(std::uint32_t i) const;
    void harmed(ObjectFire& o, DamageCause cause, ObjectId by = {}, Vec3 point = {});
    void note_energy(const ObjectFire& o, float before, DamageCause cause, ObjectId by, Vec3 point,
                     bool continuous, std::vector<FireEvent>& events) const;
    DamageSource source_;
    bool report_ = false;
    DamageGate damage_gate_;
    IgniteGate ignite_gate_;
    // What the Damage hook leaves of `amount`.
    float gated(ObjectId object, DamageCause cause, ObjectId by, Vec3 point, float amount, bool continuous,
                float seconds) const {
        return damage_gate_ ? damage_gate_(object, by, static_cast<std::uint8_t>(cause), amount, continuous,
                                           seconds, point)
                            : amount;
    }
    void init_fire_category(std::uint32_t i, FireCategory cat);
    float fuel_load(std::uint32_t i) const; // MJ: category, material and model size
    void add_object_fires(const World& world, std::uint32_t slot);
    std::uint32_t index_of(FireId id) const;
    ObjectFire* object(ObjectId id);
    const ObjectFire* object(ObjectId id) const;
    template <class Fn> void for_fires(ObjectId object, FireId fire, Fn&& fn);
    template <class Fn> void visit_fires(ObjectId object, Fn&& fn) const;
    template <class Fn> bool any_fire(ObjectId object, Fn&& fn) const;
    void list(std::uint32_t i);
    void touch(ObjectFire& o);
    void remove_dead(const World& world);
    void rebuild_cells(const World& world);
    void start_burning(std::uint32_t i, std::vector<FireEvent>& events, float start_fraction = -1.0f);
    void put_out(std::uint32_t i, std::vector<FireEvent>& events);
    void burn_out(std::uint32_t i, std::vector<FireEvent>& events);
    void trigger_bleve(std::uint32_t i, std::vector<FireEvent>& events);
    void spread(const World& world, float dt);
    void update_objects(const World& world, const PersonSystem& persons, float dt,
                        std::vector<FireEvent>& events);
    void update_status(ObjectFire& o, std::vector<FireEvent>& events);
    bool original_point(std::uint32_t i) const;
    float time_to_peak_game(std::uint32_t i) const;
    float ignition_energy_of(std::uint32_t i) const;
    float cooling_half_life_of(std::uint32_t i) const;
    float effective_power(Agent agent, std::uint32_t fire_idx) const;
    float temperature_of(std::uint32_t i) const;
    float max_temp_of(std::uint32_t i) const;

    bool original_ = false;
    FireParams params_;
    const model::FireMaterials* source_materials_ = nullptr;
    const model::FireMaterials* base_materials_ = nullptr;
    std::array<CategoryMedians, kFireCategoryCount> base_medians_{};
    std::unordered_map<std::string, model::FirePrototype> prototypes_;
    std::vector<Material> materials_;
    std::unordered_map<std::string, std::uint32_t> material_by_name_; // lower case

    // Fires, in flat arrays by index (swap-removed).
    std::vector<FireId> ids_;
    std::vector<ObjectId> owners_;
    std::vector<std::uint32_t> effect_index_;
    std::vector<std::uint8_t> large_;
    std::vector<std::string> names_;
    std::vector<Vec3> local_, pos_;
    std::vector<float> inner_, outer_;
    std::vector<std::uint32_t> material_;
    std::vector<FireClass> class_;
    std::vector<std::optional<FireClass>> declared_class_;
    std::vector<std::uint8_t> class_override_; // prototype or script, not inherited from the material
    std::vector<std::uint8_t> class_from_script_; // SetFireValue Class, kept across ChangePrototype
    std::vector<FireCategory> category_;
    std::vector<std::uint8_t> flags_;
    std::vector<float> q_, peak_, fuel_, start_fuel_, ignition_dose_, residual_heat_;
    std::vector<float> model_radius_; // of the object's model; 0 unknown
    std::vector<float> since_cooled_, wetted_, foam_blanket_, bleve_, gas_cloud_;
    std::vector<float> metal_water_, received_, smoke_in_, smoke_;
    std::vector<float> suppr_tick_, cool_suppr_tick_, cool_flow_tick_;
    std::vector<std::uint8_t> live_, flashover_done_, valve_closing_;
    std::unordered_map<FireId, std::uint32_t> index_;
    std::uint32_t next_fire_ = 1;

    std::vector<std::uint32_t> active_; // fires burning, heated, smoking, hot or timed
    std::vector<ObjectFire> objects_;
    std::unordered_map<ObjectId, std::uint32_t> object_index_;
    std::vector<Fireball> fireballs_;

    // Spread: fires sorted by grid cell.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> static_cells_, moving_cells_;
    bool static_dirty_ = true;
    float cells_size_ = 0;
    std::vector<std::uint32_t> heated_; // fires that received flux or smoke in the last pass
    std::vector<float> received_next_, smoke_next_;
    std::vector<std::uint8_t> lod_period_; // per fire: ticks between steps (set_lod)
    std::vector<std::uint8_t> lod_far_;    // per fire: spreads once in far_cycles_ passes
    std::uint32_t far_cycles_ = 1;
    std::uint64_t update_count_ = 0, spread_cycle_ = 0;
    // What the far sources of each group of passes send to every fire, kept until their next turn.
    std::vector<std::vector<float>> far_received_, far_smoke_;
    std::vector<std::vector<std::uint32_t>> far_touched_;
    std::vector<std::uint32_t> heated_next_;
    std::uint32_t spread_phase_ = 0, spread_slices_ = 1, pairs_next_ = 0;
    std::vector<ObjectId> touched_;
    struct PendingExplosion {
        enum class Kind { Object, Tank, Cloud, Metal };
        Kind kind;
        ObjectId source;
        FireId fire{};
        float force = 0, radius = 0;
    };
    std::unordered_map<ObjectId, BlastDamage> watched_blasts_;
    bool defer_explosions_ = false;
    ObjectId deciding_explosion_{};
    std::vector<PendingExplosion> pending_explosions_;
    void explode_object(const World& world, ObjectId id, float force, std::vector<FireEvent>& events);
    std::vector<std::uint32_t> scratch_;
    std::vector<float> weights_;
    float max_inner_ = 0;

    // 0..1: how wet things in the open are at a point, from the rain falling and the ground's wetness.
    float rain_exposure(float x, float y) const;
    const Weather* weather_ = nullptr;
    bool wet_weather_ = false; // set by update(): rain falls or the ground is wet somewhere
    Vec3 wind_dir_{1, 0, 0};
    float wind_speed_ = 0;
    FireStats stats_;
};

} // namespace oe::sim

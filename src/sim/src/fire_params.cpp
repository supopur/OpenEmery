// FireParams: the table of every fire parameter, by name, with unit and meaning.
#include "oe/sim/fire.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace oe::sim {
namespace {

struct Entry {
    FireParams::Info info;
    float* (*ref)(FireParams&);
};

#define OE_P(field, unit, doc)                                                                                     \
    Entry {                                                                                                        \
        {#field, unit, doc}, [](FireParams& p) { return &p.field; }                                                \
    }

const char* const kClassKeys[kFireClassCount] = {"solid", "liquid", "gas", "metal", "electrical", "cooking_oil"};
const char* const kAgentKeys[kAgentCount] = {"water_jet", "water_spray", "foam_a", "foam_b",
                                             "co2",       "powder",      "powder_d", "wet_chemical"};

template <std::size_t I, float CategoryParams::* M> float* cat_ref(FireParams& p) {
    return &(p.categories[I].*M);
}

template <std::size_t I> void add_cat(std::vector<Entry>& e) {
    const std::string cat(model::fire_category_name(static_cast<FireCategory>(I)));
    const std::string prefix = "cat." + cat + ".";
    e.push_back(Entry{{prefix + "peak_mw", "MW", "Peak heat release rate of a " + cat + " fire."},
                      &cat_ref<I, &CategoryParams::peak_mw>});
    e.push_back(Entry{{prefix + "time_to_peak_s", "s", "Real-world t^2 growth time to peak (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::time_to_peak_s>});
    e.push_back(Entry{{prefix + "fuel_mj", "MJ", "Total real-world fuel load (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::fuel_mj>});
    e.push_back(Entry{{prefix + "critical_flux", "kW/m^2", "Minimum heat flux to accumulate ignition dose (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::critical_flux>});
    e.push_back(Entry{{prefix + "ignition_energy", "kJ/m^2", "Absorbed dose above critical flux to ignite (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::ignition_energy>});
    e.push_back(Entry{{prefix + "knockdown_time_s", "s", "Target knockdown time constant (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::knockdown_time_s>});
    e.push_back(Entry{{prefix + "overhaul_time_s", "s", "Target overhaul cooling time constant (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::overhaul_time_s>});
    e.push_back(Entry{{prefix + "soot_yield", "g/g", "Soot generated per gram of fuel burnt (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::soot_yield>});
    e.push_back(Entry{{prefix + "toxicity", "factor", "Smoke toxicity multiplier for ISO 13571 FED (" + cat + ")."},
                      &cat_ref<I, &CategoryParams::toxicity>});
}

template <std::size_t... Is> void add_all_cats(std::vector<Entry>& e, std::index_sequence<Is...>) {
    (add_cat<Is>(e), ...);
}

template <std::size_t A> float* agent_cools_ref(FireParams& p) { return &p.agents[A].cools; }
template <std::size_t A, std::size_t C> float* agent_pow_ref(FireParams& p) { return &p.agents[A].power[C]; }

template <std::size_t A, std::size_t... Cs>
void add_agent(std::vector<Entry>& e, std::index_sequence<Cs...>) {
    const std::string a = kAgentKeys[A];
    e.push_back(Entry{{"agent." + a + ".cools", "0/1",
                       std::string("1 if ") + a + " cools residual heat and wets surfaces; 0 if non-cooling."},
                      &agent_cools_ref<A>});
    (e.push_back(Entry{{"agent." + a + "." + kClassKeys[Cs], "MW/(L/s)",
                        std::string("Suppression power of ") + a + " on a " + kClassKeys[Cs] + " fire."},
                       &agent_pow_ref<A, Cs>}),
     ...);
}

template <std::size_t... As> void add_all_agents(std::vector<Entry>& e, std::index_sequence<As...>) {
    (add_agent<As>(e, std::make_index_sequence<kFireClassCount>{}), ...);
}

std::vector<Entry> make_entries() {
    std::vector<Entry> e = {
        OE_P(metres_per_unit, "m/unit", "Metres per world unit (default 0.016 m/unit)."),
        OE_P(fire_growth_time_scale, "factor", "Speeds up ignition, t^2 growth, spread and BLEVE countdown."),
        OE_P(fire_burnout_time_scale, "factor", "Speeds up fuel consumption (burnout)."),
        OE_P(fire_extinguish_time_scale, "factor", "Speeds up knockdown suppression and overhaul cooling."),
        OE_P(mod_ratio_min, "factor", "Lower clamp on mod/base Specs/materials.xml attribute ratio."),
        OE_P(mod_ratio_max, "factor", "Upper clamp on mod/base Specs/materials.xml attribute ratio."),
        OE_P(fireproof_combustion, "heat", "Materials at or above this combustion never ignite from heat."),
        OE_P(fireproof_heat_resistance, "heat", "Combined with >=999999 combustion (e.g. Train) also prevents ignition."),

        OE_P(radiated_fraction, "share", "Fraction of Q radiated: q = radiated_fraction * Q_kW / (4*pi*r^2)."),
        OE_P(flame_contact_flux, "kW/m^2", "Heat flux delivered when emitter flames touch a target."),
        OE_P(min_flux, "kW/m^2", "Radiation cutoff flux setting the neighbour search radius."),
        OE_P(target_extent, "share", "Share of target inner radius subtracted from centre-to-centre distance."),
        OE_P(wall_factor, "share", "Heat flux and smoke attenuation across an inside/outside wall."),
        OE_P(wind_spread, "1/(km/h)", "Wind spread factor: 1 + wind_spread * wind_kmh * cos(theta)."),
        OE_P(wind_min_factor, "share", "Upwind minimum radiation multiplier."),
        OE_P(spread_interval, "s", "Seconds between full spread passes."),
        OE_P(rain_spread_slow, "share",
             "Heat flux an outdoor target loses when fully wet by rain: flux * (1 - rain_spread_slow * wetness)."),
        OE_P(rain_growth_slow, "share",
             "t^2 growth an outdoor fire loses when fully wet by rain: growth * (1 - rain_growth_slow * wetness)."),
        OE_P(rain_direct_share, "share",
             "Share of the rain intensity that wets things in the open at once, before the ground is wet."),
        OE_P(grid_cell, "world units", "Spatial hash grid cell size for neighbour lookup."),

        OE_P(heat_of_combustion, "kJ/g", "Effective Delta H for soot rate: soot (g/s) = soot_yield * Q_kW / Delta H."),
        OE_P(smoke_extinction_per_soot, "m^2/g", "Smoke extinction coefficient K = 8.7 * soot_density."),
        OE_P(smoke_dilution_inside, "m^3/s", "Baseline indoor smoke dilution volume flow."),
        OE_P(smoke_dilution_outside, "m^3/s", "Baseline outdoor plume smoke dilution volume flow."),
        OE_P(smoke_plume_spread, "m/s", "Outdoor plume dilution growth with squared distance."),
        OE_P(smoke_inside_spread, "m/s", "Indoor dilution growth with squared distance."),
        OE_P(smoke_min_toxic_k, "1/m", "Smoke extinction cutoff setting the person smoke search radius."),
        OE_P(smoke_emitter_full_soot, "g/s", "Soot generation rate mapped to FireEmitter::smoke = 1.0."),
        OE_P(smoke_decay_time, "s", "Time constant for lingering smoke after a fire is put out."),
        OE_P(vehicle_smoke_below, "share", "A vehicle starts smoking when energy/max_energy falls below this."),

        OE_P(ignition_dose_half_life, "s", "Half-life of absorbed ignition dose when flux is below critical flux."),
        OE_P(wetted_no_ignition_time, "s", "Seconds a cooled/wetted fire cannot accumulate ignition dose."),
        OE_P(cool_litres, "L", "Cooling water (PushActionCool) that removes 63 % of a place's gathered ignition dose."),
        OE_P(start_q_fraction, "share", "Initial Q/peak fraction upon ignition."),
        OE_P(decay_fuel_fraction, "share", "Remaining fuel share below which Q decays linearly with fuel."),
        OE_P(burnt_out_fuel_fraction, "share", "Remaining fuel share below which an unextinguished fire burns out."),
        OE_P(burn_ignites_all, "0/1", "1: Burn() on object ignites every child fire; 0: first fire only (others catch by spread)."),
        OE_P(default_heat_output, "temp", "Fallback script maxtemp when material is unknown."),
        OE_P(object_inner_radius, "world units", "Fallback flame radius for a non-vehicle/person object's own fire."),
        OE_P(object_outer_radius, "world units", "Fallback outer radius for an object's own fire."),
        OE_P(vehicle_inner_radius, "world units", "Fallback flame radius for a vehicle's own fire."),
        OE_P(vehicle_outer_radius, "world units", "Fallback outer radius for a vehicle's own fire."),
        OE_P(person_inner_radius, "world units", "Fallback flame radius for a person's own fire."),
        OE_P(person_outer_radius, "world units", "Fallback outer radius for a person's own fire."),
        OE_P(half_burned_at, "0-1", "Mean burnt fraction above which the object becomes HalfBurned."),
        OE_P(full_burned_at, "0-1", "Mean burnt fraction at which the object becomes FullBurned."),

        OE_P(agents_enabled, "0/1", "1: agent rules apply where content declares a fire class (default Class A); 0: every agent acts like water on Class A with no hazards."),
        OE_P(critical_fraction, "share", "S <= critical_fraction*Q slows growth; S > critical_fraction*Q knocks fire down."),
        OE_P(knockdown_below_fraction, "share", "Q/peak below this during active suppression completes knockdown."),
        OE_P(reignite_residual_heat, "0-1", "Extinguished fire with residual_heat above this can re-ignite."),
        OE_P(reignite_delay, "s", "Seconds without cooling before hot residual heat re-ignites."),
        OE_P(reignite_peak_fraction, "0-1", "Q/peak on re-ignition from hot residual heat."),
        OE_P(residual_cooldown_time, "s", "Natural half-life of residual heat without active cooling."),
        OE_P(foam_blanket_time, "s", "Maximum duration of a Class B foam blanket suppressing ignition/re-ignition."),
        OE_P(foam_blanket_per_litre, "s/L", "Class B foam blanket seconds gained per litre applied."),
        OE_P(hand_range, "world units", "Hand extinguisher reach. A connected legacy hose reaches 8/3 times this distance."),
        OE_P(cannon_range, "world units", "Reach of a vehicle or turntable ladder cannon."),
        OE_P(air_radius, "world units", "Area radius covered by an aircraft extinguishing drop."),
        OE_P(air_drop_litres, "L", "Default litres delivered by PushActionAirExtinguish."),
        OE_P(legacy_flow_per_energy, "L/(s*unit)", "Litres/s per unit of legacy PushActionExtinguish energy."),
        OE_P(legacy_cannon_flow, "L/s", "Litres/s at legacy PushActionCannonExtinguish reference value (0.25 or 25)."),
        OE_P(hand_agent, "enum", "Default Agent enum index for legacy PushActionExtinguish."),
        OE_P(cannon_agent, "enum", "Default Agent enum index for legacy PushActionCannonExtinguish."),
        OE_P(air_agent, "enum", "Default Agent enum index for legacy PushActionAirExtinguish."),

        OE_P(fryer_fireball_radius_m, "m", "Fireball radius when water or foam hits cooking oil."),
        OE_P(fryer_fireball_duration, "s", "Duration of a cooking-oil boil-over fireball."),
        OE_P(fryer_fireball_flux, "kW/m^2", "Radiant flux inside a cooking-oil boil-over fireball."),
        OE_P(metal_flare_fraction, "share", "Instant Q surge when water/foam hits burning Class D metal."),
        OE_P(metal_blast_interval, "s", "Accumulated water/foam seconds on metal per small hydrogen blast."),
        OE_P(metal_blast_force, "force", "Explosion force of each metal+water hydrogen blast."),
        OE_P(metal_blast_radius_m, "m", "Blast radius of a metal+water hydrogen blast."),
        OE_P(liquid_spread_rate, "1/s", "Heat-release growth rate per reference second when WaterJet hits petrol/oil."),
        OE_P(liquid_spread_ref_flow, "L/s", "Reference WaterJet flow scaling liquid spill area growth."),
        OE_P(shock_distance_jet, "m", "Unsafe WaterJet approach distance on live electrical fires."),
        OE_P(shock_distance_spray, "m", "Unsafe WaterSpray approach distance on live electrical fires."),
        OE_P(shock_damage_per_litre, "life/L", "Person life lost per litre of water applied inside electric shock distance."),
        OE_P(co2_indoor_fed_per_kg, "FED/kg", "Asphyxiation FED added to an unmasked operator per kg CO2 used indoors."),
        OE_P(gas_cloud_delay, "s", "Seconds before an unburnt gas leak cloud explodes if live flame is put out."),
        OE_P(gas_valve_close_time, "s", "Burnout time once a gas fire's live valve is closed."),
        OE_P(bleve_time_100l, "s", "Real-world flame impingement time to BLEVE before growth scaling."),
        OE_P(bleve_cool_flow, "L/s", "Cooling flow threshold halting or reversing BLEVE progression."),
        OE_P(bleve_impingement_flux, "kW/m^2", "External flux counting as flame impingement for BLEVE."),
        OE_P(bleve_default_mass_kg, "kg", "Default LPG cylinder mass for BLEVE fireball scaling."),
        OE_P(bleve_fireball_k_diam, "m/kg^(1/3)", "BLEVE fireball diameter coefficient (5.8 * M^(1/3))."),
        OE_P(bleve_fireball_k_dur, "s/kg^(1/3)", "BLEVE fireball duration coefficient (0.45 * M^(1/3))."),
        OE_P(bleve_fireball_flux, "kW/m^2", "Thermal flux inside a BLEVE fireball."),

        OE_P(person_max_life, "life", "Default starting life for persons."),
        OE_P(person_heat_dose_threshold, "kW/m^2", "Flux threshold above which persons accumulate SFPE thermal dose."),
        OE_P(person_heat_burn_dose, "TDU", "Fallback thermal dose threshold to incapacitate if material lacks heatres."),
        OE_P(person_heat_flee_fraction, "share", "Fraction of heat/smoke threshold firing event::Endangered."),
        OE_P(person_heat_recovery_half_life, "s", "Half-life of thermal dose recovery below pain threshold."),
        OE_P(person_burn_flux, "kW/m^2", "Heat flux from a person's own burning clothes."),
        OE_P(person_smoke_fed_per_min, "1/min", "ISO 13571 FED rate per minute per (K * toxicity)."),
        OE_P(person_smoke_cough_fed, "FED", "Smoke FED threshold for Endangered cough warning."),
        OE_P(person_smoke_collapse_fed, "FED", "Smoke FED threshold for collapse (Injured)."),
        OE_P(person_smoke_recovery_half_life, "s", "Half-life of smoke FED recovery in clean air."),
        OE_P(mask_heatres, "heat", "Persons whose material heatres >= this wear breathing apparatus (zero smoke FED)."),
        OE_P(person_ignites, "0/1", "1: external heat can ignite a person's own fire; 0: thermal/smoke dose only."),

        OE_P(vehicle_max_energy, "energy", "Default starting energy for vehicles."),
        OE_P(explosion_heat, "dose/force", "Ignition dose delivered at blast centre per unit of explosion force."),
        OE_P(explosion_damage, "dmg/force", "Vehicle energy and person life damage at blast centre per unit of force."),
        OE_P(explosion_min_radius, "world units", "Minimum blast radius for explosions."),
        OE_P(explosion_default_force, "force", "Default force when Explode() is called with force <= 0."),
    };
    add_all_cats(e, std::make_index_sequence<kFireCategoryCount>{});
    add_all_agents(e, std::make_index_sequence<kAgentCount>{});
    return e;
}

const std::vector<Entry>& entries() {
    static const std::vector<Entry> e = make_entries();
    return e;
}

float* find(FireParams& p, std::string_view name) {
    for (const auto& e : entries()) {
        if (e.info.name == name) {
            return e.ref(p);
        }
    }
    return nullptr;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

} // namespace

std::string_view agent_name(Agent a) {
    const auto i = static_cast<std::size_t>(a);
    return i < kAgentCount ? std::string_view(kAgentKeys[i]) : "water_jet";
}

std::optional<Agent> parse_agent(std::string_view name) {
    for (std::size_t i = 0; i < kAgentCount; ++i) {
        if (name == kAgentKeys[i]) {
            return static_cast<Agent>(i);
        }
    }
    if (name == "water") {
        return Agent::WaterJet;
    }
    if (name == "foam") {
        return Agent::FoamB;
    }
    return std::nullopt;
}

std::string_view injury_cause_name(InjuryCause c) {
    switch (c) {
    case InjuryCause::Heat:
        return "heat";
    case InjuryCause::Smoke:
        return "smoke";
    case InjuryCause::Shock:
        return "shock";
    case InjuryCause::Blast:
        return "blast";
    }
    return "heat";
}

const std::vector<FireParams::Info>& FireParams::table() {
    static const std::vector<Info> t = [] {
        std::vector<Info> out;
        out.reserve(entries().size());
        for (const auto& e : entries()) {
            out.push_back(e.info);
        }
        return out;
    }();
    return t;
}

std::optional<float> FireParams::get(std::string_view name) const {
    FireParams copy = *this;
    if (const float* v = find(copy, name)) {
        return *v;
    }
    return std::nullopt;
}

bool FireParams::set(std::string_view name, float value) {
    if (!std::isfinite(value)) {
        return false;
    }
    if (float* v = find(*this, name)) {
        *v = value;
        return true;
    }
    return false;
}

std::string FireParams::write_text() const {
    std::string out = "# OpenEmery fire parameters (docs/fire.md). name = value\n";
    for (const auto& i : table()) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%g", static_cast<double>(*get(i.name)));
        out += "# " + i.doc + " [" + i.unit + "]\n" + i.name + " = " + buf + "\n";
    }
    return out;
}

Result<std::size_t> FireParams::read_text(std::string_view text) {
    std::size_t count = 0, line_no = 0;
    std::string section;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        std::string_view line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        ++line_no;
        if (const auto hash = line.find('#'); hash != std::string_view::npos) {
            line = line.substr(0, hash);
        }
        line = trim(line);
        if (line.empty()) {
            continue;
        }
        if (line.front() == '[') {
            if (line.back() != ']') {
                return make_error("fire parameters, line " + std::to_string(line_no) + ": bad section");
            }
            section = std::string(trim(line.substr(1, line.size() - 2)));
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) {
            return make_error("fire parameters, line " + std::to_string(line_no) + ": expected name = value");
        }
        std::string name(trim(line.substr(0, eq)));
        if (!section.empty()) {
            name = section + "." + name;
        }
        const std::string_view value = trim(line.substr(eq + 1));
        const std::string text_value(value);
        char* end = nullptr;
        const float v = std::strtof(text_value.c_str(), &end);
        if (text_value.empty() || end != text_value.c_str() + text_value.size()) {
            return make_error("fire parameters, line " + std::to_string(line_no) + ": '" + std::string(value) +
                              "' is not a number");
        }
        if (!set(name, v)) {
            return make_error("fire parameters, line " + std::to_string(line_no) + ": unknown parameter '" + name +
                              "'");
        }
        ++count;
    }
    return count;
}

} // namespace oe::sim

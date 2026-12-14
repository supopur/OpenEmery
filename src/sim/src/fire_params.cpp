// FireParams: the table of every fire parameter, by name, with unit and meaning.
#include "oe/sim/fire.hpp"

#include <cstdlib>
#include <cmath>
#include <cstdio>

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
const char* const kAgentKeys[kAgentCount] = {"water", "foam", "co2", "powder"};

std::vector<Entry> make_entries() {
    std::vector<Entry> e = {
        OE_P(spread_scale, "factor", "Multiplies the heat every fire gives off to the fires around it."),
        OE_P(range_scale, "factor", "Multiplies the reach (outer radius) of every fire."),
        OE_P(target_extent, "share", "Share of a target fire's inner radius taken off the distance: large targets are reached at their edge."),
        OE_P(wall_factor, "share", "Share of heat that passes a building's wall (a fire inside heating one outside, or back)."),
        OE_P(wind_spread, "per m/s", "Per m/s of wind speed: how much more heat goes downwind (and less upwind)."),
        OE_P(wind_min_factor, "share", "Upwind, heat never drops below this share."),
        OE_P(spread_interval, "s", "Seconds between spread passes, which recompute the heat each fire receives."),
        OE_P(grid_cell, "world units", "Cell size of the spatial grid that finds a fire's neighbours (performance only)."),
        OE_P(ignition_scale, "factor", "Multiplies every material's ignition heat (combustion)."),
        OE_P(resistance_scale, "factor", "Multiplies every material's heat resistance (heatres)."),
        OE_P(cooling_scale, "factor", "Multiplies every material's cooling (heat lost per second while not heated)."),
        OE_P(max_heat_output, "heat/s",
             "Upper bound of a material's heat output (maxtemp); the original's Car material has 70000."),
        OE_P(heat_loss_rate, "1/s",
             "Share of its heat a fire that does not burn loses per second. A fire catches only if the heat it "
             "receives reaches ignition heat × this rate plus its resistance: this bounds how far fire spreads."),
        OE_P(burn_time_scale, "factor", "Multiplies every material's burn time."),
        OE_P(min_burn_time, "s", "Shortest burn time (some materials have 0 or 1 s)."),
        OE_P(vehicle_min_burn_time, "s", "A vehicle's own fire burns at least this long (vehicle materials have burntime 1)."),
        OE_P(person_burn_time, "s", "A burning person's own fire burns this long if nobody puts it out."),
        OE_P(growth_time_scale, "factor", "Multiplies every material's growth time (chargetime)."),
        OE_P(min_growth_time, "s", "Shortest time from ignition to full fire."),
        OE_P(start_intensity, "0-1", "Intensity of a fire when it ignites."),
        OE_P(out_below, "0-1", "A fire whose intensity drops below this goes out."),
        OE_P(reignite_share, "share", "An extinguished fire whose heat stays above this share of its ignition heat flares up again."),
        OE_P(relight_delay, "s", "Seconds after a fire was put out at which it flares up again if its heat is still above reignite_share."),
        OE_P(burn_ignites_all, "0/1", "Burn() on an object: 1 ignites every fire of the object, 0 only the first (the rest catch by spread)."),
        OE_P(default_ignition_heat, "heat", "Ignition heat of fires whose material is missing or unknown."),
        OE_P(default_heat_output, "heat/s", "Heat output of fires whose material is missing or unknown."),
        OE_P(default_burn_time, "s", "Burn time of fires whose material is missing or unknown."),
        OE_P(default_growth_time, "s", "Growth time of fires whose material is missing or unknown."),
        OE_P(default_cooling, "heat/s", "Cooling of fires whose material is missing or unknown."),
        OE_P(object_inner_radius, "world units", "Flames' radius of an object's own fire (objects without fire children)."),
        OE_P(object_outer_radius, "world units", "Reach of an object's own fire."),
        OE_P(vehicle_inner_radius, "world units", "Flames' radius of a vehicle's own fire."),
        OE_P(vehicle_outer_radius, "world units", "Reach of a vehicle's own fire."),
        OE_P(person_inner_radius, "world units", "Flames' radius of a burning person."),
        OE_P(person_outer_radius, "world units", "Reach of a burning person's fire."),
        OE_P(half_burned_at, "share", "Share of an object's fuel burnt at which its burn status becomes OBS_HALFBURNED."),
        OE_P(full_burned_at, "share", "Share of an object's fuel burnt at which its burn status becomes OBS_FULLBURNED."),
        OE_P(smoke_decay_time, "s", "Seconds for the smoke of a fire to clear once it is out."),
        OE_P(vehicle_smoke_below, "share", "A vehicle smokes below this share of its maximum energy."),
        OE_P(vehicle_max_energy, "energy", "Maximum energy of a vehicle."),
        OE_P(vehicle_heat_damage, "energy/heat", "Energy a vehicle loses per unit of heat it receives beyond its resistance."),
        OE_P(vehicle_burn_damage, "energy/s", "Energy a vehicle loses per second while its own fire burns at full intensity."),
        OE_P(person_max_life, "life", "Maximum life of a person."),
        OE_P(person_heat_damage, "life/heat", "Life a person loses per unit of heat received beyond their resistance."),
        OE_P(person_burn_damage, "life/s", "Life a person loses per second while burning at full intensity."),
        OE_P(person_smoke_damage, "life/s", "Life a person loses per second in smoke of strength 1."),
        OE_P(person_ignites, "0/1", "1: persons catch fire from heat; 0: they only take damage."),
        OE_P(explosion_heat, "heat/force", "Heat an explosion gives a fire at its centre, per unit of force."),
        OE_P(explosion_damage, "energy/force", "Energy (vehicles) and life (persons) an explosion takes at its centre, per unit of force."),
        OE_P(explosion_min_radius, "world units", "Smallest radius of an explosion."),
        OE_P(explosion_default_force, "force", "Force of Explode() on an object whose material gives none."),
        OE_P(agent_per_energy, "units/s", "Units of agent per second for each unit of a legacy action's extinguishing \"energy\"."),
        OE_P(reference_heat, "heat/s", "Heat output of a fire of reference size: knock-down values are for this size; larger fires need more agent."),
        OE_P(hand_range, "world units", "Reach of a person's extinguisher or hose."),
        OE_P(cannon_range, "world units", "Reach of a water cannon."),
        OE_P(air_radius, "world units", "Radius an air drop covers."),
        OE_P(shock_damage, "life/unit", "Life a person loses per unit of water they put on a burning electrical fire."),
        OE_P(flare_up_heat, "share", "Heat added, as a share of the ignition heat, per unit of a wrong agent's negative effect."),
        OE_P(hand_agent, "Agent", "Agent of legacy extinguishing actions by persons (0 water, 1 foam, 2 CO2, 3 powder)."),
        OE_P(cannon_agent, "Agent", "Agent of legacy cannon actions."),
        OE_P(air_agent, "Agent", "Agent of legacy air drops."),
    };
    for (std::size_t c = 0; c < kFireClassCount; ++c) {
        static float* (*const refs[kFireClassCount])(FireParams&) = {
            [](FireParams& p) { return &p.class_smoke[0]; }, [](FireParams& p) { return &p.class_smoke[1]; },
            [](FireParams& p) { return &p.class_smoke[2]; }, [](FireParams& p) { return &p.class_smoke[3]; },
            [](FireParams& p) { return &p.class_smoke[4]; }, [](FireParams& p) { return &p.class_smoke[5]; },
        };
        e.push_back({{std::string("smoke.") + kClassKeys[c], "per intensity",
                      std::string("Smoke of a ") + kClassKeys[c] + " fire per unit of intensity."},
                     refs[c]});
    }
    return e;
}

// Agent parameters are addressed through an index into a flat list, since lambdas
// without captures cannot carry the agent and class.
struct AgentEntry {
    FireParams::Info info;
    std::size_t agent;
    int field; // 0 knockdown, 1 cooling, 2 cover_time, 3 + class: effect
};

std::vector<AgentEntry> make_agent_entries() {
    std::vector<AgentEntry> e;
    for (std::size_t a = 0; a < kAgentCount; ++a) {
        const std::string n = std::string("agent.") + kAgentKeys[a];
        e.push_back({{n + ".knockdown", "intensity/unit",
                      std::string("Intensity one unit of ") + kAgentKeys[a] + " takes off a fire of reference size."},
                     a, 0});
        e.push_back({{n + ".cooling", "share/unit",
                      std::string("Heat one unit of ") + kAgentKeys[a] + " takes, as a share of the ignition heat."},
                     a, 1});
        e.push_back({{n + ".cover_time", "s",
                      std::string("Seconds a fire stays covered by ") + kAgentKeys[a] + " (it neither grows nor takes heat)."},
                     a, 2});
        for (std::size_t c = 0; c < kFireClassCount; ++c) {
            e.push_back({{n + "." + kClassKeys[c], "-1 to 1",
                          std::string("Effect of ") + kAgentKeys[a] + " on a " + kClassKeys[c] +
                              " fire: 1 full, 0 none, below 0 makes it worse."},
                         a, 3 + static_cast<int>(c)});
        }
    }
    return e;
}

const std::vector<Entry>& entries() {
    static const std::vector<Entry> e = make_entries();
    return e;
}
const std::vector<AgentEntry>& agent_entries() {
    static const std::vector<AgentEntry> e = make_agent_entries();
    return e;
}

float* agent_ref(FireParams& p, const AgentEntry& e) {
    AgentParams& a = p.agents[e.agent];
    switch (e.field) {
    case 0: return &a.knockdown;
    case 1: return &a.cooling;
    case 2: return &a.cover_time;
    default: return &a.effect[static_cast<std::size_t>(e.field - 3)];
    }
}

float* find(FireParams& p, std::string_view name) {
    for (const auto& e : entries()) {
        if (e.info.name == name) {
            return e.ref(p);
        }
    }
    for (const auto& e : agent_entries()) {
        if (e.info.name == name) {
            return agent_ref(p, e);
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
    return i < kAgentCount ? kAgentKeys[i] : "unknown";
}

const std::vector<FireParams::Info>& FireParams::table() {
    static const std::vector<Info> t = [] {
        std::vector<Info> out;
        for (const auto& e : entries()) {
            out.push_back(e.info);
        }
        for (const auto& e : agent_entries()) {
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

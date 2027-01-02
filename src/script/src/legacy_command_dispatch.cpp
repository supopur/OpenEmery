#include "oe/script/legacy_command_dispatch.hpp"

#include "api/bridge.hpp"
#include "host_hooks.hpp"
#include "oe/script/legacy_dispatch.hpp"
#include "oe/sim/queries.hpp"
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace oe::script {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

// A script's answer: false or 0 refuses; anything else (void, a missing method) agrees.
bool truthy(const Result<Value>& v) {
    if (!v) {
        return false;
    }
    if (const bool* b = std::get_if<bool>(&*v)) {
        return *b;
    }
    if (const std::int64_t* i = std::get_if<std::int64_t>(&*v)) {
        return *i != 0;
    }
    return true;
}

std::uint32_t actor_type(const sim::World& w, sim::ObjectId id) {
    const std::uint32_t s = w.slot(id);
    if (s == sim::World::kNoSlot) {
        return 0;
    }
    switch (w.kind(s)) {
    case sim::ObjectKind::Vehicle:
        return kActorVehicle;
    case sim::ObjectKind::Person:
        return kActorPerson;
    case sim::ObjectKind::House:
        return kActorHouse;
    case sim::ObjectKind::OpenHouse:
        return kActorOpenHouse;
    case sim::ObjectKind::Object:
        return kActorObject;
    }
    return 0;
}

// Calls a method with (Caller) or (Caller, Target, childID); fresh references for
// every call, since the bridge lends them from a ring.
Result<Value> call(LegacyScriptHost& host, const CommandInfo& c, std::string_view method, sim::ObjectId unit,
                   std::optional<sim::ObjectId> target = std::nullopt, int child = 0) {
    if (!target) {
        const Value args[] = {game_object_ref(unit)};
        return host.call_method(c.script, c.name, method, args);
    }
    const Value args[] = {game_object_ref(unit), *target ? game_object_ref(*target) : ground_ref(),
                          std::int64_t{child}};
    return host.call_method(c.script, c.name, method, args);
}

// Fuchsburg keeps TrailerDropShip assigned to move an empty trailer, even
// though its launch action needs the corresponding boat child. Follow the
// same <name>_trailer / <name>_boot pair that the recovery script restores.
// A mod without these paired switches keeps its own command behaviour.
bool empty_boat_trailer(const sim::Simulation& sim, sim::ObjectId unit, std::string_view command) {
    const auto& lists = sim.compat_rules().lists;
    const auto it = lists.find("trailer_launch");
    if (it == lists.end() || it->second.size() != 3 || !same_command_name(command, it->second[0])) {
        return false;
    }
    const auto& suffix = it->second[1];
    const auto& boat_suffix = it->second[2];
    if (suffix.empty() || boat_suffix.empty()) return false;
    const auto& children = sim.world().anim_state(unit).children;
    bool empty = false;
    for (const auto& [name, on] : children) {
        if (!on || !name.ends_with(suffix)) continue;
        const auto boat = children.find(name.substr(0, name.size() - suffix.size()) + boat_suffix);
        if (boat == children.end()) continue;
        if (boat->second) return false;
        empty = true;
    }
    return empty;
}

// The command, if the unit has it enabled and a script declares it.
const CommandInfo* usable(LegacyScriptHost& host, const sim::Simulation& sim, sim::ObjectId unit,
                          std::string_view name) {
    const auto& w = sim.world();
    const std::uint32_t s = w.slot(unit);
    if (s == sim::World::kNoSlot) {
        return nullptr;
    }
    const sim::ObjectCommand* oc = w.find_command(s, name);
    if (!oc || !oc->enabled || empty_boat_trailer(sim, unit, name)) {
        return nullptr;
    }
    return host.find_command(name);
}

bool can_use_dlk_cannon(const sim::Simulation& sim, sim::ObjectId unit) {
    if (!sim.in_basket(unit)) {
        return false;
    }
    const sim::Mover* m = sim.world().mover(unit);
    if (!m || !m->vehicle) {
        return false;
    }
    const sim::LadderState& l = sim.world().ladder(m->vehicle);
    return l.installed && !l.busy && !l.basket_moving;
}

// The caller types the command allows (SetPossibleCallers) and the equipment a person must hold
// (SetPossibleEquipment): a unit that fails them has no button for the command.
bool caller_allowed(const sim::Simulation& sim, const CommandInfo& c, sim::ObjectId unit) {
    const sim::World& w = sim.world();
    if (const auto callers = c.settings.possible_callers; callers && *callers != 0) {
        const std::uint32_t type = actor_type(w, unit);
        if (type != 0 && (*callers & type) == 0) {
            return false;
        }
    }
    // The equipment a person must hold (SetPossibleEquipment): EQUIP_NONE (0) requires empty hands,
    // otherwise one of the mask's items (or standing in an installed DLK basket for Extinguish/Cool).
    if (const auto equipment = c.settings.possible_equipment;
        equipment && *equipment != 0xFFFFFFFFu && actor_type(w, unit) == kActorPerson) {
        const sim::Mover* m = w.mover(unit);
        const std::uint32_t held = m ? m->equipment : 0;
        if (*equipment == 0) {
            if (held != 0) {
                return false;
            }
        } else if ((*equipment & held) == 0 &&
                   !(held == 0 &&
                     (*equipment & (model::kEquipFireExtinguisher | model::kEquipFireHose)) != 0 &&
                     can_use_dlk_cannon(sim, unit))) {
            return false;
        }
    }
    return true;
}

bool possible_exists_allows(const sim::Simulation& sim, const CommandInfo& c) {
    const auto mask_opt = c.settings.possible_exists;
    if (!mask_opt || *mask_opt == 0xFFFFFFFFu) {
        return true;
    }
    if (legacy_api::bridge::simulation() != &sim) {
        return true;
    }
    const std::uint32_t m = *mask_opt;
    using namespace legacy_api;
    if ((m & CPE_CUTABLE_OBJECTS) && Game::ExistsCutableObject()) return true;
    if ((m & CPE_LOCKED_HOUSE) && Game::ExistsLockedHouse()) return true;
    if ((m & CPE_HOUSE_FOR_JUMPPAD) && Game::ExistsHouseForJumpad()) return true;
    if ((m & CPE_CAR_W_ENCLOSED_PERSON) && Game::ExistsCarWithEnclosedPerson()) return true;
    if ((m & CPE_FREE_HOSE_CONNECTION) && Game::ExistsFreeHoseConnection()) return true;
    if ((m & CPE_COOLABLE_OBJECTS) && Game::ExistsCoolableobject()) return true;
    if ((m & CPE_NONIJURED_PERSON) && Game::ExistsNonInjuredPerson()) return true;
    if ((m & CPE_FREE_DLK) && Game::ExistsFreeDLK()) return true;
    if ((m & CPE_ACCESSIBLE_HOUSE) && Game::ExistsAccessibleHouse()) return true;
    if ((m & CPE_EXTINGUISHABLE_OBJECTS) && Game::ExistsExtinguishableObject()) return true;
    if ((m & CPE_OBJECTS_PULLABLE) && Game::ExistsObjectWithFlagSet(OF_PULLABLE)) return true;
    if ((m & CPE_REPAIRABLE_CAR) && Game::ExistsRepairableCar()) return true;
    if ((m & CPE_ASKABLE_PERSON) && Game::ExistsAskablePerson()) return true;
    if ((m & CPE_INJURED_PERSON) && Game::ExistsInjuredPerson()) return true;
    if ((m & CPE_WOUNDED_SQUAD) && Game::ExistsWoundedSquad()) return true;
    if ((m & CPE_USABLE_WM_OBJECTS) && Game::ExistsObjectWithFlagSet(OF_USABLE_WITH_MEGAPHONE)) return true;
    if ((m & CPE_DROWNING_PERSONS) && Game::ExistsDrowningPerson()) return true;
    return false;
}

// CheckPossible; a command without one is possible.
bool check_possible(LegacyScriptHost& host, const CommandInfo& c, sim::ObjectId unit) {
    if ((c.fast.present_mask & CommandFastMethods::kCheckPossible) == 0) {
        return true;
    }
    if (c.fast.check_possible == TrivialMethodResult::ReturnTrue) {
        return true;
    }
    if (c.fast.check_possible == TrivialMethodResult::ReturnFalse) {
        return false;
    }
    return truthy(call(host, c, "CheckPossible", unit));
}

// The caller types the command allows, then SetPossibleExists and CheckPossible.
bool possible(LegacyScriptHost& host, const sim::Simulation& sim, const CommandInfo& c, sim::ObjectId unit) {
    return caller_allowed(sim, c, unit) && possible_exists_allows(sim, c) && check_possible(host, c, unit);
}

// SetNeedsConnectedHose: 1 = a hose holder only while it is connected, 2 = not while connected.
bool hose_allows(const sim::Simulation& sim, const CommandInfo& c, sim::ObjectId unit) {
    const std::int32_t need = c.settings.needs_connected_hose.value_or(0);
    if (need == 0) {
        return true;
    }
    const bool connected = sim.hose_of(unit) != nullptr;
    if (need == 2) {
        return !connected;
    }
    return connected || (sim.equipment(unit) & model::kEquipFireHose) == 0;
}

bool self_executing(const CommandInfo& c) {
    return (c.settings.restrictions.value_or(0) & kRestrictSelfExecute) != 0;
}

// A self-executing button can also declare a world action. An explicit floor
// target opts into it, unlike ordinary toggles that list only their caller type.
bool self_only(const CommandInfo& c) {
    return self_executing(c) && (c.settings.valid_targets.value_or(0) & kActorFloor) == 0;
}

bool target_allowed(const sim::World& w, const CommandInfo& c, sim::ObjectId unit, sim::ObjectId target) {
    if (target == unit && self_executing(c)) return true;
    if (self_only(c)) return false;
    if (target) {
        const std::uint32_t s = w.slot(target);
        if (s != sim::World::kNoSlot && (w.flags(s) & sim::kHidden) != 0) {
            return false;
        }
    }
    const auto valid = c.settings.valid_targets;
    if (target == unit) {
        // Every double-clickable command of the base game, BFERF and KH declares its caller's own
        // type (UnloadPerson ACTOR_PERSON, BasketUp ACTOR_VEHICLE), KH's GetFirehose adds
        // ACTOR_PERSON to take the firefighter, and BFERF's aggregat (ACTOR_VEHICLE | ACTOR_OBJECT,
        // a CheckTarget that returns true) must wait for the vehicle to fetch from
        // (docs/legacy/scripts.md "Pressing a button").
        return !valid || *valid == 0 || (*valid & actor_type(w, unit)) != 0;
    }
    const std::uint32_t type = target ? actor_type(w, target) : kActorFloor;
    return !valid || *valid == 0 || type == 0 || (*valid & type) != 0;
}

// SetRestrictions: what a target must be before CheckTarget is asked, every bit of them
// (scripts write GetShears as HASSHEARS | NOTBURNING | NOTDESTROYED and leave it at that). The bare
// ground and flames are not asked. SetRestrictions2 is left to the scripts: the base game marks
// AttachFireHose ISHYDRANT and attaches to a pump vehicle too.
bool restriction_allows(const sim::Simulation& sim, const CommandInfo& c, sim::ObjectId target) {
    const std::uint32_t want = c.settings.restrictions.value_or(0);
    if (!target || (want & ~kRestrictSelfExecute) == 0) {
        return true;
    }
    // RESTRICT_* to the OF_* flag the target needs (values from Em4.exe's dictionary).
    constexpr std::pair<std::uint32_t, std::uint32_t> kNeedsFlag[] = {
        {2, 4},                 // USABLE
        {4, 8},                 // BULLDOZABLE
        {8, 16},                // TRANSPORTABLE
        {16, 64},               // ACCESSIBLE
        {32, 128},              // COOLABLE
        {64, 256},              // SHOOTABLE
        {128, 512},             // CUTABLE
        {256, 1024},            // MEGAPHONE: OF_USABLE_WITH_MEGAPHONE
        {512, 2048},            // RECOVERABLE
        {1024, 4096},           // FLOTSAM
        {4096, 32768},          // CARRYABLE_BD
        {8192, 1u << 16},       // HASFIREEXT
        {16384, 1u << 17},      // HASSHEARS
        {32768, 1u << 18},      // HASCHAINSAW
        {65536, 1u << 20},      // HASJUMPPAD
        {131072, 1u << 21},     // HASROADBLOCK
        {262144, 1u << 22},     // HASFLASHGRENADE
        {524288, 1u << 23},     // HASFIREAXE
        {1048576, 1u << 19},    // HASFIREHOSE
        {2097152, 32},          // PULLABLE
    };
    const std::uint32_t flags = sim.object_flags(target);
    for (const auto& [restriction, flag] : kNeedsFlag) {
        if ((want & restriction) != 0 && (flags & flag) == 0) {
            return false;
        }
    }
    constexpr std::uint32_t kBurning = 4194304, kNotBurning = 8388608, kNotDestroyed = 2048,
                            kLinked = 16777216, kNotLinked = 33554432, kInjured = 67108864,
                            kNotInjured = 134217728, kArrested = 268435456, kNotArrested = 536870912,
                            kIdle = 1073741824;
    const bool burning = sim.fire().is_burning(target);
    if (((want & kBurning) && !burning) || ((want & kNotBurning) && burning)) {
        return false;
    }
    if ((want & kNotDestroyed) && sim.fire().max_energy(target) > 0.0f && sim.fire().energy(target) <= 0.0f) {
        return false;
    }
    // Only a person is injured, arrested or linked.
    const sim::PersonState* p = sim.persons().find(target);
    const auto holds = [&](std::uint32_t is, std::uint32_t is_not, bool value) {
        return !((want & is) && !value) && !((want & is_not) && value);
    };
    if (!holds(kInjured, kNotInjured, p && p->injured) || !holds(kArrested, kNotArrested, p && p->arrested) ||
        !holds(kLinked, kNotLinked, p && p->leading)) {
        return false;
    }
    const sim::Mover* m = sim.world().mover(target);
    return !(want & kIdle) || !m || m->actions.empty();
}

// The first unit supplies the order. Group visibility is evaluated across the
// selection before picking a representative, not independently for each caller.
std::vector<CommandButton> selection_bar(LegacyScriptHost& host, sim::Simulation& sim,
                                         std::span<const sim::ObjectId> units, bool evaluate_possible) {
    std::vector<CommandButton> out;
    const sim::World& w = sim.world();
    if (units.empty() || !w.exists(units.front())) {
        return out;
    }
    const auto s = w.slot(units.front());
    struct Shown {
        const CommandInfo* info;
        bool enabled;
        std::int32_t group;
        bool leader;
    };
    std::vector<Shown> list;
    // Copy the names: scripts called below may change the object's command list.
    std::vector<std::pair<std::string, bool>> names;
    for (const sim::ObjectCommand& oc : w.commands(s)) {
        names.emplace_back(oc.name, oc.enabled);
    }
    for (const auto& [name, first_enabled] : names) {
        const CommandInfo* c = host.find_command(name);
        if (!c) {
            continue;
        }
        bool enabled = first_enabled;
        bool shared = true;
        for (const auto unit : units) {
            const auto* entry = w.exists(unit) ? w.find_command(w.slot(unit), name) : nullptr;
            if (!entry || !caller_allowed(sim, *c, unit) || empty_boat_trailer(sim, unit, name)) {
                shared = false;
                break;
            }
            enabled = enabled && entry->enabled;
        }
        if (shared) {
            list.push_back({c, enabled, c->settings.group_id.value_or(0), c->settings.group_leader.value_or(false)});
        }
    }
    std::vector<std::int32_t> groups_done;
    std::vector<std::int32_t> out_groups; // the group of each button in `out`
    for (std::size_t i = 0; i < list.size(); ++i) {
        const Shown* shown = &list[i];
        const std::int32_t group = shown->group;
        if (group != 0 && group != kGroupEquipment) {
            if (std::find(groups_done.begin(), groups_done.end(), group) != groups_done.end()) {
                continue;
            }
            groups_done.push_back(group);
            // One member of the group: the first enabled one whose CheckGroupVisibility passes,
            // falling back to the leader. CheckPossible only affects the chosen button.
            const Shown* pick = nullptr;
            const Shown* leader = nullptr;
            for (std::size_t j = i; j < list.size() && !pick; ++j) {
                const Shown& m = list[j];
                if (m.group != group) {
                    continue;
                }
                if (m.leader && !leader) {
                    leader = &m;
                }
                if (!m.enabled) {
                    continue;
                }
                bool visible = false;
                if ((m.info->fast.present_mask & CommandFastMethods::kCheckGroupVisibility) == 0 ||
                    m.info->fast.check_group_visibility == TrivialMethodResult::ReturnTrue) {
                    visible = true;
                } else if (m.info->fast.check_group_visibility == TrivialMethodResult::ReturnFalse) {
                    visible = false;
                } else {
                    visible = std::all_of(units.begin(), units.end(), [&](sim::ObjectId unit) {
                        return truthy(call(host, *m.info, "CheckGroupVisibility", unit));
                    });
                }
                if (visible) {
                    pick = &m;
                }
            }
            shown = pick ? pick : leader;
        }
        if (!shown) {
            continue;
        }
        const CommandInfo* chosen = shown->info;
        const bool ok = !evaluate_possible || !shown->enabled ||
                        (possible_exists_allows(sim, *chosen) &&
                         std::any_of(units.begin(), units.end(), [&](sim::ObjectId unit) {
                             return hose_allows(sim, *chosen, unit) && check_possible(host, *chosen, unit);
                         }));
        const CommandSettings& st = chosen->settings;
        CommandButton b;
        b.name = chosen->name;
        b.icon = lower(st.icon && !st.icon->empty() ? *st.icon : chosen->name);
        b.label = st.command_name && !st.command_name->empty() ? *st.command_name : chosen->name;
        b.enabled = shown->enabled;
        b.possible = ok;
        b.self_execute = (st.restrictions.value_or(0) & kRestrictSelfExecute) != 0;
        b.equipment = st.group_id.value_or(0) == kGroupEquipment;
        b.left_click = st.activation_by_left_click.value_or(false);
        out.push_back(std::move(b));
        out_groups.push_back(group);
    }
    // Group numbers determine button order independently of cursor priority. KH numbers
    // its equipment tabs' items (30101, 30102, ...) and its alarm desks' vehicles by group in
    // board order. Group 0 precedes positive groups, which keeps KH's tab buttons
    // and a unit's MoveTo in front (docs/legacy/scripts.md "As OpenEmery runs them").
    std::vector<std::size_t> order(out.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return out_groups[a] < out_groups[b]; });
    std::vector<CommandButton> sorted;
    sorted.reserve(out.size());
    for (const std::size_t i : order) {
        sorted.push_back(std::move(out[i]));
    }
    return sorted;
}

bool same(std::string_view a, std::string_view b) { return same_command_name(a, b); }

bool movement(std::string_view name) {
    return same(name, "MoveTo") || same(name, "FlyTo");
}

} // namespace

std::vector<CommandButton> command_bar(LegacyScriptHost& host, sim::Simulation& sim,
                                       std::span<const sim::ObjectId> units) {
    return selection_bar(host, sim, units, true);
}

std::vector<CommandButton> settled_command_bar(LegacyScriptHost& host, sim::Simulation& sim,
                                               std::span<const sim::ObjectId> units,
                                               std::span<const CommandButton> shown) {
    std::vector<CommandButton> bar = command_bar(host, sim, units);
    if (!std::equal(bar.begin(), bar.end(), shown.begin(), shown.end())) {
        bar = command_bar(host, sim, units); // a one-evaluation state is over now
    }
    return bar;
}

static TargetCheck describe_target(const CommandInfo& command, bool valid) {
    const auto& st = command.settings;
    TargetCheck out;
    out.valid = valid;
    out.cursor = lower(st.cursor && !st.cursor->empty() ? *st.cursor : command.name);
    out.label = st.command_name && !st.command_name->empty() ? *st.command_name : command.name;
    out.priority = st.priority.value_or(0);
    out.highlight = st.highlighting_enabled.value_or(true);
    return out;
}

TargetCheck check_target(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                         sim::ObjectId unit, sim::ObjectId target, Vec3 position, int child) {
    const sim::World& w = sim.world();
    const CommandInfo* c = usable(host, sim, unit, command);
    if (!c || !target_allowed(w, *c, unit, target) || !restriction_allows(sim, *c, target)) {
        return {};
    }
    set_command_position(position);
    // A campaign mission may forbid the command for this pair.
    bool valid = false;
    if (detail::run_mission_command_hook("OnCheckCommand", c->name, unit, target)) {
        if ((c->fast.present_mask & CommandFastMethods::kCheckTarget) == 0 ||
            c->fast.check_target == TrivialMethodResult::ReturnTrue) {
            valid = true;
        } else if (c->fast.check_target == TrivialMethodResult::ReturnFalse) {
            valid = false;
        } else {
            valid = truthy(call(host, *c, "CheckTarget", unit, target, child));
        }
    }
    return describe_target(*c, valid); // scripts can change the priority and cursor in CheckTarget
}

std::vector<sim::ObjectId> valid_targets(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                                         std::span<const sim::ObjectId> units, Vec3 centre, float radius,
                                         std::size_t max_candidates) {
    std::vector<sim::ObjectId> out;
    if (units.empty() || max_candidates == 0 || !(radius > 0)) {
        return out;
    }
    // Only units that have the command can accept anything (no script call for the others).
    std::vector<sim::ObjectId> callers;
    for (const sim::ObjectId unit : units) {
        if (usable(host, sim, unit, command)) {
            callers.push_back(unit);
        }
    }
    if (callers.empty()) {
        return out;
    }
    std::vector<sim::QueryHit> hits;
    sim::query_nearest(sim.world(), centre, radius, sim::QueryFilter{}, max_candidates + units.size(), hits);
    std::size_t looked = 0;
    for (const sim::QueryHit& hit : hits) {
        if (std::find(units.begin(), units.end(), hit.id) != units.end()) {
            continue; // the callers: the selection shows them already
        }
        if (looked++ == max_candidates) {
            break;
        }
        for (const sim::ObjectId unit : callers) {
            const sim::World& w = sim.world(); // scripts may add or remove objects
            const std::uint32_t s = w.slot(hit.id);
            if (s == sim::World::kNoSlot || !w.exists(unit)) {
                break;
            }
            const TargetCheck t = check_target(host, sim, command, unit, hit.id, w.position(s));
            if (t.valid) {
                if (t.highlight) {
                    out.push_back(hit.id);
                }
                break;
            }
        }
    }
    return out;
}

CommandRun run_command(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command, sim::ObjectId unit,
                       sim::ObjectId target, Vec3 position, int child) {
    CommandRun out;
    const sim::World& w = sim.world();
    const CommandInfo* c = usable(host, sim, unit, command);
    if (!c) {
        const std::uint32_t s = w.slot(unit);
        const sim::ObjectCommand* oc = s == sim::World::kNoSlot ? nullptr : w.find_command(s, command);
        out.refused = !oc ? "the unit does not have it" : !oc->enabled ? "disabled"
                      : empty_boat_trailer(sim, unit, command) ? "the boat trailer is empty"
                                                            : "no script declares it";
        return out;
    }
    if (!target_allowed(w, *c, unit, target) || !restriction_allows(sim, *c, target)) {
        out.refused = "not a valid target type";
        return out;
    }
    set_command_position(position);
    if (!detail::run_mission_command_hook("OnCheckCommand", c->name, unit, target)) {
        out.refused = "the mission's OnCheckCommand said no";
        return out;
    }
    if ((c->fast.present_mask & CommandFastMethods::kCheckTarget) != 0) {
        bool accepted = false;
        if (c->fast.check_target == TrivialMethodResult::ReturnTrue) {
            accepted = true;
        } else if (c->fast.check_target == TrivialMethodResult::ReturnFalse) {
            accepted = false;
        } else {
            accepted = truthy(call(host, *c, "CheckTarget", unit, target, child));
            // A self-executing button asks twice (likely): KH's call list arms itself on the
            // first and moves the camera on the second.
            if (!accepted && unit == target && self_executing(*c)) {
                accepted = truthy(call(host, *c, "CheckTarget", unit, target, child));
            }
        }
        if (!accepted) {
            out.refused = "its CheckTarget said no";
            return out;
        }
    }
    // A mod's "Order" hook may drop the player's order (docs/sim.md "Hooks").
    if (!sim.allow_order(c->name, unit, target, position, sim.script_player())) {
        out.refused = "a mod's Order hook refused it";
        out.denied = true;
        return out;
    }
    (void)detail::run_mission_command_hook("OnPreCommand", c->name, unit, target);
    if ((c->fast.present_mask & CommandFastMethods::kPushActions) != 0 &&
        c->fast.push_actions != TrivialMethodResult::ReturnVoid) {
        // A player's order: the unit's own moves keep a running Shoot, Extinguish or Cool going
        // (docs/sim.md "Move keeps the action").
        set_order_unit(unit);
        (void)call(host, *c, "PushActions", unit, target, child); // errors reach the host's messages
        set_order_unit(sim::kNoObject);
    }
    (void)detail::run_mission_command_hook("OnPostCommand", c->name, unit, target);
    out.ran = true;
    out.keep_current = c->settings.keep_as_current_command.value_or(false);
    // Guided missions check selection throughout the approach, before the lift
    // completes. Keep the team ready for its next order unless the script opts out.
    const bool guided_lift = sim.mission_status().active && same_command_name(c->name, "Lift") &&
                             sim.persons().find(unit) && sim.persons().find(unit)->paramedic_team;
    out.deselect = c->settings.deselect_caller.value_or(!guided_lift);
    return out;
}

CommandRun press_command(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                         sim::ObjectId unit) {
    const std::uint32_t s = sim.world().slot(unit);
    // Game::GetCommandPos on a press: the unit's own place (BFERF's VCmdAlarm reads it for one
    // vehicle); what the original gives there is unknown.
    const Vec3 at = s == sim::World::kNoSlot ? Vec3{} : sim.world().position(s);
    CommandRun out = run_command(host, sim, command, unit, unit, at);
    if (!out.ran && !out.denied) {
        // A command the unit has and that can take other targets is picked and waits for one.
        const CommandInfo* c = usable(host, sim, unit, command);
        out.waits = c && !self_executing(*c);
    }
    return out;
}

namespace {

// choose_command, keeping the selection's bar in `shared` for a caller that asks about several
// targets: it does not depend on the target, and building it runs scripts for every unit.
CommandChoice choose(LegacyScriptHost& host, sim::Simulation& sim, std::span<const sim::ObjectId> units,
                     sim::ObjectId target, Vec3 position, bool double_click, std::string_view picked,
                     std::optional<std::vector<CommandButton>>& shared, int child = 0) {
    const bool own = target && std::find(units.begin(), units.end(), target) != units.end();
    if (units.empty() || (double_click && (!own || units.size() != 1))) {
        return {};
    }
    if (!picked.empty()) {
        CommandChoice active{target, std::string(picked), {}};
        for (const auto unit : units) {
            active.check = check_target(host, sim, picked, unit, own ? unit : target, position, child);
            if (active.check.valid) {
                return active;
            }
        }
        // Only a rejected movement command falls through to context selection.
        if (!movement(picked)) {
            return active;
        }
    }
    if (!shared) {
        shared = selection_bar(host, sim, units, false);
    }
    auto bar = *shared;
    // The equipment row is evaluated after the main buttons.
    std::stable_partition(bar.begin(), bar.end(), [](const auto& button) { return !button.equipment; });
    const bool auto_move = !target && std::count_if(bar.begin(), bar.end(), [](const auto& button) {
        return button.enabled && movement(button.name);
    }) == 1;
    CommandChoice best;
    std::size_t count = 0;
    for (const auto& button : bar) {
        const CommandInfo* c = host.find_command(button.name);
        if (!button.enabled || !c || same(button.name, picked) ||
            (c->fast.present_mask & CommandFastMethods::kPushActions) == 0 ||
            (!own && self_only(*c)) || (double_click && !c->settings.double_clickable.value_or(false))) {
            continue;
        }
        for (const auto unit : units) {
            if (!usable(host, sim, unit, button.name) || !hose_allows(sim, *c, unit) ||
                !possible(host, sim, *c, unit)) {
                continue;
            }
            const auto& st = c->settings;
            const bool activate = own && st.self_click_activation.value_or(false);
            TargetCheck check;
            if (activate) {
                // Pick the tool. Its target check belongs to the subsequent click.
                check = describe_target(*c, true);
            } else {
                check = check_target(host, sim, c->name, unit, own ? unit : target, position, child);
            }
            if (!check.valid) {
                continue;
            }
            CommandChoice choice{target, c->name, std::move(check), activate, button.left_click};
            // A single movement mode is the default on bare ground. On an actor, even
            // a valid move must compete with actions such as entering the vehicle.
            if (double_click || (auto_move && movement(button.name))) {
                return choice;
            }
            ++count;
            if (best.command.empty() || choice.check.priority > best.check.priority) {
                best = std::move(choice);
            }
            break;
        }
    }
    if (count > 1 && best.check.priority <= -100000) {
        return {};
    }
    return best;
}

} // namespace

CommandChoice choose_command(LegacyScriptHost& host, sim::Simulation& sim,
                             std::span<const sim::ObjectId> units, sim::ObjectId target, Vec3 position,
                             bool double_click, std::string_view picked) {
    std::optional<std::vector<CommandButton>> shared;
    return choose(host, sim, units, target, position, double_click, picked, shared);
}

std::string default_command(LegacyScriptHost& host, sim::Simulation& sim, sim::ObjectId unit, sim::ObjectId target,
                            Vec3 position) {
    return choose_command(host, sim, std::span{&unit, 1}, target, position).command;
}

CommandChoice scenery_click(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                            std::span<const sim::ObjectId> units, std::span<const sim::ObjectId> candidates,
                            Vec3 position, int door) {
    const sim::World& w = sim.world();
    std::optional<std::vector<CommandButton>> shared;
    for (const sim::ObjectId on : candidates) {
        const std::uint32_t s = on ? w.slot(on) : sim::World::kNoSlot;
        if (s == sim::World::kNoSlot || (w.flags(s) & sim::kHidden) != 0) {
            continue;
        }
        auto choice = choose(host, sim, units, on, position, false, command, shared,
                             on == candidates.front() ? door : 0);
        if (!choice.check.valid) {
            continue;
        }
        const bool entering = w.kind(s) == sim::ObjectKind::OpenHouse &&
                              std::any_of(units.begin(), units.end(), [&](sim::ObjectId unit) {
                                  return w.exists(unit) && w.kind(w.slot(unit)) == sim::ObjectKind::Person;
                              });
        if (entering || !movement(choice.command)) {
            return choice;
        }
    }
    return {};
}

} // namespace oe::script

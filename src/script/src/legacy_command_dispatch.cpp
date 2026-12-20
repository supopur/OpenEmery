#include "oe/script/legacy_command_dispatch.hpp"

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

// The command, if the unit has it enabled and a script declares it.
const CommandInfo* usable(LegacyScriptHost& host, const sim::World& w, sim::ObjectId unit, std::string_view name) {
    const std::uint32_t s = w.slot(unit);
    if (s == sim::World::kNoSlot) {
        return nullptr;
    }
    const sim::ObjectCommand* oc = w.find_command(s, name);
    if (!oc || !oc->enabled) {
        return nullptr;
    }
    return host.find_command(name);
}

// The caller types the command allows (SetPossibleCallers) and the equipment a person must hold
// (SetPossibleEquipment): a unit that fails them has no button for the command.
bool caller_allowed(const sim::World& w, const CommandInfo& c, sim::ObjectId unit) {
    if (const auto callers = c.settings.possible_callers; callers && *callers != 0) {
        const std::uint32_t type = actor_type(w, unit);
        if (type != 0 && (*callers & type) == 0) {
            return false;
        }
    }
    // The equipment a person must hold (SetPossibleEquipment): one of the mask's items.
    if (const auto equipment = c.settings.possible_equipment;
        equipment && *equipment != 0 && actor_type(w, unit) == kActorPerson) {
        const sim::Mover* m = w.mover(unit);
        const std::uint32_t held = m ? m->equipment : 0;
        if ((*equipment & held) == 0) {
            return false;
        }
    }
    return true;
}

// CheckPossible; a command without one is possible.
bool check_possible(LegacyScriptHost& host, const CommandInfo& c, sim::ObjectId unit) {
    return !host.has_method(c.script, c.name, "CheckPossible") || truthy(call(host, c, "CheckPossible", unit));
}

// The caller types the command allows, then CheckPossible.
bool possible(LegacyScriptHost& host, const sim::World& w, const CommandInfo& c, sim::ObjectId unit) {
    return caller_allowed(w, c, unit) && check_possible(host, c, unit);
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

bool target_allowed(const sim::World& w, const CommandInfo& c, sim::ObjectId unit, sim::ObjectId target) {
    const auto valid = c.settings.valid_targets;
    if (target == unit) {
        // Self-executing commands test Target == Caller themselves. Any other takes its own unit
        // only through its target types: every double-clickable command of the base game, BFERF
        // and KH declares its caller's own type (UnloadPerson ACTOR_PERSON, BasketUp
        // ACTOR_VEHICLE), KH's GetFirehose adds ACTOR_PERSON to take the firefighter, and
        // BFERF's aggregat (ACTOR_VEHICLE | ACTOR_OBJECT, a CheckTarget that returns true) must
        // wait for the vehicle to fetch from (docs/legacy/scripts.md "Pressing a button").
        return self_executing(c) || !valid || *valid == 0 || (*valid & actor_type(w, unit)) != 0;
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

// One unit's buttons, by group number (ungrouped commands are CGROUP_DEFAULT, 0), and in list
// order within a group.
std::vector<CommandButton> unit_bar(LegacyScriptHost& host, sim::Simulation& sim, sim::ObjectId unit) {
    const sim::World& w = sim.world();
    std::vector<CommandButton> out;
    const std::uint32_t s = w.slot(unit);
    if (s == sim::World::kNoSlot) {
        return out;
    }
    struct Shown {
        const CommandInfo* info;
        bool enabled;
        bool possible; // CheckPossible passed (asked only while enabled)
        std::int32_t group;
        bool leader;
    };
    std::vector<Shown> list;
    // Copy the names: scripts called below may change the object's command list.
    std::vector<std::pair<std::string, bool>> names;
    for (const sim::ObjectCommand& oc : w.commands(s)) {
        names.emplace_back(oc.name, oc.enabled);
    }
    for (const auto& [name, enabled] : names) {
        const CommandInfo* c = host.find_command(name);
        if (!c || !caller_allowed(w, *c, unit)) {
            continue; // a flag, or not for this unit
        }
        // A command whose CheckPossible fails keeps its place and shows its disabled picture
        // (the original: BFERF's VCmdDebug without Shift, BombEvacCounter without Ctrl).
        const bool ok = enabled ? check_possible(host, *c, unit) : true;
        list.push_back({c, enabled, ok, c->settings.group_id.value_or(0), c->settings.group_leader.value_or(false)});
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
            // one whose CheckPossible passes before one whose does not; else the leader.
            const Shown* pick = nullptr;
            const Shown* greyed = nullptr;
            const Shown* leader = nullptr;
            for (std::size_t j = i; j < list.size() && !pick; ++j) {
                const Shown& m = list[j];
                if (m.group != group) {
                    continue;
                }
                if (m.leader && !leader) {
                    leader = &m;
                }
                if (!m.enabled || (greyed && !m.possible)) {
                    continue;
                }
                if (!host.has_method(m.info->script, m.info->name, "CheckGroupVisibility") ||
                    truthy(call(host, *m.info, "CheckGroupVisibility", unit))) {
                    (m.possible ? pick : greyed) = &m;
                }
            }
            shown = pick ? pick : greyed ? greyed : leader;
        }
        if (!shown) {
            continue;
        }
        const CommandInfo* chosen = shown->info;
        const CommandSettings& st = chosen->settings;
        CommandButton b;
        b.name = chosen->name;
        b.icon = lower(st.icon && !st.icon->empty() ? *st.icon : chosen->name);
        b.label = st.command_name && !st.command_name->empty() ? *st.command_name : chosen->name;
        b.enabled = shown->enabled;
        b.possible = shown->possible;
        b.self_execute = (st.restrictions.value_or(0) & kRestrictSelfExecute) != 0;
        b.equipment = st.group_id.value_or(0) == kGroupEquipment;
        b.left_click = st.activation_by_left_click.value_or(false);
        out.push_back(std::move(b));
        out_groups.push_back(group);
    }
    // The original lays the bar out by group number (likely, the maintainer's memory): KH numbers
    // its equipment tabs' items (30101, 30102, ...) and its alarm desks' vehicles by group in
    // board order. Ungrouped commands are group 0 and come first, which keeps KH's tab buttons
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

// The unit's way of moving: its first enabled command that a script declares, as
// default_command reads it ("" if none).
std::string moving_command(LegacyScriptHost& host, const sim::World& w, sim::ObjectId unit) {
    const std::uint32_t s = w.slot(unit);
    if (s == sim::World::kNoSlot) {
        return {};
    }
    for (const sim::ObjectCommand& oc : w.commands(s)) {
        const CommandInfo* c = oc.enabled ? host.find_command(oc.name) : nullptr;
        if (c && (c->settings.restrictions.value_or(0) & kRestrictSelfExecute) == 0) {
            return oc.name;
        }
    }
    return {};
}

} // namespace

std::vector<CommandButton> command_bar(LegacyScriptHost& host, sim::Simulation& sim,
                                       std::span<const sim::ObjectId> units) {
    std::vector<CommandButton> bar;
    bool first = true;
    for (const sim::ObjectId unit : units) {
        if (!sim.world().exists(unit)) {
            continue;
        }
        std::vector<CommandButton> mine = unit_bar(host, sim, unit);
        if (first) {
            bar = std::move(mine);
            first = false;
            continue;
        }
        // Only what every unit shows; a button is enabled only if it is for all.
        std::erase_if(bar, [&](CommandButton& b) {
            const auto it = std::find_if(mine.begin(), mine.end(), [&](const CommandButton& m) { return same(m.name, b.name); });
            if (it == mine.end()) {
                return true;
            }
            b.enabled = b.enabled && it->enabled;
            b.possible = b.possible && it->possible;
            return false;
        });
    }
    return bar;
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

TargetCheck check_target(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                         sim::ObjectId unit, sim::ObjectId target, Vec3 position, int child) {
    TargetCheck out;
    const sim::World& w = sim.world();
    const CommandInfo* c = usable(host, w, unit, command);
    if (!c || !target_allowed(w, *c, unit, target) || !restriction_allows(sim, *c, target)) {
        return out;
    }
    set_command_position(position);
    // A campaign mission may forbid the command for this pair.
    out.valid = detail::run_mission_command_hook("OnCheckCommand", c->name, unit, target) &&
                (!host.has_method(c->script, c->name, "CheckTarget") ||
                 truthy(call(host, *c, "CheckTarget", unit, target, child)));
    const CommandSettings& st = c->settings; // read after the call: scripts change them there
    out.cursor = lower(st.cursor && !st.cursor->empty() ? *st.cursor : c->name);
    out.label = st.command_name && !st.command_name->empty() ? *st.command_name : c->name;
    out.priority = st.priority.value_or(0);
    out.highlight = st.highlighting_enabled.value_or(true);
    return out;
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
        if (usable(host, sim.world(), unit, command)) {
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
    const CommandInfo* c = usable(host, w, unit, command);
    if (!c) {
        const std::uint32_t s = w.slot(unit);
        const sim::ObjectCommand* oc = s == sim::World::kNoSlot ? nullptr : w.find_command(s, command);
        out.refused = !oc ? "the unit does not have it" : !oc->enabled ? "disabled" : "no script declares it";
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
    if (host.has_method(c->script, c->name, "CheckTarget")) {
        bool accepted = truthy(call(host, *c, "CheckTarget", unit, target, child));
        // A self-executing button asks twice (likely): KH's call list arms itself on the
        // first and moves the camera on the second.
        if (!accepted && unit == target && self_executing(*c)) {
            accepted = truthy(call(host, *c, "CheckTarget", unit, target, child));
        }
        if (!accepted) {
            out.refused = "its CheckTarget said no";
            return out;
        }
    }
    (void)detail::run_mission_command_hook("OnPreCommand", c->name, unit, target);
    if (host.has_method(c->script, c->name, "PushActions")) {
        // A player's order: the unit's own moves keep a running Shoot, Extinguish or Cool going
        // (docs/sim.md "Move keeps the action").
        set_order_unit(unit);
        (void)call(host, *c, "PushActions", unit, target, child); // errors reach the host's messages
        set_order_unit(sim::kNoObject);
    }
    (void)detail::run_mission_command_hook("OnPostCommand", c->name, unit, target);
    out.ran = true;
    out.keep_current = c->settings.keep_as_current_command.value_or(false);
    out.deselect = c->settings.deselect_caller.value_or(true);
    return out;
}

CommandRun press_command(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                         sim::ObjectId unit) {
    const std::uint32_t s = sim.world().slot(unit);
    // Game::GetCommandPos on a press: the unit's own place (BFERF's VCmdAlarm reads it for one
    // vehicle); what the original gives there is unknown.
    const Vec3 at = s == sim::World::kNoSlot ? Vec3{} : sim.world().position(s);
    CommandRun out = run_command(host, sim, command, unit, unit, at);
    if (!out.ran) {
        // A command the unit has and that can take other targets is picked and waits for one.
        const CommandInfo* c = usable(host, sim.world(), unit, command);
        out.waits = c && !self_executing(*c);
    }
    return out;
}

std::string default_command(LegacyScriptHost& host, sim::Simulation& sim, sim::ObjectId unit, sim::ObjectId target,
                            Vec3 position) {
    const sim::World& w = sim.world();
    const std::uint32_t s = w.slot(unit);
    if (s == sim::World::kNoSlot) {
        return {};
    }
    const bool on_self = target == unit;
    std::vector<std::string> names;
    for (const sim::ObjectCommand& oc : w.commands(s)) {
        if (oc.enabled) {
            names.push_back(oc.name);
        }
    }
    // As the scripts rank them: of everything the unit could do with this click, the highest
    // priority (MoveTo 200, EnterCar 200, AttachFireHose 220, AskPerson -600). On itself only
    // the double-clickable ones. A tie goes to SetSelfClickActivation, then to the list order.
    // On an object, a command that takes it comes before walking there (the unit's first
    // command) unless its priority is below zero (KH's AskPerson -600 lets a click on a person
    // walk): KH's FOXUseStandrohr, a blank button with no priority, is how a standpipe goes on
    // a hydrant, although KH's MoveTo has 200 (likely; the maintainer, 2026-12-17).
    const bool on_object = target && !on_self;
    std::string best;
    std::int32_t best_tier = 0;
    std::int32_t best_priority = 0;
    bool best_self_click = false;
    bool first = true; // the unit's first command is its way of moving (FlyTo declares nothing)
    for (const std::string& name : names) {
        const CommandInfo* c = host.find_command(name);
        if (!c) {
            continue;
        }
        const CommandSettings& st = c->settings;
        const bool self_click = st.self_click_activation.value_or(false);
        // Self-executing buttons before it (KH's equipment tabs FOXEG1-3) are not its way of moving.
        const bool self_execute = (st.restrictions.value_or(0) & kRestrictSelfExecute) != 0;
        const bool moving = !self_execute && std::exchange(first, false);
        if (on_self) {
            if (!st.double_clickable.value_or(false)) {
                continue;
            }
        } else if (self_execute) {
            continue;
        }
        if (!host.has_method(c->script, c->name, "PushActions")) {
            continue; // flag and helper commands: nothing to carry out
        }
        if (!hose_allows(sim, *c, unit) || !possible(host, w, *c, unit) ||
            (host.has_method(c->script, c->name, "CheckGroupVisibility") &&
             !truthy(call(host, *c, "CheckGroupVisibility", unit)))) {
            continue;
        }
        const TargetCheck t = check_target(host, sim, c->name, unit, target, position);
        if (!t.valid) {
            continue;
        }
        // Saying nothing about clicks (no priority, targets or self-click) is no candidate,
        // except on an object it needs: one it takes while it refuses the bare ground (an
        // equipment button that takes anything would otherwise take every click).
        if (!on_self && !moving && !self_click && !st.valid_targets && t.priority == 0 &&
            (!on_object || check_target(host, sim, c->name, unit, sim::kNoObject, position).valid)) {
            continue;
        }
        const std::int32_t tier = on_object && !moving && t.priority >= 0 ? 1 : 0;
        if (best.empty() || tier > best_tier ||
            (tier == best_tier && (t.priority > best_priority ||
                                   (t.priority == best_priority && self_click && !best_self_click)))) {
            best = c->name;
            best_tier = tier;
            best_priority = t.priority;
            best_self_click = self_click;
        }
    }
    return best;
}

SceneryClick scenery_click(LegacyScriptHost& host, sim::Simulation& sim, std::string_view command,
                           sim::ObjectId unit, std::span<const sim::ObjectId> candidates, Vec3 position) {
    const sim::World& w = sim.world();
    const std::string moving = moving_command(host, w, unit);
    for (const sim::ObjectId on : candidates) {
        const std::uint32_t s = on ? w.slot(on) : sim::World::kNoSlot;
        if (s == sim::World::kNoSlot || (w.flags(s) & sim::kHidden) != 0) {
            continue;
        }
        std::string name = command.empty() ? default_command(host, sim, unit, on, position) : std::string(command);
        // Walking onto an open house keeps the house as the target so CheckMoveConditions knows
        // whether a person enters it or stays inside it.
        const std::uint32_t us = unit ? w.slot(unit) : sim::World::kNoSlot;
        const bool keep_open_house = w.kind(s) == sim::ObjectKind::OpenHouse && us != sim::World::kNoSlot &&
                                     w.kind(us) == sim::ObjectKind::Person && !name.empty();
        if (name.empty() || (!keep_open_house && !moving.empty() && same(name, moving))) {
            continue; // nothing takes it, or only walking there: look behind it
        }
        TargetCheck check = check_target(host, sim, name, unit, on, position);
        if (check.valid) {
            return {on, std::move(name), std::move(check)};
        }
    }
    return {};
}

} // namespace oe::script

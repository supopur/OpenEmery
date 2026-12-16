#include "oe/editor/light_edit.hpp"

#include "oe/model/light_convert.hpp"

#include <algorithm>

namespace oe::editor {
namespace {

constexpr std::size_t kNone = static_cast<std::size_t>(-1);

bool fits(std::string_view name) {
    return !name.empty() && name.size() <= model::kMaxLightName;
}

template <class T> LightChange changed(const T& before, T after, std::size_t i) {
    return {LightItem(before), LightItem(std::move(after)), static_cast<std::uint32_t>(i)};
}
template <class T> LightChange added(T item, std::size_t i) {
    return {std::nullopt, LightItem(std::move(item)), static_cast<std::uint32_t>(i)};
}
template <class T> LightChange removed(const T& item, std::size_t i) {
    return {LightItem(item), std::nullopt, static_cast<std::uint32_t>(i)};
}

bool contains(const std::vector<std::string>& list, std::string_view name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

// Each `from` becomes `to`, or goes if `to` is empty.
bool replace(std::vector<std::string>& list, const std::string& from, const std::string& to) {
    bool did = false;
    for (std::size_t i = 0; i < list.size();) {
        if (list[i] != from) {
            ++i;
            continue;
        }
        did = true;
        if (to.empty()) {
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            list[i++] = to;
        }
    }
    return did;
}

std::uint64_t mask_of(std::uint32_t steps) {
    return steps >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << steps) - 1;
}

// The rows and groups that name a light, with it renamed or (to "") taken out. Rows left without
// lights go.
void follow_light(const model::LightSetup& s, const std::string& from, const std::string& to,
                  std::vector<LightChange>& out) {
    for (std::size_t i = 0; i < s.patterns.size(); ++i) {
        model::StepPattern p = s.patterns[i];
        bool did = false;
        for (model::PatternRow& r : p.rows) {
            did = replace(r.lights, from, to) || did;
        }
        std::erase_if(p.rows, [](const model::PatternRow& r) { return r.lights.empty(); });
        if (did) {
            out.push_back(changed(s.patterns[i], std::move(p), i));
        }
    }
    for (std::size_t i = 0; i < s.groups.size(); ++i) {
        model::LightGroupDef g = s.groups[i];
        if (replace(g.lights, from, to)) {
            out.push_back(changed(s.groups[i], std::move(g), i));
        }
    }
}

// Surfaces follow a light or beacon by its id; removed from the end so that places stay right.
void follow_surfaces(const model::LightSetup& s, const std::string& from, const std::string& to,
                     std::vector<LightChange>& out) {
    for (std::size_t i = s.surfaces.size(); i-- > 0;) {
        if (s.surfaces[i].light != from) {
            continue;
        }
        if (to.empty()) {
            out.push_back(removed(s.surfaces[i], i));
        } else {
            model::GlowSurface g = s.surfaces[i];
            g.light = to;
            out.push_back(changed(s.surfaces[i], std::move(g), i));
        }
    }
}

std::string swapped_side(std::string name) {
    const auto swap = [&](std::string_view a, std::string_view b) {
        if (const auto at = name.find(a); at != std::string::npos) {
            name.replace(at, a.size(), b);
            return true;
        }
        return false;
    };
    if (!swap("left", "right") && !swap("right", "left")) {
        if (name.ends_with("_l")) {
            name.back() = 'r';
        } else if (name.ends_with("_r")) {
            name.back() = 'l';
        }
    }
    return name;
}

const char* legacy_prefix(model::LightGroup group) {
    switch (group) {
    case model::LightGroup::Blue:
        return "blue_";
    case model::LightGroup::Special:
        return "special_";
    case model::LightGroup::Head:
        return "head_";
    case model::LightGroup::Brake:
        return "brake_";
    case model::LightGroup::BlinkerLeft:
        return "blinker_left_";
    case model::LightGroup::BlinkerRight:
        return "blinker_right_";
    default:
        return "lamp_";
    }
}

template <class Taken> std::string numbered(std::string_view wanted, const Taken& taken) {
    std::string base(wanted.substr(0, model::kMaxLightName - 6));
    if (base.empty()) {
        base = "new";
    }
    std::string name = base;
    for (int n = 2; taken(name); ++n) {
        name = base + "_" + std::to_string(n);
    }
    return name;
}

} // namespace

int default_group_priority(std::string_view name) {
    if (name == "stage1") {
        return 1;
    }
    if (name == "stage2") {
        return 2;
    }
    if (name == "stage3") {
        return 3;
    }
    return name.starts_with("ta_") ? 10 : 0;
}

Vec3 lamp_position(const model::Light& lamp) {
    if (lamp.corona || lamp.polygons.empty()) {
        return lamp.position;
    }
    Vec3 sum{};
    std::size_t n = 0;
    for (const model::LitPolygon& p : lamp.polygons) {
        for (const Vec3& v : p.points) {
            sum = {sum.x + v.x, sum.y + v.y, sum.z + v.z};
            ++n;
        }
    }
    const float by = n == 0 ? 1.0f : 1.0f / static_cast<float>(n);
    return n == 0 ? lamp.position : Vec3{sum.x * by, sum.y * by, sum.z * by};
}

bool LightEdit::push(std::vector<LightChange> changes, std::string label, std::uint64_t gesture) {
    std::erase_if(changes, [](const LightChange& c) {
        return c.before && c.after && same_light_item(*c.before, *c.after);
    });
    if (changes.empty()) {
        return false;
    }
    if (gesture == 0) {
        history_.seal();
    }
    history_.push(light_command(std::move(changes), std::move(label), gesture));
    if (gesture == 0) {
        history_.seal();
    }
    return true;
}

bool LightEdit::light_id_free(std::string_view id, std::size_t light, std::size_t beacon) const {
    const model::LightSetup& s = setup();
    for (std::size_t i = 0; i < s.lights.size(); ++i) {
        if (i != light && s.lights[i].id == id) {
            return false;
        }
    }
    for (std::size_t i = 0; i < s.beacons.size(); ++i) {
        if (i != beacon && s.beacons[i].id == id) {
            return false;
        }
    }
    return true;
}

std::string LightEdit::unique_light_id(std::string_view wanted) const {
    return numbered(wanted, [&](const std::string& id) { return !light_id_free(id, kNone, kNone); });
}

std::string LightEdit::unique_pattern_id(std::string_view wanted) const {
    return numbered(wanted, [&](const std::string& id) {
        return std::any_of(setup().patterns.begin(), setup().patterns.end(),
                           [&](const model::StepPattern& p) { return p.id == id; });
    });
}

std::string LightEdit::unique_group_name(std::string_view wanted) const {
    return numbered(wanted, [&](const std::string& name) {
        return std::any_of(setup().groups.begin(), setup().groups.end(),
                           [&](const model::LightGroupDef& g) { return g.name == name; });
    });
}

// --- Lights ------------------------------------------------------------------------------------

bool LightEdit::set_light(std::size_t i, model::SetupLight light, std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    if (i >= s.lights.size() || !fits(light.id) || !light_id_free(light.id, i, kNone) ||
        (light.legacy.empty() && !light.position)) {
        return false;
    }
    std::vector<LightChange> changes{changed(s.lights[i], light, i)};
    if (light.id != s.lights[i].id) {
        follow_light(s, s.lights[i].id, light.id, changes);
        follow_surfaces(s, s.lights[i].id, light.id, changes);
        gesture = 0; // a rename is a step of its own
    }
    return push(std::move(changes), "Change light " + light.id, gesture);
}

std::optional<std::size_t> LightEdit::add_light(model::SetupLight light, std::string_view label) {
    const std::size_t at = setup().lights.size();
    if (at >= model::kMaxSetupLights || (light.legacy.empty() && !light.position)) {
        return std::nullopt;
    }
    light.id = unique_light_id(light.id.empty() ? "light" : light.id);
    push({added(std::move(light), at)}, std::string(label));
    return at;
}

std::size_t LightEdit::take_over(std::span<const model::Light> legacy) {
    const model::LightSetup& s = setup();
    std::vector<LightChange> changes;
    std::vector<std::uint32_t> taken;
    std::vector<std::string> names;
    for (const model::SetupLight& l : s.lights) {
        taken.insert(taken.end(), l.legacy.begin(), l.legacy.end());
    }
    std::size_t at = s.lights.size();
    for (const model::Light& l : legacy) {
        if (at >= model::kMaxSetupLights || std::find(taken.begin(), taken.end(), l.id) != taken.end()) {
            continue;
        }
        taken.push_back(l.id); // lamps of one id share a switch
        model::SetupLight entry;
        entry.id = numbered(legacy_prefix(l.group) + std::to_string(l.id), [&](const std::string& id) {
            return !light_id_free(id, kNone, kNone) || contains(names, id);
        });
        entry.legacy = {l.id};
        names.push_back(entry.id);
        changes.push_back(added(std::move(entry), at++));
    }
    const std::size_t made = changes.size();
    push(std::move(changes), made == 1 ? "Take over a lamp" : "Take over " + std::to_string(made) + " lamps");
    return made;
}

bool LightEdit::remove_light(std::size_t i) {
    const model::LightSetup& s = setup();
    if (i >= s.lights.size()) {
        return false;
    }
    const std::string id = s.lights[i].id;
    std::vector<LightChange> changes;
    follow_light(s, id, "", changes);
    follow_surfaces(s, id, "", changes);
    changes.push_back(removed(s.lights[i], i));
    return push(std::move(changes), "Remove light " + id);
}

std::optional<std::size_t> LightEdit::mirror_light(std::size_t i, Vec3 position) {
    const model::LightSetup& s = setup();
    if (i >= s.lights.size() || s.lights.size() >= model::kMaxSetupLights) {
        return std::nullopt;
    }
    const std::string from = s.lights[i].id;
    model::SetupLight copy = s.lights[i];
    copy.legacy.clear(); // the lamps stay where they are: the other side gets a light of its own
    copy.position = Vec3{position.x, -position.y, position.z};
    if (copy.direction) {
        copy.direction->y = -copy.direction->y;
    }
    copy.id = unique_light_id(swapped_side(from));
    const std::string to = copy.id;
    const std::size_t at = s.lights.size();
    std::vector<LightChange> changes{added(std::move(copy), at)};
    for (std::size_t p = 0; p < s.patterns.size(); ++p) {
        model::StepPattern next = s.patterns[p];
        for (model::PatternRow& r : next.rows) {
            if (contains(r.lights, from)) {
                r.lights.push_back(to);
            }
        }
        changes.push_back(changed(s.patterns[p], std::move(next), p));
    }
    for (std::size_t g = 0; g < s.groups.size(); ++g) {
        model::LightGroupDef next = s.groups[g];
        if (contains(next.lights, from)) {
            next.lights.push_back(to);
        }
        changes.push_back(changed(s.groups[g], std::move(next), g));
    }
    push(std::move(changes), "Mirror light " + from);
    return at;
}

// --- Beacons -----------------------------------------------------------------------------------

bool LightEdit::set_beacon(std::size_t i, model::Beacon beacon, std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    if (i >= s.beacons.size() || !fits(beacon.id) || !light_id_free(beacon.id, kNone, i)) {
        return false;
    }
    std::vector<LightChange> changes{changed(s.beacons[i], beacon, i)};
    if (beacon.id != s.beacons[i].id) {
        follow_surfaces(s, s.beacons[i].id, beacon.id, changes);
        gesture = 0;
    }
    // A group the beacon names exists.
    std::size_t at = s.groups.size();
    for (const std::string& name : beacon.groups) {
        if (fits(name) && at < model::kMaxSetupGroups &&
            std::none_of(
                s.groups.begin(), s.groups.end(),
                [&](const model::LightGroupDef& g) { return g.name == name; })) {
            changes.push_back(added(model::LightGroupDef{name, default_group_priority(name), {}, {}}, at++));
        }
    }
    return push(std::move(changes), "Change beacon " + beacon.id, gesture);
}

std::optional<std::size_t> LightEdit::add_beacon(model::Beacon beacon, std::string_view label) {
    const model::LightSetup& s = setup();
    const std::size_t at = s.beacons.size();
    if (at >= model::kMaxSetupBeacons) {
        return std::nullopt;
    }
    beacon.id = unique_light_id(beacon.id.empty() ? "beacon" : beacon.id);
    std::vector<LightChange> changes;
    std::size_t group = s.groups.size();
    for (const std::string& name : beacon.groups) {
        if (fits(name) && group < model::kMaxSetupGroups &&
            std::none_of(
                s.groups.begin(), s.groups.end(),
                [&](const model::LightGroupDef& g) { return g.name == name; })) {
            changes.push_back(
                added(model::LightGroupDef{name, default_group_priority(name), {}, {}}, group++));
        }
    }
    changes.push_back(added(std::move(beacon), at));
    push(std::move(changes), std::string(label));
    return at;
}

bool LightEdit::remove_beacon(std::size_t i) {
    const model::LightSetup& s = setup();
    if (i >= s.beacons.size()) {
        return false;
    }
    const std::string id = s.beacons[i].id;
    std::vector<LightChange> changes;
    follow_surfaces(s, id, "", changes);
    changes.push_back(removed(s.beacons[i], i));
    return push(std::move(changes), "Remove beacon " + id);
}

std::optional<std::size_t> LightEdit::mirror_beacon(std::size_t i) {
    if (i >= setup().beacons.size()) {
        return std::nullopt;
    }
    model::Beacon copy = setup().beacons[i];
    copy.position.y = -copy.position.y;
    copy.rpm = -copy.rpm;
    copy.start = -copy.start;
    if (copy.angle) {
        copy.angle = -*copy.angle;
    }
    if (copy.sweep) {
        copy.sweep = std::array<float, 2>{-(*copy.sweep)[1], -(*copy.sweep)[0]};
    }
    copy.replaces.clear();
    copy.id = swapped_side(copy.id);
    return add_beacon(std::move(copy), "Mirror beacon " + setup().beacons[i].id);
}

// --- Patterns ----------------------------------------------------------------------------------

std::optional<std::size_t> LightEdit::add_pattern(std::uint32_t steps, float bpm) {
    const std::size_t at = setup().patterns.size();
    if (at >= model::kMaxSetupPatterns) {
        return std::nullopt;
    }
    model::StepPattern p;
    p.id = unique_pattern_id("pattern");
    p.steps = std::clamp(steps, 1u, model::kMaxPatternSteps);
    p.bpm = std::clamp(bpm, 1.0f, 60000.0f);
    push({added(std::move(p), at)}, "Add pattern");
    return at;
}

bool LightEdit::set_pattern(std::size_t i, model::StepPattern pattern, std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    if (i >= s.patterns.size() || !fits(pattern.id) || pattern.steps < 1 ||
        pattern.steps > model::kMaxPatternSteps || !(pattern.bpm >= 1 && pattern.bpm <= 60000) ||
        pattern.rows.size() > model::kMaxPatternRows) {
        return false;
    }
    for (std::size_t p = 0; p < s.patterns.size(); ++p) {
        if (p != i && s.patterns[p].id == pattern.id) {
            return false;
        }
    }
    for (model::PatternRow& r : pattern.rows) {
        if (r.lights.empty()) {
            return false;
        }
        r.on &= mask_of(pattern.steps);
    }
    std::vector<LightChange> changes{changed(s.patterns[i], pattern, i)};
    if (pattern.id != s.patterns[i].id) {
        for (std::size_t g = 0; g < s.groups.size(); ++g) {
            model::LightGroupDef next = s.groups[g];
            if (replace(next.patterns, s.patterns[i].id, pattern.id)) {
                changes.push_back(changed(s.groups[g], std::move(next), g));
            }
        }
        gesture = 0;
    }
    return push(std::move(changes), "Change pattern " + pattern.id, gesture);
}

bool LightEdit::remove_pattern(std::size_t i) {
    const model::LightSetup& s = setup();
    if (i >= s.patterns.size()) {
        return false;
    }
    const std::string id = s.patterns[i].id;
    std::vector<LightChange> changes;
    for (std::size_t g = 0; g < s.groups.size(); ++g) {
        model::LightGroupDef next = s.groups[g];
        if (replace(next.patterns, id, "")) {
            changes.push_back(changed(s.groups[g], std::move(next), g));
        }
    }
    changes.push_back(removed(s.patterns[i], i));
    return push(std::move(changes), "Remove pattern " + id);
}

bool LightEdit::set_steps(std::size_t pattern, std::uint32_t steps) {
    if (pattern >= setup().patterns.size()) {
        return false;
    }
    model::StepPattern next = setup().patterns[pattern];
    next.steps = std::clamp(steps, 1u, model::kMaxPatternSteps);
    return set_pattern(pattern, std::move(next));
}

bool LightEdit::set_cell(std::size_t pattern, std::size_t row, std::uint32_t step, bool on,
                         std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    if (pattern >= s.patterns.size() || row >= s.patterns[pattern].rows.size() ||
        step >= s.patterns[pattern].steps) {
        return false;
    }
    model::StepPattern next = s.patterns[pattern];
    const std::uint64_t bit = std::uint64_t{1} << step;
    next.rows[row].on = on ? next.rows[row].on | bit : next.rows[row].on & ~bit;
    return set_pattern(pattern, std::move(next), gesture);
}

bool LightEdit::add_row(std::size_t pattern, model::PatternRow row) {
    if (pattern >= setup().patterns.size() || row.lights.empty()) {
        return false;
    }
    model::StepPattern next = setup().patterns[pattern];
    next.rows.push_back(std::move(row));
    return set_pattern(pattern, std::move(next));
}

bool LightEdit::remove_row(std::size_t pattern, std::size_t row) {
    if (pattern >= setup().patterns.size() || row >= setup().patterns[pattern].rows.size()) {
        return false;
    }
    model::StepPattern next = setup().patterns[pattern];
    next.rows.erase(next.rows.begin() + static_cast<std::ptrdiff_t>(row));
    return set_pattern(pattern, std::move(next));
}

bool LightEdit::add_wigwag(std::size_t pattern, std::span<const model::Light> legacy, bool tail) {
    if (pattern >= setup().patterns.size()) {
        return false;
    }
    const model::LightGroup group = tail ? model::LightGroup::Brake : model::LightGroup::Head;
    // The ids of the lamps on one side only (+y is the vehicle's left).
    std::vector<model::Light> lamps;
    std::vector<std::uint32_t> left, right;
    for (const model::Light& l : legacy) {
        if (l.group != group) {
            continue;
        }
        const bool one_side = std::all_of(legacy.begin(), legacy.end(), [&](const model::Light& other) {
            return other.id != l.id || (lamp_position(other).y > 0) == (lamp_position(l).y > 0);
        });
        std::vector<std::uint32_t>& side = lamp_position(l).y > 0 ? left : right;
        if (one_side && std::find(side.begin(), side.end(), l.id) == side.end()) {
            side.push_back(l.id);
            lamps.push_back(l);
        }
    }
    if (left.empty() || right.empty()) {
        return false;
    }
    history_.seal();
    history_.begin(tail ? "Add tail wig-wag" : "Add head wig-wag");
    take_over(lamps);
    model::StepPattern next = setup().patterns[pattern];
    const std::uint32_t half = std::max(1u, next.steps / 2);
    const auto row = [&](const std::vector<std::uint32_t>& ids, model::WigWag wigwag, std::uint64_t on) {
        model::PatternRow r{{}, wigwag, on};
        for (const model::SetupLight& l : setup().lights) {
            if (std::any_of(l.legacy.begin(), l.legacy.end(), [&](std::uint32_t id) {
                    return std::find(ids.begin(), ids.end(), id) != ids.end();
                })) {
                r.lights.push_back(l.id);
            }
        }
        next.rows.push_back(std::move(r));
    };
    row(left, tail ? model::WigWag::TailLeft : model::WigWag::HeadLeft, mask_of(half));
    row(right, tail ? model::WigWag::TailRight : model::WigWag::HeadRight,
        mask_of(next.steps) & ~mask_of(half));
    const bool ok = set_pattern(pattern, std::move(next));
    if (ok) {
        history_.end();
    } else {
        history_.abort();
    }
    return ok;
}

// --- Groups and settings -----------------------------------------------------------------------

std::optional<std::size_t> LightEdit::add_group(std::string_view name) {
    const std::size_t at = setup().groups.size();
    if (at >= model::kMaxSetupGroups || !fits(name)) {
        return std::nullopt;
    }
    const std::string unique = unique_group_name(name);
    push({added(model::LightGroupDef{unique, default_group_priority(unique), {}, {}}, at)},
         "Add group " + unique);
    return at;
}

bool LightEdit::set_group(std::size_t i, model::LightGroupDef group, std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    if (i >= s.groups.size() || !fits(group.name)) {
        return false;
    }
    for (std::size_t g = 0; g < s.groups.size(); ++g) {
        if (g != i && s.groups[g].name == group.name) {
            return false;
        }
    }
    group.priority = std::clamp(group.priority, -1000, 1000);
    std::vector<LightChange> changes{changed(s.groups[i], group, i)};
    const std::string& old = s.groups[i].name;
    if (group.name != old) {
        for (std::size_t b = 0; b < s.beacons.size(); ++b) {
            model::Beacon next = s.beacons[b];
            if (replace(next.groups, old, group.name)) {
                changes.push_back(changed(s.beacons[b], std::move(next), b));
            }
        }
        LightSettings before{s.sync, s.blue_switch}, after = before;
        if (replace(after.blue_switch, old, group.name)) {
            changes.push_back(changed(before, after, 0));
        }
        gesture = 0;
    }
    return push(std::move(changes), "Change group " + group.name, gesture);
}

bool LightEdit::remove_group(std::size_t i) {
    const model::LightSetup& s = setup();
    if (i >= s.groups.size()) {
        return false;
    }
    const std::string name = s.groups[i].name;
    std::vector<LightChange> changes;
    for (std::size_t b = 0; b < s.beacons.size(); ++b) {
        model::Beacon next = s.beacons[b];
        if (replace(next.groups, name, "")) {
            changes.push_back(changed(s.beacons[b], std::move(next), b));
        }
    }
    LightSettings before{s.sync, s.blue_switch}, after = before;
    if (replace(after.blue_switch, name, "")) {
        changes.push_back(changed(before, after, 0));
    }
    changes.push_back(removed(s.groups[i], i));
    return push(std::move(changes), "Remove group " + name);
}

bool LightEdit::set_settings(LightSettings settings) {
    const LightSettings before{setup().sync, setup().blue_switch};
    return push({changed(before, std::move(settings), 0)}, "Change light settings");
}

bool LightEdit::convert(std::span<const model::Light> legacy) {
    const model::LightSetup next = model::convert_legacy_lights(legacy);
    if (next.lights.empty()) {
        return false;
    }
    const model::LightSetup& s = setup();
    std::vector<LightChange> changes;
    for (std::size_t i = s.surfaces.size(); i-- > 0;) {
        if (std::any_of(s.lights.begin(), s.lights.end(),
                        [&](const model::SetupLight& l) { return l.id == s.surfaces[i].light; })) {
            changes.push_back(removed(s.surfaces[i], i));
        }
    }
    for (std::size_t i = s.patterns.size(); i-- > 0;) {
        changes.push_back(removed(s.patterns[i], i));
    }
    for (std::size_t i = s.groups.size(); i-- > 0;) {
        changes.push_back(removed(s.groups[i], i));
    }
    for (std::size_t i = s.lights.size(); i-- > 0;) {
        changes.push_back(removed(s.lights[i], i));
    }
    for (std::size_t i = 0; i < next.lights.size(); ++i) {
        changes.push_back(added(next.lights[i], i));
    }
    for (std::size_t i = 0; i < next.patterns.size(); ++i) {
        changes.push_back(added(next.patterns[i], i));
    }
    std::vector<model::LightGroupDef> groups = next.groups;
    for (const model::Beacon& b : s.beacons) { // the groups the beacons are switched by stay
        for (const std::string& name : b.groups) {
            if (groups.size() < model::kMaxSetupGroups &&
                std::none_of(groups.begin(), groups.end(),
                             [&](const model::LightGroupDef& g) { return g.name == name; })) {
                groups.push_back({name, default_group_priority(name), {}, {}});
            }
        }
    }
    for (std::size_t i = 0; i < groups.size(); ++i) {
        changes.push_back(added(groups[i], i));
    }
    changes.push_back(
        changed(LightSettings{s.sync, s.blue_switch}, LightSettings{s.sync, next.blue_switch}, 0));
    return push(std::move(changes), "Convert the legacy lights");
}

// --- Problems ----------------------------------------------------------------------------------

std::vector<std::string> light_problems(const model::LightSetup& s, std::span<const model::Light> legacy) {
    std::vector<std::string> out;
    const auto grouped_pattern = [&](const std::string& id) {
        return std::any_of(s.groups.begin(), s.groups.end(),
                           [&](const model::LightGroupDef& g) { return contains(g.patterns, id); });
    };
    for (const model::SetupLight& l : s.lights) {
        bool shown = std::any_of(s.groups.begin(), s.groups.end(),
                                 [&](const model::LightGroupDef& g) { return contains(g.lights, l.id); });
        for (const model::StepPattern& p : s.patterns) {
            shown = shown || (grouped_pattern(p.id) &&
                              std::any_of(p.rows.begin(), p.rows.end(), [&](const model::PatternRow& r) {
                                  return contains(r.lights, l.id);
                              }));
        }
        if (!shown) {
            out.push_back("light " + l.id + " is in no group: it stays dark");
        }
        for (const std::uint32_t id : l.legacy) {
            if (std::none_of(legacy.begin(), legacy.end(),
                             [&](const model::Light& x) { return x.id == id; })) {
                out.push_back("light " + l.id + " takes over lamp " + std::to_string(id) +
                              ", which the prototype does not have");
            }
        }
    }
    for (const model::Beacon& b : s.beacons) {
        if (b.groups.empty()) {
            out.push_back("beacon " + b.id + " is in no group: nothing switches it on");
        }
    }
    for (const model::StepPattern& p : s.patterns) {
        if (!grouped_pattern(p.id)) {
            out.push_back("pattern " + p.id + " is in no group");
        }
    }
    return out;
}

} // namespace oe::editor

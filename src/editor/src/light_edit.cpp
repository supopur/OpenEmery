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

int stage_rank(std::string_view name) {
    return name == "stage3" ? 3 : name == "stage2" ? 2 : name == "stage1" ? 1 : 0;
}

std::string top_stage(const std::vector<model::LightGroupDef>& groups, std::string_view but = {}) {
    std::string top;
    for (const model::LightGroupDef& g : groups) {
        if (g.name != but && stage_rank(g.name) > stage_rank(top)) {
            top = g.name;
        }
    }
    return top;
}

// The legacy blue light switch turns on the highest stage unless the user chose otherwise. The
// sidecar always says what it does, so a new stage has to be written into it.
void follow_blue_switch(const model::LightSetup& s, const std::string& group, std::vector<LightChange>& out) {
    const std::string top = top_stage(s.groups);
    const bool follows =
        top.empty() ? s.blue_switch.empty()
                    : s.blue_switch == std::vector<std::string>{top} && stage_rank(group) > stage_rank(top);
    if (stage_rank(group) != 0 && follows) {
        out.push_back(changed(LightSettings{s.sync, s.blue_switch}, LightSettings{s.sync, {group}}, 0));
    }
}

// The groups of `names` that are not there yet.
void add_named_groups(const model::LightSetup& s, const std::vector<std::string>& names,
                      std::vector<LightChange>& out) {
    std::size_t at = s.groups.size();
    std::string stage;
    for (const std::string& name : names) {
        if (fits(name) && at < model::kMaxSetupGroups &&
            std::none_of(
                s.groups.begin(), s.groups.end(),
                [&](const model::LightGroupDef& g) { return g.name == name; })) {
            out.push_back(added(model::LightGroupDef{name, default_group_priority(name), {}, {}}, at++));
            if (stage_rank(name) > stage_rank(stage)) {
                stage = name;
            }
        }
    }
    follow_blue_switch(s, stage, out);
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

namespace {

// The polygons and the quad of the lamps `light` takes over, where it has none of its own.
void copy_surfaces(model::SetupLight& light, std::span<const model::Light> legacy) {
    const bool polygons = light.polygons.empty(), glow = !light.glow;
    for (const model::Light& lamp : legacy) {
        if (std::find(light.legacy.begin(), light.legacy.end(), lamp.id) == light.legacy.end()) {
            continue;
        }
        for (const model::LitPolygon& p : lamp.polygons) {
            if (polygons && p.points.size() >= 3 && light.polygons.size() < model::kMaxSetupPolygons) {
                light.polygons.push_back(p);
                // The sidecar holds no more points of one polygon than this.
                light.polygons.back().points.resize(std::min(p.points.size(), model::kMaxPolygonPoints));
            }
        }
        if (glow && !light.glow) {
            light.glow = lamp.glow;
        }
    }
}

} // namespace

bool LightEdit::own_surfaces(std::size_t i, std::span<const model::Light> legacy) {
    if (i >= setup().lights.size()) {
        return false;
    }
    model::SetupLight light = setup().lights[i];
    copy_surfaces(light, legacy);
    return set_light(i, std::move(light));
}

bool LightEdit::add_polygon(std::size_t i, model::LitPolygon polygon, std::span<const model::Light> legacy) {
    if (i >= setup().lights.size() || polygon.points.size() < 3 ||
        polygon.points.size() > model::kMaxPolygonPoints) {
        return false;
    }
    model::SetupLight light = setup().lights[i];
    if (light.polygons.empty()) {
        model::SetupLight own = light;
        copy_surfaces(own, legacy);
        light.polygons = std::move(own.polygons);
    }
    if (light.polygons.size() >= model::kMaxSetupPolygons) {
        return false;
    }
    light.polygons.push_back(std::move(polygon));
    return set_light(i, std::move(light));
}

// --- Moved lamps -------------------------------------------------------------------------------

bool LightEdit::set_move(std::uint32_t legacy, std::optional<std::uint32_t> index, Vec3 position,
                         std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    // The last move that fits a lamp wins, so only the last one of this kind is changed.
    for (std::size_t i = s.moves.size(); i-- > 0;) {
        if (s.moves[i].legacy == legacy && s.moves[i].index == index) {
            model::LightMove next = s.moves[i];
            next.position = position;
            return push({changed(s.moves[i], next, i)}, "Move lamp " + std::to_string(legacy), gesture);
        }
    }
    if (s.moves.size() >= model::kMaxLightMoves) {
        return false;
    }
    return push({added(model::LightMove{legacy, index, position}, s.moves.size())},
                "Move lamp " + std::to_string(legacy), gesture);
}

bool LightEdit::remove_moves(std::uint32_t legacy) {
    const model::LightSetup& s = setup();
    std::vector<LightChange> changes;
    for (std::size_t i = s.moves.size(); i-- > 0;) {
        if (s.moves[i].legacy == legacy) {
            changes.push_back(removed(s.moves[i], i));
        }
    }
    return push(std::move(changes), "Put back lamp " + std::to_string(legacy));
}

std::uint32_t lamp_instance(std::span<const model::Light> lamps, std::size_t at) {
    std::uint32_t before = 0;
    for (std::size_t i = 0; i < at && i < lamps.size(); ++i) {
        before += lamps[i].id == lamps[at].id ? 1u : 0u;
    }
    return before;
}

std::uint32_t lamp_count(std::span<const model::Light> lamps, std::uint32_t id) {
    return static_cast<std::uint32_t>(
        std::count_if(lamps.begin(), lamps.end(), [&](const model::Light& l) { return l.id == id; }));
}

Vec3 lamp_place(const model::LightSetup& setup, std::span<const model::Light> lamps, std::size_t at) {
    if (at >= lamps.size()) {
        return {};
    }
    const std::uint32_t instance = lamp_instance(lamps, at);
    Vec3 out = lamp_position(lamps[at]);
    for (const model::LightMove& m : setup.moves) {
        if (m.legacy == lamps[at].id && (!m.index || *m.index == instance)) {
            out = m.position;
        }
    }
    return out;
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
    for (model::LitPolygon& polygon : copy.polygons) {
        for (Vec3& v : polygon.points) {
            v.y = -v.y;
        }
    }
    if (copy.glow) {
        // Left and right corners change places too, so that the texture is not turned over.
        const std::array<Vec3, 4> c = copy.glow->corners;
        for (const auto& [to, from_corner] : {std::pair{0, 1}, {1, 0}, {2, 3}, {3, 2}}) {
            copy.glow->corners[static_cast<std::size_t>(to)] = {c[static_cast<std::size_t>(from_corner)].x,
                                                                -c[static_cast<std::size_t>(from_corner)].y,
                                                                c[static_cast<std::size_t>(from_corner)].z};
        }
    }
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
    add_named_groups(s, beacon.groups, changes); // a group the beacon names exists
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
    add_named_groups(s, beacon.groups, changes);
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
    std::vector<LightChange> changes;
    add_named_groups(setup(), {unique}, changes);
    push(std::move(changes), "Add group " + unique);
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
        // The switch moves down to the highest stage left, rather than to nothing.
        if (const std::string top = top_stage(s.groups, name); after.blue_switch.empty() && !top.empty()) {
            after.blue_switch = {top};
        }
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

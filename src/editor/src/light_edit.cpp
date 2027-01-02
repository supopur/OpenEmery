#include "oe/editor/light_edit.hpp"

#include "oe/model/light_convert.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>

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
LightSettings settings_of(const model::LightSetup& s) {
    return {s.sync, s.blue_switch, s.hidden};
}

void follow_blue_switch(const model::LightSetup& s, const std::string& group, std::vector<LightChange>& out) {
    const std::string top = top_stage(s.groups);
    const bool follows =
        top.empty() ? s.blue_switch.empty()
                    : s.blue_switch == std::vector<std::string>{top} && stage_rank(group) > stage_rank(top);
    if (stage_rank(group) != 0 && follows) {
        out.push_back(changed(settings_of(s), LightSettings{s.sync, {group}, s.hidden}, 0));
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

bool LightEdit::push(std::vector<LightChange> changes, std::string label, std::uint64_t gesture,
                     bool keep_unchanged) {
    const auto same = [](const LightChange& c) {
        return c.before && c.after && same_light_item(*c.before, *c.after);
    };
    if (!keep_unchanged || gesture == 0) {
        std::erase_if(changes, same);
    }
    if (changes.empty() || std::all_of(changes.begin(), changes.end(), same)) {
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

// --- Lamps and properties ------------------------------------------------------------------------

namespace {

std::uint32_t next_lamp_id(std::span<const model::Light> lamps) {
    std::uint32_t next = 0;
    for (const model::Light& l : lamps) {
        next = std::max(next, l.id + 1);
    }
    return next;
}

void mirror_shapes_y(std::vector<model::LitPolygon>& polygons, std::optional<model::GroundGlow>& glow) {
    for (model::LitPolygon& polygon : polygons) {
        for (Vec3& v : polygon.points) {
            v.y = -v.y;
        }
        std::reverse(polygon.points.begin(), polygon.points.end()); // it still faces out
    }
    if (glow) {
        // Left and right corners change places too, so that the texture is not turned over.
        const std::array<Vec3, 4> c = glow->corners;
        for (const auto& [to, from_corner] : {std::pair{0, 1}, {1, 0}, {2, 3}, {3, 2}}) {
            glow->corners[static_cast<std::size_t>(to)] = {c[static_cast<std::size_t>(from_corner)].x,
                                                          -c[static_cast<std::size_t>(from_corner)].y,
                                                          c[static_cast<std::size_t>(from_corner)].z};
        }
    }
}

} // namespace

bool LightEdit::change_lamps(std::span<const std::size_t> indices,
                             const std::function<void(model::Light&)>& edit, std::string_view label,
                             std::uint64_t gesture) {
    std::vector<LightChange> changes;
    const auto& lamps = document_.lamps();
    for (const std::size_t i : indices) {
        if (i >= lamps.size()) {
            continue;
        }
        model::Light next = lamps[i];
        edit(next);
        changes.push_back(changed(lamps[i], std::move(next), i));
    }
    return push(std::move(changes), std::string(label), gesture, gesture != 0);
}

bool LightEdit::remove_lamps(std::span<const std::size_t> indices) {
    const auto& lamps = document_.lamps();
    std::vector<std::size_t> gone(indices.begin(), indices.end());
    std::sort(gone.begin(), gone.end());
    gone.erase(std::unique(gone.begin(), gone.end()), gone.end());
    std::erase_if(gone, [&](std::size_t i) { return i >= lamps.size(); });
    if (gone.empty()) {
        return false;
    }
    // Ids that no lamp has any more.
    std::vector<std::uint32_t> lost;
    for (const std::size_t i : gone) {
        const std::uint32_t id = lamps[i].id;
        std::size_t left = 0;
        for (std::size_t k = 0; k < lamps.size(); ++k) {
            left += lamps[k].id == id && !std::binary_search(gone.begin(), gone.end(), k);
        }
        const bool stays = left > 0;
        if (!stays && std::find(lost.begin(), lost.end(), id) == lost.end()) {
            lost.push_back(id);
        }
    }
    history_.seal();
    history_.begin(gone.size() == 1 ? "Delete lamp" : "Delete " + std::to_string(gone.size()) + " lamps");
    std::vector<LightChange> changes;
    for (auto it = gone.rbegin(); it != gone.rend(); ++it) {
        changes.push_back(removed(lamps[*it], *it));
    }
    push(std::move(changes), "Delete lamps");
    std::vector<std::string> orphans;
    const model::LightSetup& s = setup();
    for (std::size_t i = 0; i < s.lights.size(); ++i) {
        model::SetupLight light = s.lights[i];
        const std::size_t before = light.legacy.size();
        std::erase_if(light.legacy, [&](std::uint32_t id) {
            return std::find(lost.begin(), lost.end(), id) != lost.end();
        });
        if (light.legacy.size() == before) {
            continue;
        }
        if (light.legacy.empty() && !light.position) {
            orphans.push_back(light.id);
        } else {
            push({changed(s.lights[i], std::move(light), i)}, "Delete lamps");
        }
    }
    if (!orphans.empty()) {
        remove(orphans);
    }
    history_.end();
    return true;
}

std::vector<std::size_t> LightEdit::duplicate_lamps(std::span<const std::size_t> indices) {
    const auto& lamps = document_.lamps();
    std::uint32_t next = next_lamp_id(lamps);
    std::vector<LightChange> changes;
    std::vector<std::size_t> made;
    std::size_t at = lamps.size();
    for (const std::size_t i : indices) {
        if (i < lamps.size() && at < 4096) {
            model::Light copy = lamps[i];
            copy.id = next++;
            changes.push_back(added(std::move(copy), at));
            made.push_back(at++);
        }
    }
    if (!push(std::move(changes), made.size() == 1 ? "Duplicate lamp" : "Duplicate lamps")) {
        made.clear();
    }
    return made;
}

std::optional<std::size_t> LightEdit::add_lamp(model::Light lamp, std::string_view label) {
    const auto& lamps = document_.lamps();
    if (lamps.size() >= 4096) {
        return std::nullopt;
    }
    lamp.id = next_lamp_id(lamps);
    const std::size_t at = lamps.size();
    return push({added(std::move(lamp), at)}, std::string(label)) ? std::optional<std::size_t>(at) : std::nullopt;
}

std::vector<std::size_t> LightEdit::mirror_lamps(std::span<const std::size_t> indices) {
    const auto& lamps = document_.lamps();
    std::uint32_t next = next_lamp_id(lamps);
    std::vector<LightChange> changes;
    std::vector<std::size_t> made;
    std::size_t at = lamps.size();
    for (const std::size_t i : indices) {
        if (i < lamps.size() && at < 4096) {
            model::Light copy = lamps[i];
            copy.id = next++;
            copy.position.y = -copy.position.y;
            if (copy.group == model::LightGroup::BlinkerLeft) {
                copy.group = model::LightGroup::BlinkerRight;
            } else if (copy.group == model::LightGroup::BlinkerRight) {
                copy.group = model::LightGroup::BlinkerLeft;
            }
            mirror_shapes_y(copy.polygons, copy.glow);
            changes.push_back(added(std::move(copy), at));
            made.push_back(at++);
        }
    }
    if (!push(std::move(changes), made.size() == 1 ? "Mirror lamp" : "Mirror lamps")) {
        made.clear();
    }
    return made;
}

namespace {

const model::PropertyNode* tree_node(const model::PropertyDocument& tree, const std::vector<std::uint32_t>& path) {
    const model::PropertyNode* n = &tree.root;
    for (const std::uint32_t i : path) {
        if (i >= n->children.size()) {
            return nullptr;
        }
        n = &n->children[i];
    }
    return n;
}

} // namespace

bool LightEdit::set_property(const std::vector<std::uint32_t>& path, std::size_t index,
                             model::PropertyValue value, std::uint64_t gesture) {
    const model::PropertyNode* node = tree_node(document_.definition().tree, path);
    if (!node || index >= node->properties.size() || node->properties[index].value.index() != value.index()) {
        return false;
    }
    const model::Property& old = node->properties[index];
    return push({changed(PropertyItem{path, old.key, old.value}, PropertyItem{path, old.key, std::move(value)}, index)},
                "Change " + old.key, gesture, gesture != 0);
}

bool LightEdit::add_property(const std::vector<std::uint32_t>& path, std::string key, model::PropertyValue value) {
    const model::PropertyNode* node = tree_node(document_.definition().tree, path);
    if (!node || key.empty() || node->find(key)) {
        return false;
    }
    const std::size_t at = node->properties.size();
    return push({added(PropertyItem{path, key, std::move(value)}, at)}, "Add " + key);
}

bool LightEdit::remove_property(const std::vector<std::uint32_t>& path, std::size_t index) {
    const model::PropertyNode* node = tree_node(document_.definition().tree, path);
    if (!node || index >= node->properties.size()) {
        return false;
    }
    const model::Property& old = node->properties[index];
    return push({removed(PropertyItem{path, old.key, old.value}, index)}, "Remove " + old.key);
}

// --- Lights ------------------------------------------------------------------------------------

bool LightEdit::set_mesh_light(const std::string& mesh, const std::string& light, float intensity,
                               std::uint64_t gesture) {
    if (mesh.empty() || mesh.size() > 1024 || !std::isfinite(intensity) || intensity < 0 || intensity > 20 ||
        (!light.empty() && light_id_free(light, kNone, kNone)))
        return false;
    const auto& links = setup().surfaces;
    model::GlowSurface link;
    link.mesh = mesh;
    link.light = light;
    link.intensity = intensity;
    for (std::size_t i = 0; i < links.size(); ++i) {
        const auto& before = links[i];
        if (before.mesh != mesh || !before.model.empty())
            continue;
        if (light.empty())
            return push({removed(before, i)}, "Unlink " + mesh);
        if (before.light == light && before.intensity == intensity)
            return false;
        link = before;
        link.light = light;
        link.intensity = intensity;
        return push({changed(before, std::move(link), i)}, "Change glow of " + mesh, gesture);
    }
    if (light.empty() || links.size() >= model::kMaxGlowSurfaces)
        return false;
    return push({added(std::move(link), links.size())}, "Link " + mesh);
}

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

LightShapes LightEdit::light_shapes(std::size_t i) const {
    if (i >= setup().lights.size()) {
        return {};
    }
    model::SetupLight light = setup().lights[i];
    copy_surfaces(light, document_.lamps());
    return {std::move(light.polygons), std::move(light.glow)};
}

LightShapes LightEdit::lamp_shapes(std::size_t i) const {
    return i < document_.lamps().size() ? LightShapes{document_.lamps()[i].polygons, document_.lamps()[i].glow}
                                        : LightShapes{};
}

bool LightEdit::set_light_shapes(std::size_t i, const LightShapes& shapes, std::string_view label,
                                 std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    if (i >= s.lights.size()) {
        return false;
    }
    const std::vector<model::Light>& lamps = document_.lamps();
    model::SetupLight next = s.lights[i];
    next.polygons = shapes.polygons;
    next.glow = shapes.glow;
    std::vector<LightChange> changes;
    for (std::size_t k = 0; k < lamps.size(); ++k) {
        if (std::find(next.legacy.begin(), next.legacy.end(), lamps[k].id) == next.legacy.end()) {
            continue;
        }
        model::Light lamp = lamps[k];
        if (shapes.polygons.empty()) {
            lamp.polygons.clear();
        }
        if (!shapes.glow) {
            lamp.glow.reset();
        }
        if (!(lamp == lamps[k])) {
            changes.push_back(changed(lamps[k], std::move(lamp), k));
        }
    }
    if (!changes.empty() && !next.position) { // it may have been where those polygons were
        next.position = light_place(s, lamps, next);
    }
    changes.insert(changes.begin(), changed(s.lights[i], std::move(next), i));
    return push(std::move(changes), std::string(label), gesture, gesture != 0);
}

bool LightEdit::set_lamp_shapes(std::size_t i, const LightShapes& shapes, std::string_view label,
                                std::uint64_t gesture) {
    return change_lamps(
        std::span(&i, 1),
        [&](model::Light& lamp) {
            lamp.polygons = shapes.polygons;
            lamp.glow = shapes.glow;
        },
        label, gesture);
}

// --- Transforms --------------------------------------------------------------------------------

namespace {

// Two decimals of a unit are a sixth of a millimetre: enough, and short in the file.
Vec3 rounded(Vec3 v) {
    const auto r = [](float x) { return std::round(x * 100) / 100; };
    return {r(v.x), r(v.y), r(v.z)};
}

template <class Item> void transform_shapes(Item& item, const std::function<Vec3(Vec3)>& point) {
    for (model::LitPolygon& polygon : item.polygons) {
        for (Vec3& v : polygon.points) {
            v = rounded(point(v));
        }
    }
    if (item.glow) {
        for (Vec3& v : item.glow->corners) {
            v = rounded(point(v));
        }
    }
}

// A lamp at the prototype's origin with nothing drawn there has no place: it is where its polygons
// are, and a place would pull its light away from them.
bool has_place(const model::Light& lamp) {
    return lamp.corona || lamp.polygons.empty() ||
           std::abs(lamp.position.x) + std::abs(lamp.position.y) + std::abs(lamp.position.z) > 1;
}

} // namespace

LightPose LightEdit::pose(std::span<const std::string> ids, std::span<const std::size_t> places) const {
    const model::LightSetup& s = setup();
    const std::vector<model::Light>& lamps = document_.lamps();
    LightPose out;
    std::vector<std::size_t> with(places.begin(), places.end());
    for (const model::SetupLight& l : s.lights) {
        if (std::find(ids.begin(), ids.end(), l.id) == ids.end()) {
            continue;
        }
        if (const auto at = light_place(s, lamps, l)) {
            out.lights.push_back({l, *at});
            for (std::size_t k = 0; k < lamps.size(); ++k) {
                if (std::find(l.legacy.begin(), l.legacy.end(), lamps[k].id) != l.legacy.end()) {
                    with.push_back(k);
                }
            }
        }
    }
    for (const model::Beacon& b : s.beacons) {
        if (std::find(ids.begin(), ids.end(), b.id) != ids.end()) {
            out.beacons.push_back(b);
        }
    }
    std::sort(with.begin(), with.end());
    with.erase(std::unique(with.begin(), with.end()), with.end());
    for (const std::size_t k : with) {
        if (k < lamps.size()) {
            out.lamps.emplace_back(k, lamps[k]);
        }
    }
    return out;
}

bool LightEdit::transform(const LightPose& from, const LightMotion& motion, bool origin_only,
                          std::string_view label, std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    const std::vector<model::Light>& lamps = document_.lamps();
    std::vector<LightChange> changes;
    for (const LightPose::Placed& was : from.lights) {
        const auto at = std::find_if(s.lights.begin(), s.lights.end(),
                                     [&](const model::SetupLight& l) { return l.id == was.light.id; });
        if (at == s.lights.end()) {
            continue;
        }
        model::SetupLight next = was.light;
        const Vec3 to = rounded(motion.point(was.place));
        const bool follows = !next.position; // it is where its lamp is
        if (origin_only ? !(to == rounded(was.place)) : !follows) {
            next.position = to;
        }
        if (!origin_only) {
            transform_shapes(next, motion.point);
        }
        if (motion.direction && next.direction) {
            next.direction = motion.direction(*next.direction);
        }
        changes.push_back(changed(*at, std::move(next), static_cast<std::size_t>(at - s.lights.begin())));
    }
    for (const model::Beacon& was : from.beacons) {
        const auto at =
            std::find_if(s.beacons.begin(), s.beacons.end(), [&](const model::Beacon& b) { return b.id == was.id; });
        if (at == s.beacons.end()) {
            continue;
        }
        model::Beacon next = was;
        next.position = rounded(motion.point(was.position));
        if (motion.heading != 0) { // its angles are from the front
            next.start += motion.heading;
            if (next.angle) {
                *next.angle += motion.heading;
            }
            if (next.sweep) {
                (*next.sweep)[0] += motion.heading;
                (*next.sweep)[1] += motion.heading;
            }
        }
        changes.push_back(changed(*at, std::move(next), static_cast<std::size_t>(at - s.beacons.begin())));
    }
    for (const auto& [k, was] : from.lamps) {
        if (k >= lamps.size() || lamps[k].id != was.id) {
            continue;
        }
        const bool of_light = std::any_of(from.lights.begin(), from.lights.end(), [&](const LightPose::Placed& l) {
            return std::find(l.light.legacy.begin(), l.light.legacy.end(), was.id) != l.light.legacy.end();
        });
        if (origin_only && of_light) {
            continue;
        }
        model::Light next = was;
        if (has_place(was)) {
            next.position = rounded(motion.point(was.position));
        }
        if (!origin_only) {
            transform_shapes(next, motion.point);
        }
        changes.push_back(changed(lamps[k], std::move(next), k));
    }
    return push(std::move(changes), std::string(label), gesture, true);
}

bool same_rgb(model::Color8 a, model::Color8 b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

void set_light_color(model::SetupLight& light, std::optional<model::Color8> color) {
    if (light.color && color) {
        const model::Color8 old = *light.color, now = *color;
        const auto follow = [&](model::Color8& c) {
            if (same_rgb(c, old)) {
                c = {now.r, now.g, now.b, c.a};
            }
        };
        for (model::LitPolygon& p : light.polygons) {
            follow(p.color);
        }
        if (light.glow) {
            follow(light.glow->color);
        }
    }
    light.color = color;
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
    taken.insert(taken.end(), s.hidden.begin(), s.hidden.end());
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

std::optional<std::size_t> LightEdit::mirror_light(std::size_t i, Vec3 position,
                                                   std::span<const model::Light> legacy) {
    const model::LightSetup& s = setup();
    if (i >= s.lights.size() || s.lights.size() >= model::kMaxSetupLights) {
        return std::nullopt;
    }
    const std::string from = s.lights[i].id;
    model::SetupLight copy = s.lights[i];
    if (!legacy.empty() && !copy.legacy.empty()) { // it looks like the lamps it no longer stands for
        const std::vector<std::string> one{from};
        if (LightClip looks = this->copy(one, legacy); !looks.lights.empty()) {
            copy = std::move(looks.lights.front());
        }
    }
    copy.legacy.clear(); // the lamps stay where they are: the other side gets a light of its own
    copy.position = Vec3{position.x, -position.y, position.z};
    mirror_shapes_y(copy.polygons, copy.glow);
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

const char* pattern_preset_name(PatternPreset preset) {
    constexpr const char* kNames[] = {"Blank", "Flash", "Left / right", "Double flash", "Triple flash", "Chase"};
    static_assert(std::size(kNames) == kPatternPresetCount);
    return kNames[static_cast<std::size_t>(preset)];
}

std::optional<std::size_t> LightEdit::make_pattern(PatternPreset preset, std::span<const std::string> ids,
                                                   std::string_view group) {
    struct Placed {
        std::string id;
        float side;
    };
    std::vector<Placed> lights;
    for (const std::string& id : ids) {
        for (const model::SetupLight& l : setup().lights) {
            if (l.id == id) {
                const auto at = light_place(setup(), document_.lamps(), l);
                lights.push_back({id, at ? at->y : 0});
            }
        }
    }
    std::stable_sort(lights.begin(), lights.end(), [](const Placed& a, const Placed& b) { return a.side > b.side; });
    std::vector<std::string> all, left, right;
    for (const Placed& l : lights) {
        all.push_back(l.id);
        (l.side >= 0 ? left : right).push_back(l.id);
    }
    if (left.empty() || right.empty()) { // no sides to them: every other one
        left.clear();
        right.clear();
        for (std::size_t i = 0; i < all.size(); ++i) {
            (i % 2 == 0 ? left : right).push_back(all[i]);
        }
    }
    struct Shape {
        const char* id;
        std::uint32_t steps;
        float bpm;
        std::uint64_t left, right;
    };
    constexpr Shape kShapes[] = {{"pattern", 8, 600, 0, 0},
                                 {"flash", 4, 480, 0b0011, 0b0011},
                                 {"left_right", 8, 960, 0b00001111, 0b11110000},
                                 {"double_flash", 8, 600, 0b00000101, 0b01010000},
                                 {"triple_flash", 12, 900, 0b000000010101, 0b010101000000},
                                 {"chase", 8, 600, 0, 0}};
    const Shape& shape = kShapes[static_cast<std::size_t>(preset)];
    model::StepPattern next;
    next.steps = shape.steps;
    next.bpm = shape.bpm;
    if (preset == PatternPreset::Blank || preset == PatternPreset::Chase) {
        const bool chase = preset == PatternPreset::Chase;
        const std::size_t rows = std::min(all.size(), model::kMaxPatternRows);
        if (chase) {
            next.steps = std::clamp(static_cast<std::uint32_t>(rows), 2u, model::kMaxPatternSteps);
        }
        for (std::size_t r = 0; r < rows; ++r) {
            next.rows.push_back({{all[r]}, model::WigWag::None, chase ? std::uint64_t{1} << r : 0});
        }
    } else if (shape.left == shape.right) {
        if (!all.empty()) {
            next.rows.push_back({all, model::WigWag::None, shape.left});
        }
    } else {
        if (!left.empty()) {
            next.rows.push_back({left, model::WigWag::None, shape.left});
        }
        if (!right.empty()) {
            next.rows.push_back({right, model::WigWag::None, shape.right});
        }
    }
    next.id = unique_pattern_id(shape.id);
    history_.seal();
    history_.begin(std::string("New pattern: ") + pattern_preset_name(preset));
    const auto at = add_pattern(next.steps, next.bpm);
    if (!at) {
        history_.abort();
        return std::nullopt;
    }
    set_pattern(*at, next);
    if (!group.empty()) {
        std::optional<std::size_t> in;
        for (std::size_t g = 0; g < setup().groups.size(); ++g) {
            if (setup().groups[g].name == group) {
                in = g;
            }
        }
        in = in ? in : add_group(group);
        if (in) {
            model::LightGroupDef def = setup().groups[*in];
            def.patterns.push_back(next.id);
            set_group(*in, std::move(def));
        }
    }
    history_.end();
    return at;
}

std::optional<std::size_t> LightEdit::duplicate_pattern(std::size_t i) {
    const std::size_t at = setup().patterns.size();
    if (i >= at || at >= model::kMaxSetupPatterns) {
        return std::nullopt;
    }
    model::StepPattern copy = setup().patterns[i];
    copy.id = unique_pattern_id(copy.id);
    push({added(std::move(copy), at)}, "Duplicate pattern " + setup().patterns[i].id);
    return at;
}

std::optional<std::size_t> LightEdit::change_row(std::size_t pattern, std::size_t row, RowChange change) {
    if (pattern >= setup().patterns.size() || row >= setup().patterns[pattern].rows.size()) {
        return std::nullopt;
    }
    model::StepPattern next = setup().patterns[pattern];
    const std::uint64_t mask = mask_of(next.steps);
    std::uint64_t& on = next.rows[row].on;
    const auto at = static_cast<std::ptrdiff_t>(row);
    std::size_t to = row;
    switch (change) {
    case RowChange::Invert:
        on = ~on & mask;
        break;
    case RowChange::Earlier:
        on = ((on >> 1) | ((on & 1) << (next.steps - 1))) & mask;
        break;
    case RowChange::Later:
        on = ((on << 1) | ((on >> (next.steps - 1)) & 1)) & mask;
        break;
    case RowChange::Fill:
        on = mask;
        break;
    case RowChange::Clear:
        on = 0;
        break;
    case RowChange::Duplicate: {
        const model::PatternRow copy = next.rows[row];
        next.rows.insert(next.rows.begin() + at + 1, copy);
        to = row + 1;
        break;
    }
    case RowChange::Up:
    case RowChange::Down:
        to = change == RowChange::Up ? row - 1 : row + 1; // before the first: past the end
        if (to >= next.rows.size()) {
            return std::nullopt;
        }
        std::swap(next.rows[row], next.rows[to]);
        break;
    }
    return set_pattern(pattern, std::move(next)) ? std::optional(to) : std::nullopt;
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

std::optional<std::size_t> LightEdit::add_group(std::string_view name, std::span<const std::string> ids) {
    history_.seal();
    history_.begin("Add group " + std::string(name));
    const auto at = add_group(name);
    if (at && !ids.empty()) {
        set_group_member(*at, ids, true);
    }
    history_.end();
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
        LightSettings before = settings_of(s), after = before;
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
    LightSettings before = settings_of(s), after = before;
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

// --- Several at once ---------------------------------------------------------------------------

bool LightEdit::change(std::span<const std::string> ids, const std::function<void(model::SetupLight&)>& light,
                       const std::function<void(model::Beacon&)>& beacon, std::string_view label,
                       std::uint64_t gesture) {
    const model::LightSetup& s = setup();
    const auto named = [&](const std::string& id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    std::vector<LightChange> changes;
    for (std::size_t i = 0; light && i < s.lights.size(); ++i) {
        if (!named(s.lights[i].id)) {
            continue;
        }
        model::SetupLight next = s.lights[i];
        light(next);
        next.id = s.lights[i].id; // names are changed one at a time, by set_light()
        if (next.legacy.empty() && !next.position) {
            next = s.lights[i];
        }
        changes.push_back(changed(s.lights[i], std::move(next), i));
    }
    for (std::size_t i = 0; beacon && i < s.beacons.size(); ++i) {
        if (!named(s.beacons[i].id)) {
            continue;
        }
        model::Beacon next = s.beacons[i];
        beacon(next);
        next.id = s.beacons[i].id;
        changes.push_back(changed(s.beacons[i], std::move(next), i));
    }
    return push(std::move(changes), std::string(label), gesture, true);
}

bool LightEdit::remove(std::span<const std::string> ids) {
    std::size_t found = 0;
    for (const std::string& id : ids) {
        found += light_id_free(id, kNone, kNone) ? 0u : 1u;
    }
    if (found == 0) {
        return false;
    }
    history_.seal();
    history_.begin(found == 1 ? "Delete " + ids.front() : "Delete " + std::to_string(found) + " lights");
    for (const std::string& id : ids) {
        for (std::size_t i = 0; i < setup().lights.size(); ++i) {
            if (setup().lights[i].id == id) {
                remove_light(i);
                break;
            }
        }
        for (std::size_t i = 0; i < setup().beacons.size(); ++i) {
            if (setup().beacons[i].id == id) {
                remove_beacon(i);
                break;
            }
        }
    }
    history_.end();
    return true;
}

bool LightEdit::set_group_member(std::size_t group, std::span<const std::string> ids, bool member) {
    const model::LightSetup& s = setup();
    if (group >= s.groups.size()) {
        return false;
    }
    const std::string name = s.groups[group].name;
    const auto put = [&](std::vector<std::string>& list, const std::string& what) {
        if (member && !contains(list, what)) {
            list.push_back(what);
        } else if (!member) {
            std::erase(list, what);
        }
    };
    model::LightGroupDef next = s.groups[group];
    std::vector<LightChange> changes;
    for (const std::string& id : ids) {
        for (const model::SetupLight& l : s.lights) {
            if (l.id == id) {
                put(next.lights, id);
            }
        }
        for (std::size_t b = 0; b < s.beacons.size(); ++b) {
            if (s.beacons[b].id == id) {
                model::Beacon beacon = s.beacons[b];
                put(beacon.groups, name);
                changes.push_back(changed(s.beacons[b], std::move(beacon), b));
            }
        }
    }
    changes.push_back(changed(s.groups[group], std::move(next), group));
    return push(std::move(changes), (member ? "Add to " : "Take out of ") + name);
}

bool LightEdit::set_row_member(std::size_t pattern, std::size_t row, std::span<const std::string> ids,
                               bool member) {
    const model::LightSetup& s = setup();
    if (pattern >= s.patterns.size() || row >= s.patterns[pattern].rows.size()) {
        return false;
    }
    model::StepPattern next = s.patterns[pattern];
    std::vector<std::string>& lights = next.rows[row].lights;
    for (const std::string& id : ids) {
        const bool is_light = std::any_of(s.lights.begin(), s.lights.end(),
                                          [&](const model::SetupLight& l) { return l.id == id; });
        if (member && is_light && !contains(lights, id)) {
            lights.push_back(id);
        } else if (!member) {
            std::erase(lights, id);
        }
    }
    if (lights.empty()) {
        return remove_row(pattern, row);
    }
    return set_pattern(pattern, std::move(next));
}

std::optional<Vec3> light_place(const model::LightSetup& setup, std::span<const model::Light> lamps,
                                const model::SetupLight& light) {
    if (light.position) {
        return light.position;
    }
    for (std::size_t i = 0; i < lamps.size(); ++i) {
        if (std::find(light.legacy.begin(), light.legacy.end(), lamps[i].id) != light.legacy.end()) {
            return lamp_place(setup, lamps, i);
        }
    }
    return std::nullopt;
}

namespace {

// What a lamp shows, for a light that no longer takes it over.
model::Color8 lamp_color(const model::Light& lamp) {
    if (lamp.glow) {
        return {lamp.glow->color.r, lamp.glow->color.g, lamp.glow->color.b, 255};
    }
    if (!lamp.polygons.empty()) {
        const model::Color8 c = lamp.polygons.front().color;
        return {c.r, c.g, c.b, 255};
    }
    switch (lamp.group) {
    case model::LightGroup::Head:
        return {255, 240, 210, 255};
    case model::LightGroup::Brake:
        return {255, 40, 30, 255};
    case model::LightGroup::Special:
    case model::LightGroup::BlinkerLeft:
    case model::LightGroup::BlinkerRight:
        return {255, 160, 20, 255};
    default:
        return {40, 90, 255, 255};
    }
}

} // namespace

LightClip LightEdit::copy(std::span<const std::string> ids, std::span<const model::Light> legacy) const {
    const model::LightSetup& s = setup();
    const auto named = [&](const std::string& id) {
        return std::find(ids.begin(), ids.end(), id) != ids.end();
    };
    LightClip clip;
    for (const model::SetupLight& l : s.lights) {
        if (!named(l.id)) {
            continue;
        }
        const auto place = light_place(s, legacy, l);
        if (!place) {
            continue; // takes over lamps the prototype does not have
        }
        model::SetupLight own = l;
        own.position = place;
        for (const model::Light& lamp : legacy) {
            if (std::find(l.legacy.begin(), l.legacy.end(), lamp.id) == l.legacy.end()) {
                continue;
            }
            own.color = own.color ? own.color : lamp_color(lamp);
            if (!own.flash && lamp.flash.rate_hz > 0) {
                own.flash = lamp.flash;
            }
            own.corona = own.corona ? own.corona : lamp.corona;
            break;
        }
        copy_surfaces(own, legacy); // or the copy would lose what the lamps show
        own.legacy.clear();
        clip.lights.push_back(std::move(own));
    }
    for (const model::Beacon& b : s.beacons) {
        if (named(b.id)) {
            clip.beacons.push_back(b);
            clip.beacons.back().replaces.clear();
        }
    }
    const auto of_clip = [&](const std::string& id) {
        return std::any_of(clip.lights.begin(), clip.lights.end(),
                           [&](const model::SetupLight& l) { return l.id == id; });
    };
    for (const model::LightGroupDef& g : s.groups) {
        model::LightGroupDef only = g;
        std::erase_if(only.lights, [&](const std::string& id) { return !of_clip(id); });
        if (!only.lights.empty()) {
            clip.groups.push_back(std::move(only));
        }
    }
    for (const model::StepPattern& p : s.patterns) {
        model::StepPattern only = p;
        bool any = false;
        for (model::PatternRow& r : only.rows) {
            std::erase_if(r.lights, [&](const std::string& id) { return !of_clip(id); });
            any = any || !r.lights.empty();
        }
        if (any) {
            clip.patterns.push_back(std::move(only));
        }
    }
    // A pattern lights them only through a group: that goes along, also when it names no light.
    for (const model::LightGroupDef& g : s.groups) {
        const bool drives =
            std::any_of(clip.patterns.begin(), clip.patterns.end(),
                        [&](const model::StepPattern& p) { return contains(g.patterns, p.id); });
        if (drives && std::none_of(clip.groups.begin(), clip.groups.end(),
                                   [&](const model::LightGroupDef& o) { return o.name == g.name; })) {
            model::LightGroupDef only = g;
            only.lights.clear();
            clip.groups.push_back(std::move(only));
        }
    }
    return clip;
}

std::vector<std::string> LightEdit::paste(const LightClip& clip, std::string_view label, bool in_place) {
    std::vector<std::string> made;
    if (clip.empty()) {
        return made;
    }
    history_.seal();
    history_.begin(std::string(label));
    const auto occupied = [&](Vec3 p) {
        const auto near = [&](Vec3 q) {
            return std::abs(p.x - q.x) + std::abs(p.y - q.y) + std::abs(p.z - q.z) < 2;
        };
        return std::any_of(setup().lights.begin(), setup().lights.end(),
                           [&](const model::SetupLight& l) { return l.position && near(*l.position); }) ||
               std::any_of(setup().beacons.begin(), setup().beacons.end(),
                           [&](const model::Beacon& b) { return near(b.position); });
    };
    // Half a metre towards the back until the place is free.
    const auto free_from = [&](Vec3 p) {
        for (int i = 0; !in_place && i < 64 && occupied(p); ++i) {
            p.x -= model::kUnitsPerMetre / 2;
        }
        return p;
    };
    std::vector<std::pair<std::string, std::string>> names; // copied, new
    for (model::SetupLight light : clip.lights) {
        const std::string from = light.id;
        const Vec3 was = light.position.value_or(Vec3{}), to = free_from(was);
        light.position = to;
        const Vec3 by{to.x - was.x, to.y - was.y, to.z - was.z};
        const auto shift = [&](Vec3& v) { v = {v.x + by.x, v.y + by.y, v.z + by.z}; };
        for (model::LitPolygon& p : light.polygons) {
            std::for_each(p.points.begin(), p.points.end(), shift);
        }
        if (light.glow) {
            std::for_each(light.glow->corners.begin(), light.glow->corners.end(), shift);
        }
        if (const auto at = add_light(std::move(light))) {
            names.emplace_back(from, setup().lights[*at].id);
            made.push_back(setup().lights[*at].id);
        }
    }
    for (model::Beacon beacon : clip.beacons) {
        beacon.position = free_from(beacon.position);
        if (const auto at = add_beacon(std::move(beacon))) {
            made.push_back(setup().beacons[*at].id);
        }
    }
    const auto renamed = [&](const std::vector<std::string>& ids) {
        std::vector<std::string> out;
        for (const std::string& id : ids) {
            for (const auto& [from, to] : names) {
                if (from == id) {
                    out.push_back(to);
                }
            }
        }
        return out;
    };
    for (const model::StepPattern& p : clip.patterns) {
        std::size_t at = 0;
        while (at < setup().patterns.size() && setup().patterns[at].id != p.id) {
            ++at;
        }
        const bool fresh = at == setup().patterns.size();
        if (fresh && !add_pattern(p.steps, p.bpm)) {
            continue;
        }
        model::StepPattern next = setup().patterns[at];
        next.id = p.id;
        for (std::size_t r = 0; r < p.rows.size(); ++r) {
            const std::vector<std::string> lights = renamed(p.rows[r].lights);
            if (lights.empty()) {
                continue;
            }
            if (!fresh && r < next.rows.size()) {
                next.rows[r].lights.insert(next.rows[r].lights.end(), lights.begin(), lights.end());
            } else {
                next.rows.push_back({lights, p.rows[r].wigwag, p.rows[r].on});
            }
        }
        set_pattern(at, std::move(next));
    }
    for (const model::LightGroupDef& g : clip.groups) {
        std::size_t at = 0;
        while (at < setup().groups.size() && setup().groups[at].name != g.name) {
            ++at;
        }
        const bool fresh = at == setup().groups.size();
        if (fresh && !add_group(g.name)) {
            continue;
        }
        model::LightGroupDef next = setup().groups[at];
        if (fresh) {
            next.priority = g.priority;
        }
        for (const std::string& id : renamed(g.lights)) {
            next.lights.push_back(id);
        }
        for (const std::string& pattern : g.patterns) {
            const bool here = std::any_of(setup().patterns.begin(), setup().patterns.end(),
                                          [&](const model::StepPattern& p) { return p.id == pattern; });
            if (here && !contains(next.patterns, pattern)) {
                next.patterns.push_back(pattern);
            }
        }
        set_group(at, std::move(next));
    }
    history_.end();
    return made;
}

std::vector<std::string> LightEdit::mirror(std::span<const std::string> ids,
                                           std::span<const model::Light> legacy) {
    std::vector<std::string> made;
    history_.seal();
    history_.begin(ids.size() == 1 ? "Mirror " + ids.front()
                                   : "Mirror " + std::to_string(ids.size()) + " lights");
    for (const std::string& id : ids) {
        for (std::size_t i = 0; i < setup().lights.size(); ++i) {
            if (setup().lights[i].id != id) {
                continue;
            }
            if (const auto place = light_place(setup(), legacy, setup().lights[i])) {
                if (const auto at = mirror_light(i, *place, legacy)) {
                    made.push_back(setup().lights[*at].id);
                }
            }
            break;
        }
        for (std::size_t i = 0; i < setup().beacons.size(); ++i) {
            if (setup().beacons[i].id == id) {
                if (const auto at = mirror_beacon(i)) {
                    made.push_back(setup().beacons[*at].id);
                }
                break;
            }
        }
    }
    history_.end();
    return made;
}

// --- Settings ----------------------------------------------------------------------------------

bool LightEdit::hide_lamps(std::span<const std::uint32_t> legacy, bool hide) {
    const LightSettings before = settings_of(setup());
    LightSettings after = before;
    std::size_t count = 0;
    for (const std::uint32_t id : legacy) {
        const auto at = std::find(after.hidden.begin(), after.hidden.end(), id);
        if (hide && at == after.hidden.end() && after.hidden.size() < model::kMaxHiddenLamps) {
            after.hidden.push_back(id);
            ++count;
        } else if (!hide && at != after.hidden.end()) {
            after.hidden.erase(at);
            ++count;
        }
    }
    if (count == 0) {
        return false;
    }
    std::sort(after.hidden.begin(), after.hidden.end());
    history_.seal();
    return push({changed(before, std::move(after), 0)}, std::string(hide ? "Hide " : "Show ") +
                                                            std::to_string(count) +
                                                            (count == 1 ? " lamp" : " lamps"));
}

bool LightEdit::set_settings(LightSettings settings) {
    const LightSettings before = settings_of(setup());
    return push({changed(before, std::move(settings), 0)}, "Change light settings");
}

bool LightEdit::convert(std::span<const model::Light> legacy) {
    std::vector<model::Light> shown;
    for (const model::Light& l : legacy) {
        const auto& hidden = setup().hidden;
        if (std::find(hidden.begin(), hidden.end(), l.id) == hidden.end()) {
            shown.push_back(l);
        }
    }
    const model::LightSetup next = model::convert_legacy_lights(shown);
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
    changes.push_back(changed(settings_of(s), LightSettings{s.sync, next.blue_switch, s.hidden}, 0));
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
            out.push_back(l.id + ": no group");
        }
        for (const std::uint32_t id : l.legacy) {
            if (std::none_of(legacy.begin(), legacy.end(),
                             [&](const model::Light& x) { return x.id == id; })) {
                out.push_back(l.id + ": no lamp " + std::to_string(id));
            }
        }
    }
    for (const model::Beacon& b : s.beacons) {
        if (b.groups.empty()) {
            out.push_back(b.id + ": no group");
        }
    }
    for (const model::StepPattern& p : s.patterns) {
        if (!grouped_pattern(p.id)) {
            out.push_back(p.id + ": no group");
        }
    }
    return out;
}

} // namespace oe::editor

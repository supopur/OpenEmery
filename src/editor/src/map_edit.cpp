#include "oe/editor/map_edit.hpp"

#include "oe/editor/entity_edit.hpp"

#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace oe::editor {
namespace {

using render::operator+;
using render::operator-;
using render::operator*;

constexpr std::string_view kClipboard = "oe-editor/objects/1:";
constexpr std::string_view kDigits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
constexpr std::size_t kMaxClipboard = std::size_t{64} << 20;

std::string counted(std::size_t n, const std::string& one) {
    return n == 1 ? one : std::to_string(n) + " objects";
}

bool is_name(const std::string& name) {
    return !name.empty() && vfs::fold_case(name) != "unnamed";
}

// "Engine_2" -> "Engine"; a name without a number at its end as it is.
std::string without_number(const std::string& name) {
    const auto at = name.find_last_not_of("0123456789");
    return at != std::string::npos && at > 0 && at + 1 < name.size() && name[at] == '_' ? name.substr(0, at)
                                                                                        : name;
}

Aabb merged(const Aabb& a, const Aabb& b) {
    return {{std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)}};
}

std::string base64(ByteView data) {
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::uint32_t bits = 0;
    int held = 0;
    for (const std::uint8_t b : data) {
        bits = (bits << 8) | b;
        held += 8;
        while (held >= 6) {
            held -= 6;
            out += kDigits[(bits >> held) & 63];
        }
    }
    if (held > 0) {
        out += kDigits[(bits << (6 - held)) & 63];
    }
    return out;
}

// A digit's value by its character, -1 for any other.
constexpr std::array<std::int8_t, 256> kDigitValues = [] {
    std::array<std::int8_t, 256> values{};
    values.fill(-1);
    for (std::size_t i = 0; i < kDigits.size(); ++i) {
        values[static_cast<unsigned char>(kDigits[i])] = static_cast<std::int8_t>(i);
    }
    return values;
}();

std::optional<Bytes> from_base64(std::string_view text) {
    Bytes out;
    out.reserve(text.size() / 4 * 3);
    std::uint32_t bits = 0;
    int held = 0;
    for (const char c : text) {
        if (c == '\n' || c == '\r' || c == ' ') {
            continue; // as a chat or mail program may wrap it
        }
        const int digit = kDigitValues[static_cast<unsigned char>(c)];
        if (digit < 0) {
            return std::nullopt;
        }
        bits = (bits << 6) | static_cast<std::uint32_t>(digit);
        held += 6;
        if (held >= 8) {
            held -= 8;
            out.push_back(static_cast<std::uint8_t>(bits >> held));
        }
    }
    return out;
}

} // namespace

std::string encode_objects(const std::vector<ObjectState>& objects) {
    ByteWriter out;
    out.u32(static_cast<std::uint32_t>(objects.size()));
    for (const ObjectState& s : objects) {
        write_object_state(out, s);
    }
    return std::string(kClipboard) + base64(out.data());
}

std::optional<std::vector<ObjectState>> decode_objects(std::string_view text) {
    if (!text.starts_with(kClipboard) || text.size() > kMaxClipboard) {
        return std::nullopt;
    }
    const auto data = from_base64(text.substr(kClipboard.size()));
    if (!data) {
        return std::nullopt;
    }
    ByteReader in(*data);
    const auto n = in.u32();
    if (!n) {
        return std::nullopt;
    }
    std::vector<ObjectState> out;
    for (std::uint32_t i = 0; i < *n; ++i) {
        auto s = read_object_state(in);
        if (!s) {
            return std::nullopt;
        }
        out.push_back(std::move(*s));
    }
    return in.at_end() ? std::optional(std::move(out)) : std::nullopt;
}

MapEdit::MapEdit(MapDocument& document, CommandStack& history, LocalBoxes boxes)
    : document_(document), history_(history), boxes_(std::move(boxes)) {}

std::optional<Aabb> MapEdit::local_box(ElementId id) const {
    return boxes_ ? boxes_(id) : std::nullopt;
}

std::vector<ElementId> MapEdit::selected_objects() const {
    std::vector<ElementId> out;
    for (const ElementId id : document_.selection().ids()) {
        if (const MapElement* e = document_.find(id); e && is_object_layer(e->layer)) {
            out.push_back(id);
        }
    }
    return out;
}

std::vector<ElementId> MapEdit::movable() const {
    std::vector<ElementId> out = selected_objects();
    std::erase_if(out, [&](ElementId id) { return document_.find(id)->locked; });
    return out;
}

std::optional<Vec3> MapEdit::pivot() const {
    const ElementId primary = document_.selection().primary();
    if (const MapElement* e = document_.find(primary); e && is_object_layer(e->layer) && !e->locked) {
        return e->position;
    }
    const std::vector<ElementId> ids = movable();
    if (ids.empty()) {
        return std::nullopt;
    }
    double x = 0, y = 0, z = 0;
    for (const ElementId id : ids) {
        const Vec3 p = document_.find(id)->position;
        x += p.x;
        y += p.y;
        z += p.z;
    }
    const double n = static_cast<double>(ids.size());
    return Vec3{static_cast<float>(x / n), static_cast<float>(y / n), static_cast<float>(z / n)};
}

bool MapEdit::push_placements(std::vector<PlacementChange> changes, const std::string& label,
                              std::uint64_t gesture) {
    std::erase_if(changes, [](const PlacementChange& c) { return c.before == c.after; });
    if (changes.empty()) {
        return false;
    }
    history_.seal();
    history_.push(set_placements(std::move(changes), label, gesture));
    history_.seal();
    return true;
}

bool MapEdit::begin_gesture(std::string label) {
    start_.clear();
    pushed_ = false;
    const auto at = pivot();
    if (!at) {
        return false;
    }
    start_pivot_ = *at;
    for (const ElementId id : movable()) {
        if (const auto p = document_.placement(id)) {
            start_.push_back({id, *p, *p});
        }
    }
    gesture_label_ = std::move(label);
    running_ = new_gesture();
    history_.seal();
    return !start_.empty();
}

void MapEdit::apply_gesture(const Motion& motion) {
    if (start_.empty()) {
        return;
    }
    // Several are scaled evenly: one factor along each object's own axes would not be where it
    // stands relative to the others.
    Motion m = motion;
    if (start_.size() > 1 && !(m.factors == Vec3{1, 1, 1})) {
        const float f = m.factors.x != 1 ? m.factors.x : m.factors.y != 1 ? m.factors.y : m.factors.z;
        m.factors = {f, f, f};
    }
    std::vector<PlacementChange> changes;
    changes.reserve(start_.size());
    bool differs = false;
    for (const PlacementChange& s : start_) {
        // The steps merge into the first, whose "before" is where the gesture began.
        changes.push_back({s.id, s.before, moved_object(s.id, s.before, m, start_pivot_)});
        differs = differs || !(changes.back().after == s.before);
    }
    if (!differs && !pushed_) {
        return;
    }
    // The same ids every time, so that the steps merge into the gesture's first.
    history_.push(set_placements(std::move(changes), gesture_label_, running_));
    pushed_ = true;
}

Placement MapEdit::moved_object(ElementId id, const Placement& from, const Motion& motion, Vec3 pivot) const {
    const bool turns = motion.angle != 0 || !(motion.factors == Vec3{1, 1, 1});
    const auto box = turns ? local_box(id) : std::nullopt;
    Placement to = moved(from, motion, pivot, box ? &*box : nullptr);
    // Over hills and valleys: as high above the ground as before.
    if (follow && (to.position.x != from.position.x || to.position.y != from.position.y)) {
        const auto before = follow(from.position.x, from.position.y);
        const auto after = follow(to.position.x, to.position.y);
        if (before && after) {
            const float dz = *after - *before;
            to.position.z += dz;
            to.bounds.min.z += dz;
            to.bounds.max.z += dz;
        }
    }
    return to;
}

void MapEdit::end_gesture() {
    // Dragged back to where it began: no step.
    const bool back = pushed_ && std::all_of(start_.begin(), start_.end(), [&](const PlacementChange& s) {
                          return document_.placement(s.id) == s.before;
                      });
    if (back) {
        history_.seal();
        if (history_.undo()) {
            history_.discard_redo();
        }
    }
    start_.clear();
    pushed_ = false;
    history_.seal();
}

void MapEdit::cancel_gesture() {
    if (pushed_) {
        history_.seal();
        if (history_.undo()) {
            history_.discard_redo();
        }
    }
    start_.clear();
    pushed_ = false;
    history_.seal();
}

bool MapEdit::transform(const Motion& motion, const std::string& label, std::uint64_t gesture) {
    const auto at = pivot();
    if (in_gesture() || motion.none() || !at) {
        return false;
    }
    std::vector<PlacementChange> changes;
    for (const ElementId id : movable()) {
        if (const auto p = document_.placement(id)) {
            changes.push_back({id, *p, moved_object(id, *p, motion, *at)});
        }
    }
    if (gesture == 0) {
        return push_placements(std::move(changes), label, 0);
    }
    if (changes.empty()) {
        return false;
    }
    history_.push(set_placements(std::move(changes), label, gesture));
    return true;
}

bool MapEdit::set_placement(ElementId id, const Placement& placement, std::uint64_t gesture) {
    const auto now = document_.placement(id);
    const MapElement* e = document_.find(id);
    if (!now || *now == placement || !e || e->locked) {
        return false;
    }
    history_.push(set_placements({{id, *now, placement}}, "Set transform", gesture));
    return true;
}

bool MapEdit::drop(const std::function<std::optional<float>(ElementId, const Placement&)>& ground) {
    std::vector<PlacementChange> changes;
    for (const ElementId id : movable()) {
        const auto p = document_.placement(id);
        if (!p) {
            continue;
        }
        if (const auto z = ground(id, *p)) {
            Motion m;
            m.move = {0, 0, *z - p->position.z};
            changes.push_back({id, *p, moved(*p, m, p->position, nullptr)});
        }
    }
    return push_placements(std::move(changes), "Drop to surface", 0);
}

bool MapEdit::align(int axis, Align how) {
    const std::vector<ElementId> ids = movable();
    if (ids.size() < 2) {
        return false;
    }
    std::vector<Aabb> boxes;
    std::vector<PlacementChange> changes;
    for (const ElementId id : ids) {
        const auto p = document_.placement(id);
        boxes.push_back(p->bounds);
        changes.push_back({id, *p, *p});
    }
    Aabb to = boxes.front();
    for (const Aabb& b : boxes) {
        to = merged(to, b);
    }
    // To the primary object if it is one of them: it stays.
    const auto primary = std::find(ids.begin(), ids.end(), document_.selection().primary());
    if (primary != ids.end()) {
        to = boxes[static_cast<std::size_t>(primary - ids.begin())];
    }
    const auto offsets = align_offsets(boxes, axis, how, to);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        Motion m;
        m.move = offsets[i];
        changes[i].after = moved(changes[i].before, m, changes[i].before.position, nullptr);
    }
    return push_placements(std::move(changes), "Align", 0);
}

bool MapEdit::distribute(int axis, bool by_gaps) {
    const std::vector<ElementId> ids = movable();
    if (ids.size() < 3) {
        return false;
    }
    std::vector<Aabb> boxes;
    std::vector<PlacementChange> changes;
    for (const ElementId id : ids) {
        const auto p = document_.placement(id);
        boxes.push_back(p->bounds);
        changes.push_back({id, *p, *p});
    }
    const auto offsets = distribute_offsets(boxes, axis, by_gaps);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        Motion m;
        m.move = offsets[i];
        changes[i].after = moved(changes[i].before, m, changes[i].before.position, nullptr);
    }
    return push_placements(std::move(changes), "Distribute", 0);
}

ElementId MapEdit::place(ObjectState object, const std::string& label) {
    do {
        object.id = document_.new_element_id();
    } while (document_.slot(object.id));
    object.object.id = document_.new_map_id();
    const ElementId id = object.id;
    history_.seal();
    history_.push(add_objects({std::move(object)}, label));
    history_.seal();
    return id;
}

bool MapEdit::remove_selected() {
    std::vector<ElementId> ids = movable();
    for (const ElementId id : selected_entities()) {
        ids.push_back(id);
    }
    const std::vector<ElementId> header = selected_header();
    if (ids.empty() && header.empty()) {
        return false;
    }
    const std::size_t total = ids.size() + header.size();
    const ElementId first = ids.empty() ? header.front() : ids.front();
    const std::string label = "Delete " + counted(total, document_.find(first)->label);
    history_.seal();
    if (!ids.empty()) {
        history_.push(remove_objects(std::move(ids), label));
    }
    if (!header.empty()) {
        HeaderState after = document_.header();
        std::vector<char> entry(after.entry_points.size(), 0), camera(after.cameras.size(), 0);
        for (const ElementId id : header) {
            const MapElement* e = document_.find(id);
            if (e->layer == MapLayer::EntryPoints) {
                entry[e->index] = 1;
            } else if (e->index < camera.size()) {
                camera[e->index] = 1;
            } // the start camera stays: every map has one
        }
        const auto drop = [](auto& list, const std::vector<char>& gone) {
            std::size_t kept = 0;
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (!gone[i]) {
                    list[kept++] = std::move(list[i]);
                }
            }
            list.resize(kept);
        };
        drop(after.entry_points, entry);
        drop(after.cameras, camera);
        history_.push(set_header(document_.header(), std::move(after), label));
    }
    history_.seal();
    return true;
}

std::vector<ObjectState> MapEdit::selected_states() const {
    std::vector<ObjectState> objects;
    for (const ElementId id : selected_objects()) {
        if (auto s = document_.state(id)) {
            objects.push_back(std::move(*s));
        }
    }
    return objects;
}

std::string MapEdit::copy() const {
    const std::vector<ObjectState> objects = selected_states();
    return objects.empty() ? std::string() : encode_objects(objects);
}

Result<std::size_t> MapEdit::paste(std::string_view text, std::optional<Vec3> at, const std::string& label) {
    auto read = decode_objects(text);
    if (!read || read->empty()) {
        return make_error("the clipboard holds no objects of a map");
    }
    std::vector<ObjectState>& objects = *read;

    Vec3 offset{};
    if (at) {
        double x = 0, y = 0;
        float low = 1e30f;
        for (const ObjectState& s : objects) {
            x += s.object.position.x;
            y += s.object.position.y;
            low = std::min(low, s.object.position.z);
        }
        const double n = static_cast<double>(objects.size());
        offset = *at - Vec3{static_cast<float>(x / n), static_cast<float>(y / n), low};
    }
    return add_copies(std::move(objects), offset, label);
}

std::size_t MapEdit::add_copies(std::vector<ObjectState> objects, Vec3 offset, const std::string& label) {
    // How many of these have each name, and the names given to them.
    std::unordered_map<std::string, int> copied;
    std::unordered_set<std::string> given;
    for (const ObjectState& s : objects) {
        if (is_name(s.object.name)) {
            ++copied[vfs::fold_case(s.object.name)];
        }
    }
    const auto taken = [&](const std::string& name) {
        return document_.name_count(name) > 0 || given.contains(vfs::fold_case(name));
    };
    std::unordered_map<std::uint32_t, std::uint32_t> map_ids; // old -> new
    std::unordered_map<std::uint64_t, std::uint64_t> groups;
    // The copy of the active object is to be the active one.
    const auto active = std::find_if(objects.begin(), objects.end(), [this](const ObjectState& s) {
        return s.id == document_.selection().primary();
    });
    const std::size_t active_at = static_cast<std::size_t>(active - objects.begin());
    for (ObjectState& s : objects) {
        do {
            s.id = document_.new_element_id();
        } while (document_.slot(s.id));
        const std::uint32_t fresh = document_.new_map_id();
        map_ids.emplace(s.object.id, fresh);
        s.object.id = fresh;
        if (s.group != 0) {
            auto& group = groups[s.group];
            if (group == 0) {
                group = make_element_id().value;
            }
            s.group = group;
        }
        s.hidden = s.locked = false;
        s.object.position = s.object.position + offset;
        s.object.bounds = {s.object.bounds.min + offset, s.object.bounds.max + offset};
        // Scripts find objects by name, so a name of one object stays one object's: its copy is
        // counted up. A name that several share (a map's hydrants) is a kind, and is kept.
        if (is_name(s.object.name)) {
            if (document_.name_count(s.object.name) == 1 && copied[vfs::fold_case(s.object.name)] == 1) {
                const std::string whole = s.object.name, stem = without_number(whole);
                const std::string& base = taken(stem) ? stem : whole;
                std::string next;
                for (int n = 2;; ++n) {
                    next = base + "_" + std::to_string(n);
                    if (!taken(next)) {
                        break;
                    }
                }
                s.object.name = std::move(next);
            }
            given.insert(vfs::fold_case(s.object.name));
        }
    }
    // Attached objects: the copies of those that were copied too; the rest stay with the originals.
    for (ObjectState& s : objects) {
        std::vector<std::uint32_t> children;
        for (const std::uint32_t c : s.object.children) {
            if (const auto copy = map_ids.find(c); copy != map_ids.end()) {
                children.push_back(copy->second);
            }
        }
        s.object.children = std::move(children);
    }
    const std::size_t n = objects.size();
    history_.seal();
    if (active_at < objects.size()) { // add_objects makes the last one active
        const auto at = objects.begin() + static_cast<std::ptrdiff_t>(active_at);
        std::rotate(at, at + 1, objects.end());
    }
    history_.push(add_objects(std::move(objects), label + " " + counted(n, "1 object")));
    history_.seal();
    return n;
}

bool MapEdit::duplicate(Vec3 offset) {
    std::vector<ObjectState> objects = selected_states();
    if (objects.empty()) {
        return false;
    }
    add_copies(std::move(objects), offset, "Duplicate");
    return true;
}

std::vector<ElementId> MapEdit::with_groups(std::vector<ElementId> ids) const {
    std::unordered_set<std::uint64_t> wanted;
    for (const ElementId id : ids) {
        if (const MapElement* e = document_.find(id); e && e->group != 0) {
            wanted.insert(e->group);
        }
    }
    if (wanted.empty()) {
        return ids;
    }
    for (const MapElement& e : document_.elements()) {
        if (!e.removed && !e.hidden && e.group != 0 && wanted.contains(e.group)) {
            ids.push_back(e.id);
        }
    }
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

bool MapEdit::group_selected() {
    const std::vector<ElementId> ids = movable();
    if (ids.size() < 2) {
        return false;
    }
    const std::uint64_t group = make_element_id().value;
    std::vector<GroupChange> changes;
    for (const ElementId id : ids) {
        changes.push_back({id, document_.find(id)->group, group});
    }
    history_.seal();
    history_.push(set_groups(std::move(changes), "Group " + std::to_string(ids.size()) + " objects"));
    history_.seal();
    return true;
}

bool MapEdit::ungroup_selected() {
    std::vector<GroupChange> changes;
    for (const ElementId id : movable()) {
        if (const std::uint64_t group = document_.find(id)->group; group != 0) {
            changes.push_back({id, group, 0});
        }
    }
    if (changes.empty()) {
        return false;
    }
    history_.seal();
    history_.push(set_groups(std::move(changes), "Ungroup"));
    history_.seal();
    return true;
}

bool MapEdit::hide_selected() {
    std::vector<FlagChange> changes;
    std::vector<ElementId> ids;
    for (const ElementId id : selected_objects()) {
        const MapElement* e = document_.find(id);
        if (e && !e->hidden) {
            changes.push_back({id, false, e->locked, true, e->locked});
            ids.push_back(id);
        }
    }
    if (changes.empty()) {
        return false;
    }
    history_.seal();
    // Deselected in the same step, so that undo selects them again.
    history_.begin("Hide " + counted(ids.size(), document_.find(ids.front())->label));
    history_.push(set_flags(std::move(changes), "Hide"));
    document_.selection().remove_all(ids);
    history_.end();
    return true;
}

bool MapEdit::unhide_all() {
    std::vector<FlagChange> changes;
    for (const MapElement& e : document_.elements()) {
        if (!e.removed && e.hidden) {
            changes.push_back({e.id, true, e.locked, false, e.locked});
        }
    }
    if (changes.empty()) {
        return false;
    }
    history_.seal();
    history_.push(set_flags(std::move(changes), "Unhide all"));
    history_.seal();
    return true;
}

bool MapEdit::toggle_locked_selected() {
    const std::vector<ElementId> ids = selected_objects();
    if (ids.empty()) {
        return false;
    }
    const bool lock =
        std::any_of(ids.begin(), ids.end(), [&](ElementId id) { return !document_.find(id)->locked; });
    std::vector<FlagChange> changes;
    for (const ElementId id : ids) {
        const MapElement* e = document_.find(id);
        if (e->locked != lock) {
            changes.push_back({id, e->hidden, e->locked, e->hidden, lock});
        }
    }
    history_.seal();
    history_.push(set_flags(std::move(changes), lock ? "Lock" : "Unlock"));
    history_.seal();
    return true;
}

bool MapEdit::set_flag(ElementId id, bool hidden, bool locked) {
    const MapElement* e = document_.find(id);
    if (!e || !is_object_layer(e->layer) || (e->hidden == hidden && e->locked == locked)) {
        return false;
    }
    const std::string label =
        std::string(hidden != e->hidden ? (hidden ? "Hide " : "Show ") : (locked ? "Lock " : "Unlock ")) +
        e->label;
    history_.seal();
    history_.push(set_flags({{id, e->hidden, e->locked, hidden, locked}}, label));
    history_.seal();
    return true;
}

bool MapEdit::set_objects(const std::vector<ElementId>& ids,
                          const std::function<void(model::MapObject&)>& change, const std::string& label,
                          std::uint64_t gesture) {
    std::vector<ObjectChange> changes;
    bool differs = false;
    for (const ElementId id : ids) {
        const model::MapObject* o = document_.map_object(id);
        const MapElement* e = document_.find(id);
        if (!o || e->locked) {
            continue;
        }
        ObjectChange c{id, *o, *o};
        change(c.after);
        differs = differs || !(c.after == c.before);
        changes.push_back(std::move(c));
    }
    if (!differs) {
        return false;
    }
    if (gesture == 0) {
        history_.seal();
    }
    history_.push(editor::set_objects(std::move(changes), label, gesture));
    if (gesture == 0) {
        history_.seal();
    }
    return true;
}

// --- Entities ----------------------------------------------------------------------------------

std::vector<ElementId> MapEdit::selected_entities() const {
    std::vector<ElementId> out;
    for (const ElementId id : document_.selection().ids()) {
        if (document_.map_entity(id)) {
            out.push_back(id);
        }
    }
    return out;
}

ElementId MapEdit::create_entity(model::MapEntityKind kind, std::vector<Vec3> points, bool on_ground,
                                 const std::string& label) {
    const model::Heightfield& terrain = document_.map().terrain;
    if (on_ground) {
        snap_to_terrain(points, terrain);
    }
    EntityState state;
    state.id = document_.new_element_id();
    state.entity = new_entity(kind, std::move(points), document_.new_map_id(), terrain);
    const ElementId id = state.id;
    history_.seal();
    history_.push(add_entities({std::move(state)}, label));
    history_.seal();
    return id;
}

bool MapEdit::edit_entities(const std::vector<ElementId>& ids,
                            const std::function<void(model::MapEntity&)>& change, const std::string& label,
                            std::uint64_t gesture) {
    std::vector<EntityChange> changes;
    bool differs = false;
    for (const ElementId id : ids) {
        const model::MapEntity* e = document_.map_entity(id);
        if (!e) {
            continue;
        }
        EntityChange c{id, *e, *e};
        change(c.after);
        finish_entity(c.after, document_.map().terrain, &c.before);
        differs = differs || !(c.after == c.before);
        changes.push_back(std::move(c));
    }
    if (!differs) {
        return false;
    }
    if (gesture == 0) {
        history_.seal();
    }
    history_.push(set_entities(std::move(changes), label, gesture));
    if (gesture == 0) {
        history_.seal();
    }
    return true;
}

// --- The header --------------------------------------------------------------------------------

std::vector<ElementId> MapEdit::selected_header() const {
    std::vector<ElementId> out;
    for (const ElementId id : document_.selection().ids()) {
        const MapElement* e = document_.find(id);
        if (e && !e->removed && (e->layer == MapLayer::EntryPoints || e->layer == MapLayer::Cameras)) {
            out.push_back(id);
        }
    }
    return out;
}

bool MapEdit::edit_header(const std::function<void(HeaderState&)>& change, const std::string& label,
                          std::uint64_t gesture) {
    HeaderState after = document_.header();
    change(after);
    if (after == document_.header()) {
        return false;
    }
    if (gesture == 0) {
        history_.seal();
    }
    history_.push(set_header(document_.header(), std::move(after), label, gesture));
    if (gesture == 0) {
        history_.seal();
    }
    return true;
}

ElementId MapEdit::add_entry_point(Vec3 at, Vec3 direction, float distance, std::uint32_t kind) {
    const std::size_t index = document_.header().entry_points.size();
    edit_header(
        [&](HeaderState& h) {
            model::MapEntryPoint p;
            p.position = at;
            p.direction = direction;
            p.distance = distance;
            p.kind = kind;
            h.entry_points.push_back(p);
        },
        distance > 0 ? "Add entry" : "Add exit");
    const ElementId id = header_element(MapLayer::EntryPoints, index);
    document_.selection().set(id);
    return id;
}

ElementId MapEdit::add_camera(model::MapCameraView camera, bool start) {
    const std::size_t index = document_.header().cameras.size(); // the start camera comes after the named ones
    edit_header(
        [&](HeaderState& h) {
            if (start) {
                camera.name.clear();
                h.start = camera;
            } else {
                h.cameras.push_back(camera);
            }
        },
        start ? "Set start camera" : "Add camera");
    const ElementId id = header_element(MapLayer::Cameras, index);
    document_.selection().set(id);
    return id;
}

bool MapEdit::move_header(const std::vector<ElementId>& ids, Vec3 by, std::uint64_t gesture) {
    return edit_header(
        [&](HeaderState& h) {
            for (const ElementId id : ids) {
                const MapElement* e = document_.find(id);
                if (!e) {
                    continue;
                }
                if (e->layer == MapLayer::EntryPoints && e->index < h.entry_points.size()) {
                    Vec3& p = h.entry_points[e->index].position;
                    p = {p.x + by.x, p.y + by.y, p.z + by.z};
                } else if (e->layer == MapLayer::Cameras) {
                    model::MapCameraView* c = e->index < h.cameras.size() ? &h.cameras[e->index]
                                              : h.start                  ? &*h.start
                                                                          : nullptr;
                    if (c) {
                        c->position = {c->position.x + by.x, c->position.y + by.y, c->position.z + by.z};
                    }
                }
            }
        },
        "Move", gesture);
}

bool MapEdit::edit_settings(const std::function<void(MapSettings&)>& change, const std::string& label,
                            std::uint64_t gesture) {
    MapSettings after = document_.settings();
    change(after);
    if (after == document_.settings()) {
        return false;
    }
    if (gesture == 0) {
        history_.seal();
    }
    history_.push(set_settings(document_.settings(), std::move(after), label, gesture));
    if (gesture == 0) {
        history_.seal();
    }
    return true;
}

bool MapEdit::edit_roads(const std::function<void(model::RoadNetwork&)>& change, const std::string& label,
                         std::uint64_t gesture) {
    model::RoadNetwork after = document_.roads();
    change(after);
    if (after == document_.roads()) {
        return false;
    }
    if (gesture == 0) {
        history_.seal();
    }
    history_.push(set_roads(document_.roads(), std::move(after), label, gesture));
    if (gesture == 0) {
        history_.seal();
    }
    return true;
}

bool MapEdit::set_picture(Bytes png, const std::string& label) {
    if (png == document_.picture()) {
        return false;
    }
    history_.seal();
    history_.push(editor::set_picture(document_.picture(), std::move(png), label));
    history_.seal();
    return true;
}

bool MapEdit::move_entities(const std::vector<ElementId>& ids, Vec3 by, std::uint64_t gesture) {
    return edit_entities(ids, [&](model::MapEntity& e) { translate_entity(e, by); }, "Move", gesture);
}

} // namespace oe::editor

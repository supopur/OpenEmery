#include "oe/editor/map_document.hpp"

#include "oe/editor/map_commands.hpp"
#include "oe/editor/map_files.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>

namespace oe::editor {
namespace {

constexpr const char* kLayerNames[] = {"Objects",         "Houses",       "Open houses",    "Vehicles",
                                       "Persons",         "Streets",      "Paths",          "Triggers",
                                       "Virtual objects", "Spawn points", "Waiting points", "Stopping points",
                                       "Fire objects",    "Sounds",       "Liquids",        "Volumes",
                                       "Detail polygons", "Decals",       "Entry points",   "Regions",
                                       "Cameras"};
static_assert(std::size(kLayerNames) == kMapLayers);

MapLayer layer_of(model::MapObjectKind kind) {
    switch (kind) {
    case model::MapObjectKind::House:
        return MapLayer::Houses;
    case model::MapObjectKind::OpenHouse:
        return MapLayer::OpenHouses;
    case model::MapObjectKind::Vehicle:
        return MapLayer::Vehicles;
    case model::MapObjectKind::Person:
        return MapLayer::Persons;
    case model::MapObjectKind::Object:
        break;
    }
    return MapLayer::Objects;
}

MapLayer layer_of(model::MapEntityKind kind) {
    using K = model::MapEntityKind;
    switch (kind) {
    case K::Liquid:
        return MapLayer::Liquids;
    case K::VirtualObject:
        return MapLayer::VirtualObjects;
    case K::Path:
        return MapLayer::Paths;
    case K::FireObject:
        return MapLayer::FireObjects;
    case K::Trigger:
        return MapLayer::Triggers;
    case K::Street:
        return MapLayer::Streets;
    case K::SpawnPoint:
        return MapLayer::SpawnPoints;
    case K::DetailPolygon:
        return MapLayer::DetailPolygons;
    case K::WaitingPoint:
        return MapLayer::WaitingPoints;
    case K::Sound:
        return MapLayer::Sounds;
    case K::Volume:
        return MapLayer::Volumes;
    case K::StoppingPoint:
        return MapLayer::StoppingPoints;
    case K::Decal:
        break;
    }
    return MapLayer::Decals;
}

// "mod:Prototypes/Objects/Trees/oak.e4p" -> "oak"
std::string stem(std::string_view path) {
    const auto slash = path.find_last_of("/\\:");
    if (slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
    }
    const auto dot = path.find_last_of('.');
    if (dot != std::string_view::npos && dot > 0) {
        path = path.substr(0, dot);
    }
    return std::string(path);
}

// What an entity refers to: its target, material or sound, or the texture of its mesh.
std::string source_of(const model::MapEntity& e) {
    if (e.reference.empty() && e.mesh && !e.mesh->materials.empty()) {
        return e.mesh->materials[0].texture;
    }
    return e.reference;
}

bool named(const std::string& name) {
    return !name.empty() && vfs::fold_case(name) != "unnamed";
}

std::string label_of(const std::string& name, std::string_view source, std::uint32_t id) {
    if (named(name)) {
        return name;
    }
    const std::string what = stem(source);
    return (what.empty() ? std::string("Unnamed") : what) + " #" + std::to_string(id);
}

Vec3 middle(const std::vector<Vec3>& points) {
    Vec3 sum{};
    for (const Vec3& p : points) {
        sum = {sum.x + p.x, sum.y + p.y, sum.z + p.z};
    }
    const float n = static_cast<float>(std::max<std::size_t>(1, points.size()));
    return {sum.x / n, sum.y / n, sum.z / n};
}

Vec3 position_of(const model::MapEntity& e) {
    if (e.waiting) {
        return e.waiting->centre;
    }
    if (e.area && !e.area->points.empty()) {
        return middle(e.area->points);
    }
    if (!e.points.empty()) {
        return middle(e.points);
    }
    if (e.bounds) {
        return {(e.bounds->min.x + e.bounds->max.x) / 2, (e.bounds->min.y + e.bounds->max.y) / 2,
                (e.bounds->min.z + e.bounds->max.z) / 2};
    }
    return {};
}

std::string entry_label(const model::MapEntryPoint& p, std::size_t index) {
    return std::string(p.distance > 0 ? "Entry" : "Exit") + " #" + std::to_string(index + 1);
}

std::string camera_label(const model::MapCameraView& c, std::size_t index) {
    return c.name.empty() ? "Camera #" + std::to_string(index + 1) : c.name;
}

std::string number(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", static_cast<double>(v));
    return text;
}

std::string point(Vec3 p) {
    return number(p.x) + ", " + number(p.y) + ", " + number(p.z);
}

float line_length(const std::vector<Vec3>& points, bool closed) {
    float total = 0;
    for (std::size_t i = 0; i + 1 < points.size() + (closed ? 1 : 0); ++i) {
        const Vec3 &a = points[i], &b = points[(i + 1) % points.size()];
        const float x = b.x - a.x, y = b.y - a.y, z = b.z - a.z;
        total += std::sqrt(x * x + y * y + z * z);
    }
    return total;
}

} // namespace

const char* layer_name(MapLayer layer) {
    const auto i = static_cast<std::size_t>(layer);
    return i < kMapLayers ? kLayerNames[i] : "";
}

Bytes MapDocument::write() const {
    const auto files = codec::native::write_map(native());
    return files ? pack_map_files(*files) : Bytes{};
}

std::function<Bytes()> MapDocument::snapshot() const {
    return [copy = std::make_shared<const codec::native::NativeMap>(native())] {
        const auto files = codec::native::write_map(*copy);
        return files ? pack_map_files(*files) : Bytes{};
    };
}

Result<void> MapDocument::read(ByteView data) {
    if (is_packed_map(data)) {
        const auto files = unpack_map_files(data);
        if (!files) {
            return files.error();
        }
        auto native = codec::native::read_map(*files);
        if (!native) {
            return native.error();
        }
        set_native(std::move(*native));
        return {};
    }
    auto map = codec::legacy::read_e4m(data);
    if (!map) {
        return map.error();
    }
    set_map(std::move(*map));
    return {};
}

void MapDocument::set_map(model::Map map) {
    std::vector<codec::native::NativeObject> objects(map.objects.size());
    std::vector<std::uint64_t> entities(map.entities.size());
    std::uint64_t id = 0;
    for (auto& o : objects) {
        o.id = ++id;
    }
    for (auto& e : entities) {
        e = ++id;
    }
    map_ = std::move(map);
    floor_.reset();
    picture_.clear();
    unknown_.clear();
    unknown_of_file_.clear();
    build(objects, entities);
}

void MapDocument::set_native(codec::native::NativeMap native) {
    map_ = std::move(native.map);
    floor_ = std::move(native.floor);
    picture_ = std::move(native.picture);
    unknown_ = std::move(native.unknown);
    unknown_of_file_ = std::move(native.unknown_of_file);
    native.objects.resize(map_.objects.size());
    native.entity_ids.resize(map_.entities.size());
    build(native.objects, native.entity_ids);
}

void MapDocument::set_paint_layers(const std::vector<std::pair<std::uint32_t, std::string>>& layers) {
    std::vector<model::PaintLayer> next;
    for (const auto& [id, material] : layers) {
        const auto old = std::find_if(map_.paint.layers.begin(), map_.paint.layers.end(),
                                      [&](const auto& l) { return l.id == id; });
        next.push_back({id, material, old == map_.paint.layers.end() ? decltype(old->tiles){} : std::move(old->tiles)});
    }
    map_.paint.layers = std::move(next);
    ++revision_;
}

void MapDocument::set_paint_tile(std::uint32_t layer, model::PaintChunk chunk, const model::PaintTile& tile) {
    for (auto& l : map_.paint.layers) {
        if (l.id != layer) continue;
        if (tile.empty()) {
            l.tiles.erase(chunk);
        } else {
            l.tiles[chunk] = tile;
        }
    }
    // Its samples are also corners of the chunks before it.
    for (int dy = 0; dy < 2; ++dy) {
        for (int dx = 0; dx < 2; ++dx) changed_paint_.push_back({chunk.first - dx, chunk.second - dy});
    }
    ++revision_;
}

codec::native::NativeMap MapDocument::native() const {
    codec::native::NativeMap out;
    // Everything but the objects and entities, which are taken one by one below.
    const model::Map& m = map_;
    out.map.terrain = m.terrain;
    out.map.floor_texture = m.floor_texture;
    out.map.boundaries = m.boundaries;
    out.map.precache = m.precache;
    out.map.groups = m.groups;
    out.map.regions = m.regions;
    out.map.time_gradient = m.time_gradient;
    out.map.start_time = m.start_time;
    out.map.preset = m.preset;
    out.map.cell_grid = m.cell_grid;
    out.map.roads = m.roads;
    out.map.paint = m.paint;
    out.map.environment = m.environment;
    out.map.scoring = m.scoring;
    out.map.legacy_scoring = m.legacy_scoring;
    out.map.conditions = m.conditions;
    out.map.extra = m.extra;
    if (header_edited_) { // otherwise the bytes read stay as they were
        codec::legacy::set_entry_points(out.map, header_.entry_points);
        codec::legacy::set_cameras(out.map, header_.cameras);
        codec::legacy::set_start_camera(out.map, header_.start);
    }
    out.floor = floor_;
    out.picture = picture_;
    out.unknown = unknown_;
    out.unknown_of_file = unknown_of_file_;

    std::vector<std::uint32_t> objects, entities;
    for (std::uint32_t slot = 0; slot < elements_.size(); ++slot) {
        const MapElement& e = elements_[slot];
        if (is_object_layer(e.layer)) {
            if (!e.removed) {
                objects.push_back(slot);
            }
        } else if (e.layer < MapLayer::EntryPoints && !e.removed) {
            entities.push_back(slot);
        }
    }
    const auto by_id = [this](std::uint32_t a, std::uint32_t b) { return elements_[a].id < elements_[b].id; };
    std::sort(objects.begin(), objects.end(), by_id);
    std::sort(entities.begin(), entities.end(), by_id);
    out.map.objects.reserve(objects.size());
    out.objects.reserve(objects.size());
    for (const std::uint32_t slot : objects) {
        const MapElement& e = elements_[slot];
        out.map.objects.push_back(m.objects[e.index]);
        out.objects.push_back({e.id.value, e.scale, e.group, e.hidden, e.locked});
    }
    out.map.entities.reserve(entities.size());
    for (const std::uint32_t slot : entities) {
        out.map.entities.push_back(m.entities[elements_[slot].index]);
        out.entity_ids.push_back(elements_[slot].id.value);
    }
    return out;
}

ElementId MapDocument::new_element_id() {
    last_id_ = std::max(make_element_id().value, last_id_ + 1);
    return ElementId{last_id_};
}

void MapDocument::build(const std::vector<codec::native::NativeObject>& objects,
                        const std::vector<std::uint64_t>& entities) {
    header_.entry_points = codec::legacy::map_entry_points(map_);
    header_.cameras = codec::legacy::map_cameras(map_);
    header_.start = codec::legacy::map_start_camera(map_);
    header_edited_ = false;
    elements_.clear();
    by_id_.clear();
    order_.clear();
    haystack_.clear();
    folded_.clear();
    changed_.clear();
    changed_heights_.clear();
    changed_paint_.clear();
    is_changed_.clear();
    counts_.fill(0);
    selection().clear();
    next_map_id_ = 1;
    last_id_ = 0;

    // Entry points, cameras and regions are parts of the map's header, without ids of their own in
    // the files: theirs are far above any other (header_element()).
    const auto add = [&](MapElement e) {
        if (e.id.value < kHeaderIds) {
            last_id_ = std::max(last_id_, e.id.value);
        }
        ++counts_[static_cast<std::size_t>(e.layer)];
        next_map_id_ = std::max(next_map_id_, e.legacy_id + 1);
        by_id_.emplace(e.id.value, static_cast<std::uint32_t>(elements_.size()));
        elements_.push_back(std::move(e));
    };
    by_object_.clear();
    // Room to grow: a paste must not have to move every object.
    const std::size_t room =
        map_.objects.size() + map_.entities.size() + std::max<std::size_t>(4096, map_.objects.size() / 4);
    map_.objects.reserve(room);
    elements_.reserve(room);
    by_object_.reserve(room);
    by_id_.reserve(room);
    order_.reserve(room);
    haystack_.reserve(room);
    folded_.reserve(room);
    is_changed_.reserve(room);
    changed_.reserve(room);
    names_.clear();
    for (std::size_t i = 0; i < map_.objects.size(); ++i) {
        const model::MapObject& o = map_.objects[i];
        count_name(o.name, 1);
        by_object_.push_back(static_cast<std::uint32_t>(elements_.size()));
        const codec::native::NativeObject& n = objects[i];
        add({ElementId{n.id}, layer_of(o.kind), static_cast<std::uint32_t>(i), o.id,
             label_of(o.name, o.prototype, o.id), o.prototype, o.position, o.bounds, n.scale, n.group,
             n.hidden, n.locked});
    }
    for (std::size_t i = 0; i < map_.entities.size(); ++i) {
        const model::MapEntity& e = map_.entities[i];
        std::string source = source_of(e);
        add({ElementId{entities[i]}, layer_of(e.kind), static_cast<std::uint32_t>(i), e.id,
             label_of(e.name, source, e.id), source, position_of(e), e.bounds});
    }
    for (std::size_t i = 0; i < header_.entry_points.size(); ++i) {
        const auto& p = header_.entry_points[i];
        const auto n = static_cast<std::uint32_t>(i);
        add({header_element(MapLayer::EntryPoints, i), MapLayer::EntryPoints, n, n + 1, entry_label(p, i), "",
             p.position, std::nullopt});
    }
    for (std::size_t i = 0; i < map_.regions.size(); ++i) {
        const auto& r = map_.regions[i];
        add({header_element(MapLayer::Regions, i), MapLayer::Regions, static_cast<std::uint32_t>(i), r.id,
             label_of(r.name, "region", r.id), "", r.position, std::nullopt});
    }
    const std::size_t named = header_.cameras.size();
    for (std::size_t i = 0; i < named + (header_.start ? 1 : 0); ++i) {
        const model::MapCameraView& c = i < named ? header_.cameras[i] : *header_.start;
        add({header_element(MapLayer::Cameras, i), MapLayer::Cameras, static_cast<std::uint32_t>(i),
             static_cast<std::uint32_t>(i + 1), i < named ? camera_label(c, i) : "Start camera", "", c.position,
             std::nullopt});
    }

    haystack_.resize(elements_.size());
    folded_.resize(elements_.size());
    is_changed_.assign(elements_.size(), 0);
    order_.resize(elements_.size());
    for (std::uint32_t i = 0; i < order_.size(); ++i) {
        index_element(i);
        order_[i] = i;
    }
    std::sort(order_.begin(), order_.end(),
              [this](std::uint32_t a, std::uint32_t b) { return ordered_before(a, b); });
}

void MapDocument::count_name(const std::string& name, int by) {
    if (!named(name)) {
        return;
    }
    const auto at = names_.try_emplace(vfs::fold_case(name), 0).first;
    if ((at->second += by) <= 0) {
        names_.erase(at);
    }
}

int MapDocument::name_count(std::string_view name) const {
    const auto at = names_.find(vfs::fold_case(name));
    return at == names_.end() ? 0 : at->second;
}

void MapDocument::index_element(std::uint32_t slot) {
    const MapElement& e = elements_[slot];
    folded_[slot] = vfs::fold_case(e.label);
    const std::string& name = is_object_layer(e.layer) ? map_.objects[e.index].name : e.label;
    haystack_[slot] = folded_[slot] + '\n' + vfs::fold_case(e.source) + '\n' + vfs::fold_case(name) + "\n#" +
                      std::to_string(e.legacy_id);
}

bool MapDocument::ordered_before(std::uint32_t a, std::uint32_t b) const {
    if (elements_[a].layer != elements_[b].layer) {
        return elements_[a].layer < elements_[b].layer;
    }
    return folded_[a] != folded_[b] ? folded_[a] < folded_[b] : a < b;
}

void MapDocument::insert_in_order(std::uint32_t slot) {
    const auto at =
        std::lower_bound(order_.begin(), order_.end(), slot,
                         [this](std::uint32_t a, std::uint32_t b) { return ordered_before(a, b); });
    order_.insert(at, slot);
}

const MapElement* MapDocument::find(ElementId id) const {
    const auto at = by_id_.find(id.value);
    return at == by_id_.end() || elements_[at->second].removed ? nullptr : &elements_[at->second];
}

std::optional<std::uint32_t> MapDocument::slot(ElementId id) const {
    const auto at = by_id_.find(id.value);
    return at == by_id_.end() ? std::nullopt : std::optional<std::uint32_t>(at->second);
}

const MapElement* MapDocument::object(std::size_t index) const {
    return index < by_object_.size() ? &elements_[by_object_[index]] : nullptr;
}

std::size_t MapDocument::live_count() const {
    std::size_t n = 0;
    for (const std::size_t c : counts_) {
        n += c;
    }
    return n;
}

void MapDocument::search(std::string_view query, std::vector<std::uint32_t>& out) const {
    std::vector<std::string> words;
    const std::string folded = vfs::fold_case(query);
    for (std::size_t at = 0; at < folded.size();) {
        const std::size_t end = std::min(folded.find(' ', at), folded.size());
        if (end > at) {
            words.push_back(folded.substr(at, end - at));
        }
        at = end + 1;
    }
    out.clear();
    out.reserve(order_.size());
    for (const std::uint32_t i : order_) {
        if (!elements_[i].removed && std::all_of(words.begin(), words.end(), [&](const std::string& w) {
                return haystack_[i].find(w) != std::string::npos;
            })) {
            out.push_back(i);
        }
    }
}

MapElement* MapDocument::placed(ElementId id) {
    const auto at = by_id_.find(id.value);
    if (at == by_id_.end()) {
        return nullptr;
    }
    MapElement& e = elements_[at->second];
    return !e.removed && is_object_layer(e.layer) ? &e : nullptr;
}

const model::MapEntity* MapDocument::map_entity(ElementId id) const {
    const MapElement* e = find(id);
    return e && !is_object_layer(e->layer) && e->layer < MapLayer::EntryPoints ? &map_.entities[e->index] : nullptr;
}

std::optional<EntityState> MapDocument::entity_state(ElementId id) const {
    const model::MapEntity* e = map_entity(id);
    if (!e) {
        return std::nullopt;
    }
    return EntityState{id, *e};
}

const model::MapObject* MapDocument::map_object(ElementId id) const {
    const MapElement* e = find(id);
    return e && is_object_layer(e->layer) ? &map_.objects[e->index] : nullptr;
}

std::optional<ObjectState> MapDocument::state(ElementId id) const {
    const MapElement* e = find(id);
    if (!e || !is_object_layer(e->layer)) {
        return std::nullopt;
    }
    return ObjectState{e->id, map_.objects[e->index], e->scale, e->group, e->hidden, e->locked};
}

std::optional<Placement> MapDocument::placement(ElementId id) const {
    const MapElement* e = find(id);
    if (!e || !is_object_layer(e->layer)) {
        return std::nullopt;
    }
    const model::MapObject& o = map_.objects[e->index];
    return Placement{o.position, o.rotation, e->scale, o.bounds};
}

void MapDocument::touch(std::uint32_t slot) {
    ++revision_;
    if (!is_changed_[slot]) {
        is_changed_[slot] = 1;
        changed_.push_back(slot);
    }
}

void MapDocument::take_changes(std::vector<std::uint32_t>& out) {
    out.clear();
    out.swap(changed_);
    for (const std::uint32_t slot : out) {
        is_changed_[slot] = 0;
    }
}

void MapDocument::put(const ObjectState& state) {
    ++list_revision_;
    if (!state.id) {
        return;
    }
    const auto known = by_id_.find(state.id.value);
    std::uint32_t slot;
    bool ordered = false; // already at its place in order_
    if (known == by_id_.end()) {
        slot = static_cast<std::uint32_t>(elements_.size());
        MapElement e;
        e.id = state.id;
        e.layer = layer_of(state.object.kind);
        e.index = static_cast<std::uint32_t>(map_.objects.size());
        e.removed = true; // counted below
        map_.objects.push_back(state.object);
        by_object_.push_back(slot);
        by_id_.emplace(state.id.value, slot);
        elements_.push_back(std::move(e));
        haystack_.emplace_back();
        folded_.emplace_back();
        is_changed_.push_back(0);
    } else {
        slot = known->second;
        if (!is_object_layer(elements_[slot].layer)) {
            return; // a damaged journal: the id is not a placed object's
        }
        if (!elements_[slot].removed) {
            count_name(map_.objects[elements_[slot].index].name, -1);
        }
        map_.objects[elements_[slot].index] = state.object;
        ordered = true;
    }
    const model::MapObject& o = state.object;
    std::string label = label_of(o.name, o.prototype, o.id);
    if (ordered && (elements_[slot].layer != layer_of(o.kind) || elements_[slot].label != label)) {
        std::erase(order_, slot);
        ordered = false;
    }
    MapElement& e = elements_[slot];
    if (!e.removed) {
        --counts_[static_cast<std::size_t>(e.layer)];
    }
    e.layer = layer_of(o.kind);
    e.removed = false;
    ++counts_[static_cast<std::size_t>(e.layer)];
    count_name(o.name, 1);
    e.legacy_id = o.id;
    e.label = std::move(label);
    e.source = o.prototype;
    e.position = o.position;
    e.bounds = o.bounds;
    e.scale = state.scale;
    e.group = state.group;
    e.hidden = state.hidden;
    e.locked = state.locked;
    next_map_id_ = std::max(next_map_id_, o.id + 1);
    index_element(slot);
    if (!ordered) {
        insert_in_order(slot);
    }
    touch(slot);
}

void MapDocument::put_entity(const EntityState& state) {
    ++list_revision_;
    if (!state.id) {
        return;
    }
    const model::MapEntity& entity = state.entity;
    MapElement e;
    e.id = state.id;
    e.layer = layer_of(entity.kind);
    if (const auto known = by_id_.find(state.id.value); known == by_id_.end()) {
        e.index = static_cast<std::uint32_t>(map_.entities.size());
        map_.entities.push_back(entity);
    } else {
        const MapElement& old = elements_[known->second];
        if (old.layer >= MapLayer::EntryPoints || is_object_layer(old.layer) || old.layer != e.layer) {
            return; // a damaged journal: the id is not an entity of this kind
        }
        e.index = old.index;
        map_.entities[old.index] = entity;
    }
    e.legacy_id = entity.id;
    e.source = source_of(entity);
    e.label = label_of(entity.name, e.source, entity.id);
    e.position = position_of(entity);
    e.bounds = entity.bounds;
    next_map_id_ = std::max(next_map_id_, entity.id + 1);
    place_element(e);
}

void MapDocument::place_element(const MapElement& proto) {
    const auto known = by_id_.find(proto.id.value);
    std::uint32_t slot;
    bool ordered = false; // already at its place in order_
    if (known == by_id_.end()) {
        slot = static_cast<std::uint32_t>(elements_.size());
        MapElement e = proto;
        e.removed = true; // counted below
        by_id_.emplace(proto.id.value, slot);
        elements_.push_back(std::move(e));
        haystack_.emplace_back();
        folded_.emplace_back();
        is_changed_.push_back(0);
    } else {
        slot = known->second;
        ordered = true;
        if (elements_[slot].label != proto.label || elements_[slot].layer != proto.layer) {
            std::erase(order_, slot);
            ordered = false;
        }
    }
    MapElement& e = elements_[slot];
    if (e.removed) {
        ++counts_[static_cast<std::size_t>(proto.layer)];
    }
    e.removed = false;
    e.layer = proto.layer;
    e.index = proto.index;
    e.legacy_id = proto.legacy_id;
    e.label = proto.label;
    e.source = proto.source;
    e.position = proto.position;
    e.bounds = proto.bounds;
    index_element(slot);
    if (!ordered) {
        insert_in_order(slot);
    }
    touch(slot);
}

MapSettings MapDocument::settings() const {
    return {map_.time_gradient, map_.start_time, map_.environment, map_.boundaries, map_.scoring, map_.conditions};
}

void MapDocument::set_settings(const MapSettings& settings) {
    map_.time_gradient = settings.time_gradient;
    map_.start_time = settings.start_time;
    map_.environment = settings.environment;
    map_.boundaries = settings.boundaries;
    map_.scoring = settings.scoring;
    map_.conditions = settings.conditions;
    ++revision_;
}

void MapDocument::set_header(const HeaderState& header) {
    ++list_revision_;
    // The ids follow the places in the lists: if a list got shorter or longer, a selected id may
    // now be another element, so the header's elements are deselected.
    const bool same_shape = header.entry_points.size() == header_.entry_points.size() &&
                            header.cameras.size() == header_.cameras.size() &&
                            header.start.has_value() == header_.start.has_value();
    header_ = header;
    header_edited_ = true;
    sync_header_elements();
    std::vector<ElementId> gone;
    for (const ElementId id : selection().ids()) {
        const MapElement* e = find(id);
        if (!e || (!same_shape && e->layer >= MapLayer::EntryPoints && e->layer != MapLayer::Regions)) {
            gone.push_back(id);
        }
    }
    selection().remove_all(gone);
}

void MapDocument::sync_header_elements() {
    const auto sync = [&](MapLayer layer, std::size_t count, const std::function<MapElement(std::size_t)>& make) {
        for (std::size_t i = 0;; ++i) {
            const ElementId id = header_element(layer, i);
            if (i < count) {
                MapElement e = make(i);
                e.id = id;
                e.layer = layer;
                e.index = static_cast<std::uint32_t>(i);
                e.legacy_id = static_cast<std::uint32_t>(i + 1);
                place_element(e);
                continue;
            }
            const auto known = by_id_.find(id.value);
            if (known == by_id_.end()) {
                break; // slots are made one after the other: no more
            }
            MapElement& old = elements_[known->second];
            if (!old.removed) {
                old.removed = true;
                --counts_[static_cast<std::size_t>(layer)];
                touch(known->second);
            }
        }
    };
    sync(MapLayer::EntryPoints, header_.entry_points.size(), [&](std::size_t i) {
        MapElement e;
        e.label = entry_label(header_.entry_points[i], i);
        e.position = header_.entry_points[i].position;
        return e;
    });
    const std::size_t named = header_.cameras.size();
    sync(MapLayer::Cameras, named + (header_.start ? 1 : 0), [&](std::size_t i) {
        MapElement e;
        const model::MapCameraView& c = i < named ? header_.cameras[i] : *header_.start;
        e.label = i < named ? camera_label(c, i) : "Start camera";
        e.position = c.position;
        return e;
    });
}

void MapDocument::set_removed(ElementId id, bool removed) {
    ++list_revision_;
    const auto at = by_id_.find(id.value);
    if (at == by_id_.end()) {
        return;
    }
    MapElement& e = elements_[at->second];
    if (e.layer >= MapLayer::EntryPoints || e.removed == removed) {
        return; // the header's parts are not removed one by one
    }
    e.removed = removed;
    if (is_object_layer(e.layer)) {
        count_name(map_.objects[e.index].name, removed ? -1 : 1);
    }
    auto& count = counts_[static_cast<std::size_t>(e.layer)];
    removed ? --count : ++count;
    touch(at->second);
}

void MapDocument::set_placement(ElementId id, const Placement& p) {
    if (MapElement* e = placed(id)) {
        model::MapObject& o = map_.objects[e->index];
        o.position = e->position = p.position;
        o.rotation = p.rotation;
        o.bounds = p.bounds;
        e->bounds = p.bounds;
        e->scale = p.scale;
        touch(static_cast<std::uint32_t>(e - elements_.data()));
    }
}

void MapDocument::set_flags(ElementId id, bool hidden, bool locked) {
    if (MapElement* e = placed(id); e && (e->hidden != hidden || e->locked != locked)) {
        e->hidden = hidden;
        e->locked = locked;
        touch(*slot(id));
    }
}

void MapDocument::set_group(ElementId id, std::uint64_t group) {
    if (MapElement* e = placed(id); e && e->group != group) {
        e->group = group;
        touch(*slot(id));
    }
}

void MapDocument::set_object(ElementId id, const model::MapObject& object) {
    ++list_revision_;
    if (const auto s = state(id)) {
        ObjectState next = *s;
        next.object = object;
        put(next);
    }
}

std::vector<MapProperty> MapDocument::properties(ElementId id) const {
    std::vector<MapProperty> out;
    const MapElement* element = find(id);
    if (!element) {
        return out;
    }
    const auto add = [&](const char* name, std::string value) {
        if (!value.empty()) {
            out.push_back({name, std::move(value)});
        }
    };
    add("Kind", layer_name(element->layer));
    if (element->layer == MapLayer::EntryPoints) {
        const auto& p = header_.entry_points[element->index];
        add("Position", point(p.position));
        add("Direction", point(p.direction));
        add("Distance", p.distance > 0 ? number(p.distance) : "none (an exit)");
        add("Vehicles", p.kind == 1 ? "air" : p.kind == 2 ? "water" : "land");
        return out;
    }
    if (element->layer == MapLayer::Cameras) {
        const bool start = element->index >= header_.cameras.size();
        const model::MapCameraView& c = start ? *header_.start : header_.cameras[element->index];
        add("Name", start ? "Start camera" : c.name);
        add("Position", point(c.position));
        add("Yaw", number(c.yaw) + " degrees");
        add("Pitch", number(c.pitch) + " degrees");
        add("Roll", number(c.roll) + " degrees");
        return out;
    }
    if (element->layer == MapLayer::Regions) {
        const auto& r = map_.regions[element->index];
        add("Name", r.name);
        add("Map id", std::to_string(r.id));
        add("Position", point(r.position));
        return out;
    }

    const std::string& name = is_object_layer(element->layer) ? map_.objects[element->index].name
                                                              : map_.entities[element->index].name;
    add("Name", name);
    add("Map id", std::to_string(element->legacy_id));
    add("Element id", to_string(element->id));
    add("Position", point(element->position));

    if (is_object_layer(element->layer)) {
        const model::MapObject& o = map_.objects[element->index];
        const auto& m = o.rotation.m;
        constexpr float kDegrees = 57.29577951f;
        add("Heading", number(std::atan2(m[1][0], m[0][0]) * kDegrees) + " degrees");
        if (std::abs(m[2][2] - 1) > 1e-3f) {
            add("Tilt", number(std::acos(std::clamp(m[2][2], -1.0f, 1.0f)) * kDegrees) + " degrees");
        }
        add("Size", point({o.bounds.max.x - o.bounds.min.x, o.bounds.max.y - o.bounds.min.y,
                           o.bounds.max.z - o.bounds.min.z}));
        add("Prototype", o.prototype);
        add("Category", o.category);
        add("Path", o.path);
        add("Animation", o.animation);
        std::string commands;
        for (const auto& c : o.commands) {
            commands += (commands.empty() ? "" : ", ") + c;
        }
        add("Commands", commands);
        if (!o.children.empty()) {
            add("Parts on", std::to_string(o.children.size()));
        }
        if (o.kind == model::MapObjectKind::Person) {
            if (const auto traits = codec::legacy::person_traits(o)) {
                add("Health", number(traits->health));
                add("Life", number(traits->life));
                add("Injured",
                    traits->injured ? "yes, reason " + std::to_string(traits->injury_reason) : "no");
            }
        }
    } else {
        const model::MapEntity& e = map_.entities[element->index];
        using K = model::MapEntityKind;
        const char* refers = e.kind == K::Liquid          ? "Material"
                             : e.kind == K::VirtualObject ? "Terrain type"
                             : e.kind == K::FireObject    ? "Fire material"
                             : e.kind == K::Trigger       ? "Target"
                             : e.kind == K::Sound         ? "Sound"
                             : e.kind == K::SpawnPoint    ? "Path"
                                                          : "Refers to";
        add(refers, e.reference);
        if (e.area) {
            add("Corners", std::to_string(e.area->points.size()));
            add("Outline length", number(line_length(e.area->points, true)));
        }
        if (e.points.size() > 1) {
            add("Points", std::to_string(e.points.size()));
            add("Length", number(line_length(e.points, false)));
        }
        if (e.kind == K::Street && !e.widths.empty()) {
            const auto [low, high] =
                std::minmax_element(e.widths.begin(), e.widths.end() - (e.widths.size() > 1));
            add("Width", *low == *high ? number(*low) : number(*low) + " to " + number(*high));
        }
        if (e.kind == K::Path) {
            constexpr const char* kModes[] = {"forward", "backward", "loop", "ping-pong"};
            add("Followed", e.path_mode < 4 ? kModes[e.path_mode] : std::to_string(e.path_mode));
        }
        if (e.kind == K::SpawnPoint) {
            add("Spawns", e.spawn.kind == 1 ? "vehicles" : "persons");
            add("Active", e.spawn.active ? "from the start" : "waits for a script");
            add("Interval", number(e.spawn.interval));
            add("Speed", number(e.spawn.speed));
            for (const auto& choice : e.spawns) {
                add("Choice", stem(choice.prototype) + " (weight " + number(choice.weight) + ")");
            }
        }
        if (e.waiting) {
            add("Direction", point(e.waiting->direction));
            add("Radius", number(e.waiting->radius));
            add("Type", std::to_string(e.waiting->type));
        }
        if (e.mesh) {
            add("Triangles", std::to_string(e.mesh->triangles.size()));
            if (!e.mesh->materials.empty()) {
                add("Texture", e.mesh->materials[0].texture);
            }
        }
    }

    std::string groups;
    for (const auto& g : map_.groups) {
        if (!name.empty() && std::find(g.members.begin(), g.members.end(), name) != g.members.end()) {
            groups += (groups.empty() ? "" : ", ") + g.name;
        }
    }
    add("Groups", groups);
    return out;
}

} // namespace oe::editor

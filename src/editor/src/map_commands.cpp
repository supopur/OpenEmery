#include "oe/editor/map_commands.hpp"

#include "oe/codec/native/roads.hpp"
#include "oe/editor/ground_paint.hpp"
#include "oe/editor/landscape.hpp"
#include "oe/editor/entity_edit.hpp"
#include "oe/editor/file_io.hpp"

#include <bit>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

namespace oe::editor {
namespace {

// --- Bytes -------------------------------------------------------------------------------------

constexpr int kMaxDepth = 32;               // of a property tree
constexpr std::uint32_t kMaxList = 1 << 20; // of any list in a record

void write_vec(ByteWriter& out, Vec3 v) {
    out.f32(v.x);
    out.f32(v.y);
    out.f32(v.z);
}

bool read_vec(ByteReader& in, Vec3& v) {
    const auto x = in.f32(), y = in.f32(), z = in.f32();
    if (!x || !y || !z) {
        return false;
    }
    v = {*x, *y, *z};
    return true;
}

void write_box(ByteWriter& out, const Aabb& b) {
    write_vec(out, b.min);
    write_vec(out, b.max);
}

bool read_box(ByteReader& in, Aabb& b) {
    return read_vec(in, b.min) && read_vec(in, b.max);
}

void write_mat(ByteWriter& out, const Mat3& m) {
    for (const auto& row : m.m) {
        for (const float v : row) {
            out.f32(v);
        }
    }
}

bool read_mat(ByteReader& in, Mat3& m) {
    for (auto& row : m.m) {
        for (float& v : row) {
            const auto read = in.f32();
            if (!read) {
                return false;
            }
            v = *read;
        }
    }
    return true;
}

// A count that the bytes left could hold, `smallest` each.
std::optional<std::uint32_t> read_count(ByteReader& in, std::size_t smallest) {
    const auto n = in.u32();
    if (!n || *n > kMaxList || std::size_t{*n} * smallest > in.remaining()) {
        return std::nullopt;
    }
    return n;
}

void write_node(ByteWriter& out, const model::PropertyNode& node) {
    out.text(node.name);
    out.u32(static_cast<std::uint32_t>(node.properties.size()));
    for (const model::Property& p : node.properties) {
        out.text(p.key);
        out.u8(static_cast<std::uint8_t>(p.value.index()));
        if (const auto* i = std::get_if<std::int32_t>(&p.value)) {
            out.u32(static_cast<std::uint32_t>(*i));
        } else if (const auto* f = std::get_if<float>(&p.value)) {
            out.f32(*f);
        } else {
            out.text(std::get<std::string>(p.value));
        }
    }
    out.u32(static_cast<std::uint32_t>(node.child_groups.size()));
    for (const std::uint32_t g : node.child_groups) {
        out.u32(g);
    }
    out.u32(static_cast<std::uint32_t>(node.children.size()));
    for (const model::PropertyNode& child : node.children) {
        write_node(out, child);
    }
}

bool read_node(ByteReader& in, model::PropertyNode& node, int depth) {
    auto name = read_text(in);
    const auto properties = name ? read_count(in, 9) : std::nullopt;
    if (!properties || depth > kMaxDepth) {
        return false;
    }
    node.name = std::move(*name);
    for (std::uint32_t i = 0; i < *properties; ++i) {
        auto key = read_text(in);
        const auto type = in.u8();
        if (!key || !type) {
            return false;
        }
        model::Property p{std::move(*key), std::int32_t{0}};
        if (*type == 0) {
            const auto v = in.i32();
            if (!v) {
                return false;
            }
            p.value = *v;
        } else if (*type == 1) {
            const auto v = in.f32();
            if (!v) {
                return false;
            }
            p.value = *v;
        } else if (*type == 2) {
            auto v = read_text(in);
            if (!v) {
                return false;
            }
            p.value = std::move(*v);
        } else {
            return false;
        }
        node.properties.push_back(std::move(p));
    }
    const auto groups = read_count(in, 4);
    if (!groups) {
        return false;
    }
    for (std::uint32_t i = 0; i < *groups; ++i) {
        const auto g = in.u32();
        if (!g) {
            return false;
        }
        node.child_groups.push_back(*g);
    }
    const auto children = read_count(in, 16);
    if (!children) {
        return false;
    }
    for (std::uint32_t i = 0; i < *children; ++i) {
        if (!read_node(in, node.children.emplace_back(), depth + 1)) {
            return false;
        }
    }
    return true;
}

void write_record(ByteWriter& out, const model::MapObject& o) {
    out.u8(static_cast<std::uint8_t>(o.kind));
    out.u32(o.id);
    out.text(o.name);
    out.text(o.category);
    out.text(o.prototype);
    write_box(out, o.bounds);
    write_vec(out, o.position);
    write_mat(out, o.rotation);
    out.u32(static_cast<std::uint32_t>(o.children.size()));
    for (const std::uint32_t c : o.children) {
        out.u32(c);
    }
    out.text(o.animation);
    out.u32(static_cast<std::uint32_t>(o.commands.size()));
    for (const std::string& c : o.commands) {
        out.text(c);
    }
    out.text(o.path);
    write_node(out, o.extra);
}

bool read_record(ByteReader& in, model::MapObject& o) {
    const auto kind = in.u8();
    const auto id = in.u32();
    auto name = read_text(in);
    auto category = read_text(in);
    auto prototype = read_text(in);
    if (!kind || *kind > static_cast<std::uint8_t>(model::MapObjectKind::OpenHouse) || !id || !name ||
        !category || !prototype || !read_box(in, o.bounds) || !read_vec(in, o.position) ||
        !read_mat(in, o.rotation)) {
        return false;
    }
    o.kind = static_cast<model::MapObjectKind>(*kind);
    o.id = *id;
    o.name = std::move(*name);
    o.category = std::move(*category);
    o.prototype = std::move(*prototype);
    const auto children = read_count(in, 4);
    if (!children) {
        return false;
    }
    for (std::uint32_t i = 0; i < *children; ++i) {
        const auto c = in.u32();
        if (!c) {
            return false;
        }
        o.children.push_back(*c);
    }
    auto animation = read_text(in);
    const auto commands = animation ? read_count(in, 4) : std::nullopt;
    if (!commands) {
        return false;
    }
    o.animation = std::move(*animation);
    for (std::uint32_t i = 0; i < *commands; ++i) {
        auto c = read_text(in);
        if (!c) {
            return false;
        }
        o.commands.push_back(std::move(*c));
    }
    auto path = read_text(in);
    if (!path) {
        return false;
    }
    o.path = std::move(*path);
    return read_node(in, o.extra, 0);
}

std::size_t node_bytes(const model::PropertyNode& node) {
    std::size_t n = sizeof(node) + node.name.capacity() + node.child_groups.capacity() * 4;
    for (const model::Property& p : node.properties) {
        n += sizeof(p) + p.key.capacity();
        if (const auto* s = std::get_if<std::string>(&p.value)) {
            n += s->capacity();
        }
    }
    for (const model::PropertyNode& child : node.children) {
        n += node_bytes(child);
    }
    return n;
}

std::size_t record_bytes(const model::MapObject& o) {
    std::size_t n = sizeof(o) + o.name.capacity() + o.category.capacity() + o.prototype.capacity() +
                    o.animation.capacity() + o.path.capacity() + o.children.capacity() * 4 +
                    node_bytes(o.extra) - sizeof(o.extra);
    for (const std::string& c : o.commands) {
        n += sizeof(c) + c.capacity();
    }
    return n;
}

void write_placement(ByteWriter& out, const Placement& p) {
    write_vec(out, p.position);
    write_mat(out, p.rotation);
    write_vec(out, p.scale);
    write_box(out, p.bounds);
}

bool read_placement(ByteReader& in, Placement& p) {
    return read_vec(in, p.position) && read_mat(in, p.rotation) && read_vec(in, p.scale) &&
           read_box(in, p.bounds);
}

// --- Entities ---------------------------------------------------------------------------------

void write_points(ByteWriter& out, const std::vector<Vec3>& points) {
    out.u32(static_cast<std::uint32_t>(points.size()));
    for (const Vec3& p : points) {
        write_vec(out, p);
    }
}

bool read_points(ByteReader& in, std::vector<Vec3>& points) {
    const auto n = read_count(in, 12);
    if (!n) {
        return false;
    }
    points.resize(*n);
    for (Vec3& p : points) {
        if (!read_vec(in, p)) {
            return false;
        }
    }
    return true;
}

void write_mesh(ByteWriter& out, const model::Mesh& m) {
    out.u32(static_cast<std::uint32_t>(m.materials.size()));
    for (const model::MeshMaterial& material : m.materials) {
        out.text(material.name);
        out.text(material.texture);
        write_node(out, material.extra);
    }
    out.u32(static_cast<std::uint32_t>(m.vertices.size()));
    for (const model::MeshVertex& v : m.vertices) {
        write_vec(out, v.position);
        write_vec(out, v.normal);
        out.f32(v.uv.x);
        out.f32(v.uv.y);
    }
    out.u32(static_cast<std::uint32_t>(m.triangles.size()));
    for (const model::MeshTriangle& t : m.triangles) {
        for (const std::uint32_t v : t.vertices) {
            out.u32(v);
        }
        out.u32(t.material);
    }
    out.u32(static_cast<std::uint32_t>(m.vertex_colors.size()));
    for (const std::uint32_t c : m.vertex_colors) {
        out.u32(c);
    }
    write_box(out, m.bounds);
    write_vec(out, m.sphere_center);
    out.f32(m.sphere_radius);
    write_node(out, m.metadata);
}

// Bones and morphs are not kept: a map's own meshes (decals, detail polygons) have none.
bool read_mesh(ByteReader& in, model::Mesh& m) {
    const auto materials = read_count(in, 12);
    if (!materials) {
        return false;
    }
    m.materials.resize(*materials);
    for (model::MeshMaterial& material : m.materials) {
        auto name = read_text(in);
        auto texture = name ? read_text(in) : std::nullopt;
        if (!texture) {
            return false;
        }
        material.name = std::move(*name);
        material.texture = std::move(*texture);
        if (!read_node(in, material.extra, 0)) {
            return false;
        }
    }
    const auto vertices = read_count(in, 32);
    if (!vertices) {
        return false;
    }
    m.vertices.resize(*vertices);
    for (model::MeshVertex& v : m.vertices) {
        // The order of write_mesh: position, normal, then the texture coordinates.
        if (!read_vec(in, v.position) || !read_vec(in, v.normal)) {
            return false;
        }
        const auto u = in.f32(), w = in.f32();
        if (!u || !w) {
            return false;
        }
        v.uv = {*u, *w};
    }
    const auto triangles = read_count(in, 16);
    if (!triangles) {
        return false;
    }
    m.triangles.resize(*triangles);
    for (model::MeshTriangle& t : m.triangles) {
        for (std::uint32_t& v : t.vertices) {
            const auto read = in.u32();
            if (!read || *read >= m.vertices.size()) {
                return false;
            }
            v = *read;
        }
        const auto material = in.u32();
        if (!material || *material >= std::max<std::size_t>(1, m.materials.size())) {
            return false;
        }
        t.material = *material;
    }
    const auto colors = read_count(in, 4);
    if (!colors) {
        return false;
    }
    m.vertex_colors.resize(*colors);
    for (std::uint32_t& c : m.vertex_colors) {
        const auto read = in.u32();
        if (!read) {
            return false;
        }
        c = *read;
    }
    const auto radius = read_box(in, m.bounds) && read_vec(in, m.sphere_center) ? in.f32() : std::nullopt;
    if (!radius) {
        return false;
    }
    m.sphere_radius = *radius;
    return read_node(in, m.metadata, 0);
}

void write_entity(ByteWriter& out, const model::MapEntity& e) {
    out.u8(static_cast<std::uint8_t>(e.kind));
    out.u32(e.id);
    out.text(e.name);
    out.u8(e.bounds ? 1 : 0);
    if (e.bounds) {
        write_box(out, *e.bounds);
    }
    out.u8(e.area ? 1 : 0);
    if (e.area) {
        write_points(out, e.area->points);
        out.u8(e.area->bounds ? 1 : 0);
        if (e.area->bounds) {
            write_box(out, *e.area->bounds);
        }
        write_node(out, e.area->extra);
    }
    write_points(out, e.points);
    out.u32(static_cast<std::uint32_t>(e.widths.size()));
    for (const float w : e.widths) {
        out.f32(w);
    }
    out.u32(e.path_mode);
    out.text(e.reference);
    out.u32(static_cast<std::uint32_t>(e.spawns.size()));
    for (const model::MapSpawnChoice& c : e.spawns) {
        out.text(c.prototype);
        out.f32(c.weight);
    }
    out.u32(e.spawn.kind);
    out.f32(e.spawn.interval);
    out.f32(e.spawn.limit);
    out.f32(e.spawn.speed);
    out.u8(e.spawn.active);
    out.u8(e.mesh ? 1 : 0);
    if (e.mesh) {
        write_mesh(out, *e.mesh);
    }
    out.u8(e.waiting ? 1 : 0);
    if (e.waiting) {
        write_vec(out, e.waiting->direction);
        write_vec(out, e.waiting->centre);
        out.f32(e.waiting->radius);
        out.u8(e.waiting->type);
        out.f32(e.waiting->click_radius);
        out.u8(e.waiting->active ? 1 : 0);
    }
    write_node(out, e.extra);
}

bool read_entity(ByteReader& in, model::MapEntity& e) {
    const auto kind = in.u8();
    const auto id = in.u32();
    auto name = id ? read_text(in) : std::nullopt;
    if (!kind || *kind > static_cast<std::uint8_t>(model::MapEntityKind::Decal) || !name) {
        return false;
    }
    e.kind = static_cast<model::MapEntityKind>(*kind);
    e.id = *id;
    e.name = std::move(*name);
    auto flag = in.u8();
    if (!flag) {
        return false;
    }
    if (*flag) {
        Aabb box;
        if (!read_box(in, box)) {
            return false;
        }
        e.bounds = box;
    }
    if (!(flag = in.u8())) {
        return false;
    }
    if (*flag) {
        model::MapPolygon polygon;
        if (!read_points(in, polygon.points) || !(flag = in.u8())) {
            return false;
        }
        if (*flag) {
            Aabb box;
            if (!read_box(in, box)) {
                return false;
            }
            polygon.bounds = box;
        }
        if (!read_node(in, polygon.extra, 0)) {
            return false;
        }
        e.area = std::move(polygon);
    }
    if (!read_points(in, e.points)) {
        return false;
    }
    const auto widths = read_count(in, 4);
    if (!widths) {
        return false;
    }
    e.widths.resize(*widths);
    for (float& w : e.widths) {
        const auto v = in.f32();
        if (!v) {
            return false;
        }
        w = *v;
    }
    const auto mode = in.u32();
    auto reference = mode ? read_text(in) : std::nullopt;
    const auto choices = reference ? read_count(in, 8) : std::nullopt;
    if (!reference || !choices) {
        return false;
    }
    e.path_mode = *mode;
    e.reference = std::move(*reference);
    e.spawns.resize(*choices);
    for (model::MapSpawnChoice& c : e.spawns) {
        auto prototype = read_text(in);
        const auto weight = prototype ? in.f32() : std::nullopt;
        if (!weight) {
            return false;
        }
        c.prototype = std::move(*prototype);
        c.weight = *weight;
    }
    const auto spawn_kind = in.u32();
    const auto interval = in.f32(), limit = in.f32(), speed = in.f32();
    const auto active = in.u8();
    if (!spawn_kind || !interval || !limit || !speed || !active) {
        return false;
    }
    e.spawn = {*spawn_kind, *interval, *limit, *speed, *active};
    if (!(flag = in.u8())) {
        return false;
    }
    if (*flag) {
        model::Mesh mesh;
        if (!read_mesh(in, mesh)) {
            return false;
        }
        e.mesh = std::move(mesh);
    }
    if (!(flag = in.u8())) {
        return false;
    }
    if (*flag) {
        model::MapWaitingPoint w;
        const auto radius = read_vec(in, w.direction) && read_vec(in, w.centre) ? in.f32() : std::nullopt;
        const auto type = radius ? in.u8() : std::nullopt;
        const auto click_radius = type ? in.f32() : std::nullopt;
        const auto waiting_active = click_radius ? in.u8() : std::nullopt;
        if (!waiting_active) {
            return false;
        }
        w.radius = *radius;
        w.type = *type;
        w.click_radius = *click_radius;
        w.active = *waiting_active != 0;
        e.waiting = w;
    }
    return read_node(in, e.extra, 0);
}

std::size_t entity_bytes(const model::MapEntity& e) {
    std::size_t n = sizeof(e) + e.name.capacity() + e.reference.capacity() + e.points.capacity() * 12 +
                    e.widths.capacity() * 4 + node_bytes(e.extra) - sizeof(e.extra);
    if (e.area) {
        n += e.area->points.capacity() * 12 + node_bytes(e.area->extra);
    }
    for (const model::MapSpawnChoice& c : e.spawns) {
        n += sizeof(c) + c.prototype.capacity();
    }
    if (e.mesh) {
        n += e.mesh->vertices.capacity() * sizeof(model::MeshVertex) +
             e.mesh->triangles.capacity() * sizeof(model::MeshTriangle) + e.mesh->vertex_colors.capacity() * 4 +
             e.mesh->materials.capacity() * sizeof(model::MeshMaterial);
    }
    return n;
}

// --- Commands ----------------------------------------------------------------------------------

// The whole list of placed objects is one part: a map has no files yet, and a name for every object
// would cost more than the edit.
constexpr const char* kObjects = "objects";

class MapCommand : public CommandOf<MapDocument> {
  public:
    explicit MapCommand(std::string label) : label_(std::move(label)) {}
    std::string label() const override { return label_; }
    void parts(std::vector<std::string>& out) const override { out.emplace_back(kObjects); }

  protected:
    std::string label_;
};

class AddObjects final : public MapCommand {
  public:
    AddObjects(std::vector<ObjectState> objects, std::string label)
        : MapCommand(std::move(label)), objects_(std::move(objects)) {}

    std::string_view type() const override { return "map.add"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this);
        for (const ObjectState& s : objects_) {
            n += sizeof(s) + record_bytes(s.object) - sizeof(s.object);
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(objects_.size()));
        for (const ObjectState& s : objects_) {
            write_object_state(out, s);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        std::vector<ElementId> ids;
        ids.reserve(objects_.size());
        for (const ObjectState& s : objects_) {
            d.put(s);
            ids.push_back(s.id);
        }
        d.selection().assign(std::move(ids));
    }
    void revert_in(MapDocument& d) override {
        std::vector<ElementId> ids;
        ids.reserve(objects_.size());
        for (const ObjectState& s : objects_) {
            d.set_removed(s.id, true);
            ids.push_back(s.id);
        }
        d.selection().remove_all(ids);
    }
    std::vector<ObjectState> objects_;
};

class RemoveObjects final : public MapCommand {
  public:
    RemoveObjects(std::vector<ElementId> ids, std::string label)
        : MapCommand(std::move(label)), ids_(std::move(ids)) {}

    std::string_view type() const override { return "map.remove"; }
    std::size_t bytes() const override { return sizeof(*this) + ids_.capacity() * sizeof(ElementId); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(ids_.size()));
        for (const ElementId id : ids_) {
            out.u64(id.value);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const ElementId id : ids_) {
            d.set_removed(id, true);
        }
        d.selection().remove_all(ids_);
    }
    void revert_in(MapDocument& d) override {
        for (const ElementId id : ids_) {
            d.set_removed(id, false);
        }
    }
    std::vector<ElementId> ids_;
};

// --- The map's properties ------------------------------------------------------------------------

void write_polygon(ByteWriter& out, const model::MapPolygon& p) {
    write_points(out, p.points);
    out.u8(p.bounds ? 1 : 0);
    if (p.bounds) {
        write_box(out, *p.bounds);
    }
    write_node(out, p.extra);
}

bool read_polygon(ByteReader& in, model::MapPolygon& p) {
    if (!read_points(in, p.points)) {
        return false;
    }
    const auto flag = in.u8();
    if (!flag) {
        return false;
    }
    if (*flag) {
        Aabb box;
        if (!read_box(in, box)) {
            return false;
        }
        p.bounds = box;
    }
    return read_node(in, p.extra, 0);
}

void write_settings(ByteWriter& out, const MapSettings& m) {
    out.text(m.time_gradient);
    out.u8(m.start_time ? 1 : 0);
    out.u64(std::bit_cast<std::uint64_t>(m.start_time.value_or(0.0)));
    const model::MapEnvironment& e = m.environment;
    for (const float v : {e.fog_intensity, e.fog_colour.x, e.fog_colour.y, e.fog_colour.z, e.storm_intensity,
                          e.storm_speed, e.storm_flashes, e.snow, e.rain, e.lightning_flash, e.object_shadow,
                          e.terrain_shadow, e.bloom_bias, e.bloom_exponent, e.bloom_scale, e.bloom_offset,
                          e.current_min, e.current_max}) {
        out.f32(v);
    }
    // Old journals have just the bloom bit. Bit 1 adds a current direction.
    const bool direction = e.current_direction != Vec3{};
    out.u8(static_cast<std::uint8_t>((e.bloom ? 1 : 0) | (direction ? 2 : 0)));
    out.u32(e.bloom_passes);
    if (direction) {
        out.f32(e.current_direction.x);
        out.f32(e.current_direction.y);
        out.f32(e.current_direction.z);
    }
    out.u32(static_cast<std::uint32_t>(m.boundaries.size()));
    for (const model::MapPolygon& p : m.boundaries) {
        write_polygon(out, p);
    }
    out.f32(m.scoring.budget);
    out.u32(static_cast<std::uint32_t>(m.scoring.rows.size()));
    for (const model::MapScoreRow& r : m.scoring.rows) {
        out.text(r.name);
        out.f32(r.points);
    }
    out.u32(static_cast<std::uint32_t>(m.conditions.size()));
    for (const model::MapCondition& c : m.conditions) {
        out.u8(static_cast<std::uint8_t>((c.positive ? 1 : 0) | (c.objective ? 2 : 0)));
        out.text(c.counter);
        out.text(c.comparison);
        out.f32(c.value);
        out.text(c.text);
    }
}

bool read_settings(ByteReader& in, MapSettings& m) {
    auto gradient = read_text(in);
    const auto has_start = in.u8();
    const auto start = in.u64();
    if (!gradient || !has_start || !start) {
        return false;
    }
    m.time_gradient = std::move(*gradient);
    m.start_time.reset();
    if (*has_start) {
        m.start_time = std::bit_cast<double>(*start);
    }
    model::MapEnvironment& e = m.environment;
    for (float* v : {&e.fog_intensity, &e.fog_colour.x, &e.fog_colour.y, &e.fog_colour.z, &e.storm_intensity,
                     &e.storm_speed, &e.storm_flashes, &e.snow, &e.rain, &e.lightning_flash, &e.object_shadow,
                     &e.terrain_shadow, &e.bloom_bias, &e.bloom_exponent, &e.bloom_scale, &e.bloom_offset,
                     &e.current_min, &e.current_max}) {
        const auto f = in.f32();
        if (!f) {
            return false;
        }
        *v = *f;
    }
    const auto bloom = in.u8();
    const auto passes = in.u32();
    if (!bloom || !passes) {
        return false;
    }
    e.bloom = (*bloom & 1) != 0;
    e.bloom_passes = *passes;
    if (*bloom & 2) {
        const auto x = in.f32(), y = in.f32(), z = in.f32();
        if (!x || !y || !z) return false;
        e.current_direction = {*x, *y, *z};
    }
    const auto polygons = read_count(in, 16);
    if (!polygons) {
        return false;
    }
    m.boundaries.assign(*polygons, {});
    for (model::MapPolygon& p : m.boundaries) {
        if (!read_polygon(in, p)) {
            return false;
        }
    }
    const auto budget = in.f32();
    const auto rows = budget ? read_count(in, 8) : std::nullopt;
    if (!rows) {
        return false;
    }
    m.scoring.budget = *budget;
    m.scoring.rows.assign(*rows, {});
    for (model::MapScoreRow& r : m.scoring.rows) {
        auto name = read_text(in);
        const auto points = name ? in.f32() : std::nullopt;
        if (!points) {
            return false;
        }
        r = {std::move(*name), *points};
    }
    const auto conditions = read_count(in, 17);
    if (!conditions) {
        return false;
    }
    m.conditions.assign(*conditions, {});
    for (model::MapCondition& c : m.conditions) {
        const auto bits = in.u8();
        auto counter = bits ? read_text(in) : std::nullopt;
        auto comparison = counter ? read_text(in) : std::nullopt;
        const auto value = comparison ? in.f32() : std::nullopt;
        auto text = value ? read_text(in) : std::nullopt;
        if (!text) {
            return false;
        }
        c = {(*bits & 1) != 0, std::move(*counter), std::move(*comparison), *value, (*bits & 2) != 0, std::move(*text)};
    }
    return true;
}

// --- The header: entry points and cameras -------------------------------------------------------

void write_camera(ByteWriter& out, const model::MapCameraView& c) {
    out.text(c.name);
    write_vec(out, c.position);
    out.f32(c.yaw);
    out.f32(c.pitch);
    out.f32(c.roll);
}

bool read_camera(ByteReader& in, model::MapCameraView& c) {
    auto name = read_text(in);
    if (!name || !read_vec(in, c.position)) {
        return false;
    }
    const auto yaw = in.f32(), pitch = in.f32(), roll = in.f32();
    if (!yaw || !pitch || !roll) {
        return false;
    }
    c.name = std::move(*name);
    c.yaw = *yaw;
    c.pitch = *pitch;
    c.roll = *roll;
    return true;
}

void write_header(ByteWriter& out, const HeaderState& h) {
    out.u32(static_cast<std::uint32_t>(h.entry_points.size()));
    for (const model::MapEntryPoint& p : h.entry_points) {
        write_vec(out, p.position);
        write_vec(out, p.direction);
        out.f32(p.distance);
        out.u32(p.kind);
    }
    out.u32(static_cast<std::uint32_t>(h.cameras.size()));
    for (const model::MapCameraView& c : h.cameras) {
        write_camera(out, c);
    }
    out.u8(h.start ? 1 : 0);
    if (h.start) {
        write_camera(out, *h.start);
    }
}

bool read_header(ByteReader& in, HeaderState& h) {
    const auto entries = read_count(in, 36);
    if (!entries) {
        return false;
    }
    h.entry_points.resize(*entries);
    for (model::MapEntryPoint& p : h.entry_points) {
        if (!read_vec(in, p.position) || !read_vec(in, p.direction)) {
            return false;
        }
        const auto d = in.f32();
        const auto kind = in.u32();
        if (!d || !kind) {
            return false;
        }
        p.distance = *d;
        p.kind = *kind;
    }
    const auto cameras = read_count(in, 28);
    if (!cameras) {
        return false;
    }
    h.cameras.resize(*cameras);
    for (model::MapCameraView& c : h.cameras) {
        if (!read_camera(in, c)) {
            return false;
        }
    }
    const auto has_start = in.u8();
    if (!has_start) {
        return false;
    }
    h.start.reset();
    if (*has_start) {
        model::MapCameraView c;
        if (!read_camera(in, c)) {
            return false;
        }
        h.start = std::move(c);
    }
    return true;
}

// Old and new values of some objects, mergeable within one gesture.
template <class Change> class ChangeCommand : public MapCommand {
  public:
    ChangeCommand(std::vector<Change> changes, std::string label, std::uint64_t gesture)
        : MapCommand(std::move(label)), changes_(std::move(changes)), gesture_(gesture) {}

    bool merge(const Command& next) override {
        const auto* other = dynamic_cast<const ChangeCommand*>(&next);
        if (!other || gesture_ == 0 || other->gesture_ != gesture_ ||
            other->changes_.size() != changes_.size()) {
            return false;
        }
        for (std::size_t i = 0; i < changes_.size(); ++i) {
            if (changes_[i].id != other->changes_[i].id) {
                return false;
            }
        }
        for (std::size_t i = 0; i < changes_.size(); ++i) {
            changes_[i].after = other->changes_[i].after;
        }
        return true;
    }

  protected:
    std::vector<Change> changes_;
    std::uint64_t gesture_;
};

class SetPlacements final : public ChangeCommand<PlacementChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.place"; }
    std::size_t bytes() const override {
        return sizeof(*this) + changes_.capacity() * sizeof(PlacementChange);
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const PlacementChange& c : changes_) {
            out.u64(c.id.value);
            write_placement(out, c.before);
            write_placement(out, c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const PlacementChange& c : changes_) {
            d.set_placement(c.id, c.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const PlacementChange& c : changes_) {
            d.set_placement(c.id, c.before);
        }
    }
};

class SetFlags final : public MapCommand {
  public:
    SetFlags(std::vector<FlagChange> changes, std::string label)
        : MapCommand(std::move(label)), changes_(std::move(changes)) {}
    std::string_view type() const override { return "map.flags"; }
    std::size_t bytes() const override { return sizeof(*this) + changes_.capacity() * sizeof(FlagChange); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const FlagChange& c : changes_) {
            out.u64(c.id.value);
            out.u8(static_cast<std::uint8_t>((c.hidden_before ? 1 : 0) | (c.locked_before ? 2 : 0) |
                                             (c.hidden ? 4 : 0) | (c.locked ? 8 : 0)));
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const FlagChange& c : changes_) {
            d.set_flags(c.id, c.hidden, c.locked);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const FlagChange& c : changes_) {
            d.set_flags(c.id, c.hidden_before, c.locked_before);
        }
    }
    std::vector<FlagChange> changes_;
};

class SetGroups final : public MapCommand {
  public:
    SetGroups(std::vector<GroupChange> changes, std::string label)
        : MapCommand(std::move(label)), changes_(std::move(changes)) {}
    std::string_view type() const override { return "map.group"; }
    std::size_t bytes() const override { return sizeof(*this) + changes_.capacity() * sizeof(GroupChange); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const GroupChange& c : changes_) {
            out.u64(c.id.value);
            out.u64(c.before);
            out.u64(c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const GroupChange& c : changes_) {
            d.set_group(c.id, c.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const GroupChange& c : changes_) {
            d.set_group(c.id, c.before);
        }
    }
    std::vector<GroupChange> changes_;
};

class SetObjects final : public ChangeCommand<ObjectChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.set"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this) + changes_.capacity() * sizeof(ObjectChange);
        for (const ObjectChange& c : changes_) {
            n += record_bytes(c.before) + record_bytes(c.after) - 2 * sizeof(model::MapObject);
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const ObjectChange& c : changes_) {
            out.u64(c.id.value);
            write_record(out, c.before);
            write_record(out, c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const ObjectChange& c : changes_) {
            d.set_object(c.id, c.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const ObjectChange& c : changes_) {
            d.set_object(c.id, c.before);
        }
    }
};

class AddEntities final : public MapCommand {
  public:
    AddEntities(std::vector<EntityState> entities, std::string label)
        : MapCommand(std::move(label)), entities_(std::move(entities)) {}

    std::string_view type() const override { return "map.add_entities"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this);
        for (const EntityState& s : entities_) {
            n += sizeof(s) + entity_bytes(s.entity) - sizeof(s.entity);
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(entities_.size()));
        for (const EntityState& s : entities_) {
            write_entity_state(out, s);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        std::vector<ElementId> ids;
        for (const EntityState& s : entities_) {
            d.put_entity(s);
            ids.push_back(s.id);
        }
        d.selection().assign(std::move(ids));
    }
    void revert_in(MapDocument& d) override {
        std::vector<ElementId> ids;
        for (const EntityState& s : entities_) {
            d.set_removed(s.id, true);
            ids.push_back(s.id);
        }
        d.selection().remove_all(ids);
    }
    std::vector<EntityState> entities_;
};

class SetEntities final : public ChangeCommand<EntityChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.set_entities"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this) + changes_.capacity() * sizeof(EntityChange);
        for (const EntityChange& c : changes_) {
            n += entity_bytes(c.before) + entity_bytes(c.after) - 2 * sizeof(model::MapEntity);
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (const EntityChange& c : changes_) {
            out.u64(c.id.value);
            write_entity(out, c.before);
            write_entity(out, c.after);
        }
    }

  private:
    void apply_to(MapDocument& d) override {
        for (const EntityChange& c : changes_) {
            d.put_entity({c.id, c.after});
        }
    }
    void revert_in(MapDocument& d) override {
        for (const EntityChange& c : changes_) {
            d.put_entity({c.id, c.before});
        }
    }
};

class SetHeader final : public ChangeCommand<HeaderChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.set_header"; }
    std::size_t bytes() const override {
        const HeaderChange& c = changes_[0];
        return sizeof(*this) + sizeof(HeaderChange) +
               (c.before.entry_points.size() + c.after.entry_points.size()) * sizeof(model::MapEntryPoint) +
               (c.before.cameras.size() + c.after.cameras.size() + 2) * sizeof(model::MapCameraView);
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        write_header(out, changes_[0].before);
        write_header(out, changes_[0].after);
    }

  private:
    void apply_to(MapDocument& d) override { d.set_header(changes_[0].after); }
    void revert_in(MapDocument& d) override { d.set_header(changes_[0].before); }
};

class SetSettings final : public ChangeCommand<SettingsChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.set_settings"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this) + sizeof(SettingsChange);
        for (const SettingsChange& c : changes_) {
            for (const MapSettings* m : {&c.before, &c.after}) {
                n += (m->conditions.size() + m->scoring.rows.size() + m->boundaries.size()) * 96 + m->time_gradient.size();
                for (const model::MapPolygon& p : m->boundaries) {
                    n += p.points.size() * sizeof(Vec3);
                }
            }
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        write_settings(out, changes_[0].before);
        write_settings(out, changes_[0].after);
    }

  private:
    void apply_to(MapDocument& d) override { d.set_settings(changes_[0].after); }
    void revert_in(MapDocument& d) override { d.set_settings(changes_[0].before); }
};

void write_roads(ByteWriter& out, const model::RoadNetwork& roads) {
    codec::native::Table table;
    codec::native::put_roads(table, roads);
    const Bytes data = codec::native::write_table_binary(table);
    out.u32(static_cast<std::uint32_t>(data.size()));
    out.bytes(data);
}

bool read_roads(ByteReader& in, model::RoadNetwork& roads) {
    const auto n = in.u32();
    const auto data = n && *n <= in.remaining() ? in.bytes(*n) : std::nullopt;
    if (!data) {
        return false;
    }
    const auto table = codec::native::read_table_binary(*data);
    auto read = table ? codec::native::roads_from(*table) : Result<model::RoadNetwork>(make_error("no table"));
    if (!read) {
        return false;
    }
    roads = std::move(*read);
    return true;
}

class SetRoads final : public ChangeCommand<RoadsChange> {
  public:
    using ChangeCommand::ChangeCommand;
    std::string_view type() const override { return "map.set_roads"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this) + sizeof(RoadsChange);
        for (const model::RoadNetwork* r : {&changes_[0].before, &changes_[0].after}) {
            n += r->nodes.size() * sizeof(model::RoadNode) + r->segments.size() * sizeof(model::RoadSegment);
            for (const auto& s : r->segments) {
                n += s.lanes.size() * sizeof(model::RoadLane) + s.signs.size() * sizeof(model::RoadSign);
            }
        }
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u64(gesture_);
        write_roads(out, changes_[0].before);
        write_roads(out, changes_[0].after);
    }

  private:
    void apply_to(MapDocument& d) override { d.set_roads(changes_[0].after); }
    void revert_in(MapDocument& d) override { d.set_roads(changes_[0].before); }
};

class SetHeights final : public MapCommand {
  public:
    SetHeights(std::vector<Elevation> changes, std::string label)
        : MapCommand(std::move(label)), changes_(std::move(changes)) {}
    std::string_view type() const override { return "map.heights"; }
    std::size_t bytes() const override { return sizeof(*this) + changes_.capacity() * sizeof(Elevation); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(changes_.size()));
        for (auto c : changes_) {
            out.u32(c.index);
            out.f32(c.before);
            out.f32(c.after);
        }
    }
    void apply_to(MapDocument& d) override {
        for (auto c : changes_) d.set_height(c.index, c.after);
    }
    void revert_in(MapDocument& d) override {
        for (auto c : changes_) d.set_height(c.index, c.before);
    }
  private:
    std::vector<Elevation> changes_;
};

std::unique_ptr<Command> load_heights(ByteReader& in) {
    auto label = read_text(in);
    auto n = in.u32();
    if (!label || !n || *n > 4097u * 4097u || *n > in.remaining() / 12) return {};
    std::vector<Elevation> changes;
    for (std::uint32_t i = 0; i < *n; ++i) {
        auto index = in.u32();
        auto a = in.f32(), b = in.f32();
        if (!index || !a || !b || !std::isfinite(*a) || !std::isfinite(*b) ||
            *index >= 4097u * 4097u || *b < kMinHeight || *b > kMaxHeight ||
            std::round(*b * kHeightStepsPerUnit) != *b * kHeightStepsPerUnit) return {};
        changes.push_back({*index, *a, *b});
    }
    return std::make_unique<SetHeights>(std::move(changes), std::move(*label));
}

// Painted ground: the list of layers and the tiles that changed.
class SetPaint final : public MapCommand {
  public:
    SetPaint(PaintChange change, std::string label) : MapCommand(std::move(label)), change_(std::move(change)) {}
    std::string_view type() const override { return "map.paint"; }
    std::size_t bytes() const override {
        std::size_t n = sizeof(*this);
        for (const auto* layers : {&change_.before, &change_.after}) {
            for (const auto& l : *layers) n += sizeof(l) + l.second.size();
        }
        for (const auto& t : change_.tiles) n += sizeof(t) + t.before.size() + t.after.size();
        return n;
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        for (const auto* layers : {&change_.before, &change_.after}) {
            out.u32(static_cast<std::uint32_t>(layers->size()));
            for (const auto& [id, material] : *layers) {
                out.u32(id);
                out.text(material);
            }
        }
        out.u32(static_cast<std::uint32_t>(change_.tiles.size()));
        for (const auto& t : change_.tiles) {
            out.u32(t.layer);
            out.u32(static_cast<std::uint32_t>(t.chunk.first));
            out.u32(static_cast<std::uint32_t>(t.chunk.second));
            for (const auto* tile : {&t.before, &t.after}) {
                out.u8(tile->empty() ? 0 : 1);
                out.bytes(*tile);
            }
        }
    }

  private:
    // The tiles of a layer that goes are taken out while it is there, those of a new one put in after.
    void apply_to(MapDocument& d) override {
        for (const auto& t : change_.tiles) {
            if (t.after.empty()) d.set_paint_tile(t.layer, t.chunk, {});
        }
        d.set_paint_layers(change_.after);
        for (const auto& t : change_.tiles) {
            if (!t.after.empty()) d.set_paint_tile(t.layer, t.chunk, t.after);
        }
    }
    void revert_in(MapDocument& d) override {
        for (const auto& t : change_.tiles) {
            if (t.before.empty()) d.set_paint_tile(t.layer, t.chunk, {});
        }
        d.set_paint_layers(change_.before);
        for (const auto& t : change_.tiles) {
            if (!t.before.empty()) d.set_paint_tile(t.layer, t.chunk, t.before);
        }
    }
    PaintChange change_;
};

std::unique_ptr<Command> load_paint(ByteReader& in) {
    auto label = read_text(in);
    if (!label) return {};
    PaintChange change;
    for (auto* layers : {&change.before, &change.after}) {
        const auto n = in.u32();
        if (!n || *n > model::kMaxPaintLayers) return {};
        for (std::uint32_t i = 0; i < *n; ++i) {
            const auto id = in.u32();
            auto material = id ? read_text(in) : std::nullopt;
            if (!material) return {};
            layers->emplace_back(*id, std::move(*material));
        }
    }
    const auto n = in.u32();
    if (!n || *n > in.remaining() / 14) return {};
    for (std::uint32_t i = 0; i < *n; ++i) {
        const auto layer = in.u32(), x = in.u32(), y = in.u32();
        if (!layer || !x || !y) return {};
        PaintChange::Tile t{*layer, {static_cast<std::int32_t>(*x), static_cast<std::int32_t>(*y)}, {}, {}};
        if (std::abs(std::int64_t{t.chunk.first}) > model::kMaxPaintChunk ||
            std::abs(std::int64_t{t.chunk.second}) > model::kMaxPaintChunk) return {};
        for (auto* tile : {&t.before, &t.after}) {
            const auto there = in.u8();
            if (!there || *there > 1) return {};
            if (*there) {
                const auto weights = in.bytes(model::kPaintSamples);
                if (!weights) return {};
                tile->assign(weights->begin(), weights->end());
            }
        }
        change.tiles.push_back(std::move(t));
    }
    return std::make_unique<SetPaint>(std::move(change), std::move(*label));
}

// The map picture, a PNG: before and after.
class SetPicture final : public MapCommand {
  public:
    SetPicture(Bytes before, Bytes after, std::string label)
        : MapCommand(std::move(label)), before_(std::move(before)), after_(std::move(after)) {}
    std::string_view type() const override { return "map.set_picture"; }
    std::size_t bytes() const override { return sizeof(*this) + before_.size() + after_.size(); }
    void write(ByteWriter& out) const override {
        out.text(label_);
        out.u32(static_cast<std::uint32_t>(before_.size()));
        out.bytes(before_);
        out.u32(static_cast<std::uint32_t>(after_.size()));
        out.bytes(after_);
    }

  private:
    void apply_to(MapDocument& d) override { d.set_picture(after_); }
    void revert_in(MapDocument& d) override { d.set_picture(before_); }
    Bytes before_, after_;
};

class SetMaterialSlots final : public MapCommand {
  public:
    SetMaterialSlots(std::filesystem::path file, std::string model, std::optional<std::string> before,
                     std::optional<std::string> after, std::string label)
        : MapCommand(std::move(label)), file_(std::move(file)), model_(std::move(model)),
          before_(std::move(before)), after_(std::move(after)) {}
    std::string_view type() const override { return "map.slots"; }
    // Its own file, written at once: the map is not changed.
    void parts(std::vector<std::string>&) const override {}
    std::size_t bytes() const override {
        return sizeof(*this) + model_.size() + (before_ ? before_->size() : 0) + (after_ ? after_->size() : 0);
    }
    void write(ByteWriter& out) const override {
        out.text(label_);
        const std::u8string file = file_.u8string();
        out.text(std::string(file.begin(), file.end()));
        out.text(model_);
        for (const auto* text : {&before_, &after_}) {
            out.u8(*text ? 1 : 0);
            out.text(*text ? std::string_view(**text) : std::string_view());
        }
    }

  private:
    void apply_to(MapDocument& d) override { put(d, after_); }
    void revert_in(MapDocument& d) override { put(d, before_); }
    void put(MapDocument& d, const std::optional<std::string>& text) {
        // A failure leaves the file as it was; the view then shows that.
        static_cast<void>(write_slot_file(file_, text));
        d.touch_material_slots(model_);
    }
    std::filesystem::path file_;
    std::string model_;
    std::optional<std::string> before_, after_;
};

// --- Loaders -----------------------------------------------------------------------------------

std::unique_ptr<Command> load_slots(ByteReader& in) {
    auto label = read_text(in);
    const auto file = label ? read_text(in) : std::nullopt;
    auto model = file ? read_text(in) : std::nullopt;
    if (!model) {
        return nullptr;
    }
    std::optional<std::string> texts[2];
    for (auto& text : texts) {
        const auto there = in.u8();
        auto value = there ? read_text(in) : std::nullopt;
        if (!value) {
            return nullptr;
        }
        if (*there != 0) {
            text = std::move(*value);
        }
    }
    const std::filesystem::path path(std::u8string(file->begin(), file->end()));
    // A damaged journal must not write anywhere else.
    if (!path.filename().u8string().ends_with(u8".materials.toml")) {
        return nullptr;
    }
    return set_material_slots(path, std::move(*model), std::move(texts[0]), std::move(texts[1]),
                              std::move(*label));
}

std::unique_ptr<Command> load_add(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 32) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<ObjectState> objects;
    for (std::uint32_t i = 0; i < *n; ++i) {
        auto s = read_object_state(in);
        if (!s) {
            return nullptr;
        }
        objects.push_back(std::move(*s));
    }
    return add_objects(std::move(objects), std::move(*label));
}

std::unique_ptr<Command> load_remove(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 8) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<ElementId> ids;
    for (std::uint32_t i = 0; i < *n; ++i) {
        const auto id = in.u64();
        if (!id) {
            return nullptr;
        }
        ids.push_back({*id});
    }
    return remove_objects(std::move(ids), std::move(*label));
}

std::unique_ptr<Command> load_placements(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = in.u64();
    const auto n = label && gesture ? read_count(in, 8 + 2 * 84) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<PlacementChange> changes(*n);
    for (PlacementChange& c : changes) {
        const auto id = in.u64();
        if (!id || !read_placement(in, c.before) || !read_placement(in, c.after)) {
            return nullptr;
        }
        c.id = {*id};
    }
    return set_placements(std::move(changes), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_flags(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 9) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<FlagChange> changes(*n);
    for (FlagChange& c : changes) {
        const auto id = in.u64();
        const auto bits = in.u8();
        if (!id || !bits) {
            return nullptr;
        }
        c = {{*id}, (*bits & 1) != 0, (*bits & 2) != 0, (*bits & 4) != 0, (*bits & 8) != 0};
    }
    return set_flags(std::move(changes), std::move(*label));
}

std::unique_ptr<Command> load_groups(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 24) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<GroupChange> changes(*n);
    for (GroupChange& c : changes) {
        const auto id = in.u64(), before = in.u64(), after = in.u64();
        if (!id || !before || !after) {
            return nullptr;
        }
        c = {{*id}, *before, *after};
    }
    return set_groups(std::move(changes), std::move(*label));
}

std::unique_ptr<Command> load_objects(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = in.u64();
    const auto n = label && gesture ? read_count(in, 32) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<ObjectChange> changes(*n);
    for (ObjectChange& c : changes) {
        const auto id = in.u64();
        if (!id || !read_record(in, c.before) || !read_record(in, c.after)) {
            return nullptr;
        }
        c.id = {*id};
    }
    return set_objects(std::move(changes), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_add_entities(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? read_count(in, 32) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<EntityState> entities;
    for (std::uint32_t i = 0; i < *n; ++i) {
        auto s = read_entity_state(in);
        if (!s) {
            return nullptr;
        }
        entities.push_back(std::move(*s));
    }
    return add_entities(std::move(entities), std::move(*label));
}

std::unique_ptr<Command> load_set_entities(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = in.u64();
    const auto n = label && gesture ? read_count(in, 32) : std::nullopt;
    if (!n) {
        return nullptr;
    }
    std::vector<EntityChange> changes(*n);
    for (EntityChange& c : changes) {
        const auto id = in.u64();
        if (!id || !read_entity(in, c.before) || !read_entity(in, c.after)) {
            return nullptr;
        }
        c.id = {*id};
    }
    return set_entities(std::move(changes), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_set_header(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = label ? in.u64() : std::nullopt;
    HeaderChange change;
    if (!gesture || !read_header(in, change.before) || !read_header(in, change.after)) {
        return nullptr;
    }
    return set_header(std::move(change.before), std::move(change.after), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_set_settings(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = label ? in.u64() : std::nullopt;
    SettingsChange change;
    if (!gesture || !read_settings(in, change.before) || !read_settings(in, change.after)) {
        return nullptr;
    }
    return set_settings(std::move(change.before), std::move(change.after), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_set_roads(ByteReader& in) {
    auto label = read_text(in);
    const auto gesture = label ? in.u64() : std::nullopt;
    RoadsChange change;
    if (!gesture || !read_roads(in, change.before) || !read_roads(in, change.after)) {
        return nullptr;
    }
    return set_roads(std::move(change.before), std::move(change.after), std::move(*label), *gesture);
}

std::unique_ptr<Command> load_set_picture(ByteReader& in) {
    auto label = read_text(in);
    const auto n = label ? in.u32() : std::nullopt;
    const auto before = n && *n <= in.remaining() ? in.bytes(*n) : std::nullopt;
    const auto m = before ? in.u32() : std::nullopt;
    const auto after = m && *m <= in.remaining() ? in.bytes(*m) : std::nullopt;
    if (!after) {
        return nullptr;
    }
    return set_picture(Bytes(before->begin(), before->end()), Bytes(after->begin(), after->end()), std::move(*label));
}

} // namespace

void write_object_state(ByteWriter& out, const ObjectState& state) {
    out.u64(state.id.value);
    write_record(out, state.object);
    write_vec(out, state.scale);
    out.u64(state.group);
    out.u8(static_cast<std::uint8_t>((state.hidden ? 1 : 0) | (state.locked ? 2 : 0)));
}

std::optional<ObjectState> read_object_state(ByteReader& in) {
    ObjectState s;
    const auto id = in.u64();
    if (!id || !*id || !read_record(in, s.object) || !read_vec(in, s.scale)) {
        return std::nullopt;
    }
    const auto group = in.u64();
    const auto bits = in.u8();
    if (!group || !bits) {
        return std::nullopt;
    }
    s.id = {*id};
    s.group = *group;
    s.hidden = (*bits & 1) != 0;
    s.locked = (*bits & 2) != 0;
    return s;
}

void write_entity_state(ByteWriter& out, const EntityState& state) {
    out.u64(state.id.value);
    write_entity(out, state.entity);
}

std::optional<EntityState> read_entity_state(ByteReader& in) {
    EntityState s;
    const auto id = in.u64();
    if (!id || !*id || !read_entity(in, s.entity)) {
        return std::nullopt;
    }
    s.id = {*id};
    return s;
}

std::unique_ptr<Command> add_entities(std::vector<EntityState> entities, std::string label) {
    return std::make_unique<AddEntities>(std::move(entities), std::move(label));
}

std::unique_ptr<Command> set_entities(std::vector<EntityChange> changes, std::string label,
                                      std::uint64_t gesture) {
    return std::make_unique<SetEntities>(std::move(changes), std::move(label), gesture);
}

std::unique_ptr<Command> set_header(HeaderState before, HeaderState after, std::string label,
                                    std::uint64_t gesture) {
    // One change with a fixed id, so that two in one gesture merge.
    std::vector<HeaderChange> changes{{ElementId{1}, std::move(before), std::move(after)}};
    return std::make_unique<SetHeader>(std::move(changes), std::move(label), gesture);
}

std::unique_ptr<Command> set_settings(MapSettings before, MapSettings after, std::string label,
                                      std::uint64_t gesture) {
    std::vector<SettingsChange> changes{{ElementId{1}, std::move(before), std::move(after)}};
    return std::make_unique<SetSettings>(std::move(changes), std::move(label), gesture);
}

std::unique_ptr<Command> set_roads(model::RoadNetwork before, model::RoadNetwork after, std::string label,
                                   std::uint64_t gesture) {
    std::vector<RoadsChange> changes{{ElementId{1}, std::move(before), std::move(after)}};
    return std::make_unique<SetRoads>(std::move(changes), std::move(label), gesture);
}

std::unique_ptr<Command> set_paint(PaintChange change, std::string label) {
    return std::make_unique<SetPaint>(std::move(change), std::move(label));
}

std::unique_ptr<Command> set_picture(Bytes before, Bytes after, std::string label) {
    return std::make_unique<SetPicture>(std::move(before), std::move(after), std::move(label));
}

std::unique_ptr<Command> add_objects(std::vector<ObjectState> objects, std::string label) {
    return std::make_unique<AddObjects>(std::move(objects), std::move(label));
}

std::unique_ptr<Command> remove_objects(std::vector<ElementId> ids, std::string label) {
    return std::make_unique<RemoveObjects>(std::move(ids), std::move(label));
}

std::unique_ptr<Command> set_placements(std::vector<PlacementChange> changes, std::string label,
                                        std::uint64_t gesture) {
    return std::make_unique<SetPlacements>(std::move(changes), std::move(label), gesture);
}

std::unique_ptr<Command> set_flags(std::vector<FlagChange> changes, std::string label) {
    return std::make_unique<SetFlags>(std::move(changes), std::move(label));
}

std::unique_ptr<Command> set_groups(std::vector<GroupChange> changes, std::string label) {
    return std::make_unique<SetGroups>(std::move(changes), std::move(label));
}

std::unique_ptr<Command> set_objects(std::vector<ObjectChange> changes, std::string label,
                                     std::uint64_t gesture) {
    return std::make_unique<SetObjects>(std::move(changes), std::move(label), gesture);
}

Result<void> write_slot_file(const std::filesystem::path& file, const std::optional<std::string>& text) {
    std::error_code error;
    if (!text) {
        std::filesystem::remove(file, error);
        return error ? Result<void>(make_error(error.message())) : Result<void>();
    }
    std::filesystem::create_directories(file.parent_path(), error);
    return write_file_atomic(file, ByteView(reinterpret_cast<const std::uint8_t*>(text->data()), text->size()));
}

std::unique_ptr<Command> set_material_slots(std::filesystem::path file, std::string model,
                                            std::optional<std::string> before, std::optional<std::string> after,
                                            std::string label) {
    return std::make_unique<SetMaterialSlots>(std::move(file), std::move(model), std::move(before),
                                              std::move(after), std::move(label));
}

const CommandRegistry& map_commands() {
    static const CommandRegistry registry = [] {
        CommandRegistry r;
        r.add("map.add", load_add);
        r.add("map.remove", load_remove);
        r.add("map.place", load_placements);
        r.add("map.flags", load_flags);
        r.add("map.group", load_groups);
        r.add("map.set", load_objects);
        r.add("map.add_entities", load_add_entities);
        r.add("map.set_entities", load_set_entities);
        r.add("map.set_header", load_set_header);
        r.add("map.set_settings", load_set_settings);
        r.add("map.set_roads", load_set_roads);
        r.add("map.heights", load_heights);
        r.add("map.paint", load_paint);
        r.add("map.set_picture", load_set_picture);
        r.add("map.slots", load_slots);
        return r;
    }();
    return registry;
}

const CommandRegistry& MapDocument::commands() const {
    return map_commands();
}

namespace {

// How much the ground moved under a point, between the samples as between the terrain's own.
class Rise {
  public:
    Rise(const model::Heightfield& field, const std::vector<Elevation>& changes,
         const std::function<bool(const Vec3&)>& stays)
        : field_(field), stays_(stays) {
        for (const Elevation& c : changes) {
            if (c.index >= field.heights.size()) continue;
            by_[c.index] = c.after - c.before;
            const float x = field.origin.x + static_cast<float>(c.index % field.width) * field.spacing;
            const float y = field.origin.y + static_cast<float>(c.index / field.width) * field.spacing;
            low_ = {std::min(low_.x, x - field.spacing), std::min(low_.y, y - field.spacing)};
            high_ = {std::max(high_.x, x + field.spacing), std::max(high_.y, y + field.spacing)};
        }
    }
    float at(float x, float y) const {
        const float u = (x - field_.origin.x) / field_.spacing, v = (y - field_.origin.y) / field_.spacing;
        if (!(u >= 0 && v >= 0 && u <= static_cast<float>(field_.width - 1) &&
              v <= static_cast<float>(field_.height - 1))) {
            return 0;
        }
        const auto i = std::min(static_cast<unsigned>(u), field_.width - 2);
        const auto j = std::min(static_cast<unsigned>(v), field_.height - 2);
        const auto sample = [&](unsigned a, unsigned b) {
            const auto it = by_.find(b * field_.width + a);
            return it == by_.end() ? 0.0f : it->second;
        };
        const float a = u - static_cast<float>(i), b = v - static_cast<float>(j);
        return std::lerp(std::lerp(sample(i, j), sample(i + 1, j), a),
                         std::lerp(sample(i, j + 1), sample(i + 1, j + 1), a), b);
    }
    // How far a thing at `p` goes with the ground.
    float by(const Vec3& p) const {
        const float d = at(p.x, p.y);
        return d != 0 && stays_ && stays_(p) ? 0 : d;
    }
    // Raises the point with the ground; whether it moved.
    bool lift(Vec3& p) const {
        const float d = by(p);
        p.z += d;
        return d != 0;
    }
    // Whether a box over `points` reaches a changed sample.
    bool reaches(const std::vector<Vec3>& points) const {
        if (points.empty()) return false;
        Vec2 low{points[0].x, points[0].y}, high = low;
        for (const Vec3& p : points) {
            low = {std::min(low.x, p.x), std::min(low.y, p.y)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y)};
        }
        return high.x >= low_.x && low.x <= high_.x && high.y >= low_.y && low.y <= high_.y;
    }

  private:
    const model::Heightfield& field_;
    const std::function<bool(const Vec3&)>& stays_;
    std::unordered_map<std::uint32_t, float> by_;
    Vec2 low_{std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    Vec2 high_{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
};

bool follows_ground(const model::MapEntity& e) {
    return e.kind == model::MapEntityKind::DetailPolygon && e.area &&
           e.extra.get_int("oe_follow_ground") == 1;
}

// Whether follow() would change the element: asked first, so that the rest are not copied.
bool touches(const model::MapEntity& e, const Rise& rise) {
    using K = model::MapEntityKind;
    if (e.kind == K::Liquid) return false;
    if (follows_ground(e)) return rise.reaches(e.area->points);
    const auto moves = [&rise](const Vec3& p) { return rise.by(p) != 0; };
    if (std::any_of(e.points.begin(), e.points.end(), moves)) return true;
    if (e.area && std::any_of(e.area->points.begin(), e.area->points.end(), moves)) return true;
    if (!e.mesh) return false;
    if (e.kind == K::DetailPolygon) {
        return std::any_of(e.mesh->vertices.begin(), e.mesh->vertices.end(),
                           [&](const auto& v) { return moves(v.position); });
    }
    if (e.kind == K::Decal && !e.points.empty() && !e.extra.find("oe_width")) {
        return std::any_of(e.mesh->vertices.begin(), e.mesh->vertices.end(), [&](const auto& v) {
            return rise.at(e.points[0].x + v.position.x, e.points[0].y + v.position.y) != 0;
        });
    }
    return false;
}

// Moves an element with the ground; whether anything of it moved. Surfaces keep their shape: each
// vertex rises by what the ground under it did. Painted ones are draped anew.
bool follow(model::MapEntity& e, const model::MapEntity& before, const Rise& rise,
            const model::Heightfield& terrain) {
    using K = model::MapEntityKind;
    if (e.kind == K::Liquid) return false; // water stays level
    bool moved = false;
    for (Vec3& p : e.points) moved |= rise.lift(p);
    if (e.area) {
        for (Vec3& p : e.area->points) moved |= rise.lift(p);
    }
    if (e.kind == K::DetailPolygon) {
        if (follows_ground(e)) {
            snap_to_terrain(e.area->points, terrain);
            e.mesh.reset();
            const std::string texture = before.mesh && !before.mesh->materials.empty()
                                            ? before.mesh->materials[0].texture
                                            : std::string();
            finish_entity(e, terrain); // makes the mesh over the new ground
            if (e.mesh && !e.mesh->materials.empty()) e.mesh->materials[0].texture = texture;
            return !(e == before);
        }
        if (e.mesh) {
            for (auto& v : e.mesh->vertices) moved |= rise.lift(v.position);
        }
        if (!moved) return false;
        const float low = rise.at((e.bounds ? e.bounds->min.x + e.bounds->max.x : 0) / 2,
                                  (e.bounds ? e.bounds->min.y + e.bounds->max.y : 0) / 2);
        Aabb box = e.bounds.value_or(Aabb{});
        box.min.z += std::min(low, 0.0f);
        box.max.z += std::max(low, 0.0f);
        if (e.mesh && !e.mesh->vertices.empty()) {
            box = {e.mesh->vertices[0].position, e.mesh->vertices[0].position};
            for (const auto& v : e.mesh->vertices) {
                const Vec3 p = v.position;
                box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
                box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
            }
            e.mesh->bounds = box;
        }
        e.bounds = box;
        if (e.area) e.area->bounds = box;
        return true;
    }
    if (e.kind == K::Decal && e.mesh && !e.points.empty() && !e.extra.find("oe_width")) {
        const Vec3 at = e.points[0], was = before.points[0];
        for (auto& v : e.mesh->vertices) { // the mesh is local to the decal's point
            const float by = rise.at(at.x + v.position.x, at.y + v.position.y) - (at.z - was.z);
            v.position.z += by;
            moved |= by != 0;
        }
        if (moved && !e.mesh->vertices.empty()) {
            float low = e.mesh->vertices[0].position.z, high = low;
            for (const auto& v : e.mesh->vertices) {
                low = std::min(low, v.position.z);
                high = std::max(high, v.position.z);
            }
            e.mesh->bounds.min.z = low;
            e.mesh->bounds.max.z = high;
        }
    }
    if (e.waiting && !e.points.empty()) e.waiting->centre = e.points[0];
    if (moved) finish_entity(e, terrain, &before);
    return moved;
}

} // namespace

void apply_heights(MapEdit& edit, std::vector<Elevation> changes, std::string label,
                   const std::function<bool(const Vec3&)>& stays) {
    if (changes.empty()) return;
    auto& doc = edit.document();
    const auto& terrain = doc.map().terrain;
    if (terrain.width < 2 || terrain.height < 2 || terrain.spacing <= 0) return;
    const Rise rise(terrain, changes, stays);
    edit.history().begin(label);
    edit.history().push(std::make_unique<SetHeights>(std::move(changes), std::move(label)));

    // Everything that stands or lies on the changed ground goes with it: the same undo step.
    std::vector<PlacementChange> objects;
    std::vector<EntityChange> entities;
    for (const MapElement& element : doc.elements()) {
        if (element.removed) continue;
        if (const auto now = doc.placement(element.id)) {
            const float by = rise.by(now->position);
            if (by != 0) {
                Placement to = *now;
                to.position.z += by;
                to.bounds.min.z += by;
                to.bounds.max.z += by;
                objects.push_back({element.id, *now, to});
            }
        } else if (const auto* entity = doc.map_entity(element.id)) {
            if (!touches(*entity, rise)) continue;
            EntityChange change{element.id, *entity, *entity};
            if (follow(change.after, change.before, rise, terrain)) entities.push_back(std::move(change));
        }
    }
    if (!objects.empty()) edit.history().push(set_placements(std::move(objects), "Follow the ground"));
    if (!entities.empty()) edit.history().push(set_entities(std::move(entities), "Follow the ground"));
    edit.edit_header(
        [&](HeaderState& header) {
            for (auto& entry : header.entry_points) rise.lift(entry.position);
        },
        "Follow the ground");
    edit.history().end();
}

} // namespace oe::editor

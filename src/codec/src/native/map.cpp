// The native map's files. Layout: docs/formats/native-map.md.

#include "oe/codec/native/map.hpp"
#include "oe/codec/native/roads.hpp"
#include "../legacy/liquid.hpp"

#include "oe/core/parallel.hpp"

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/model/stable_id.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>
#include <set>

namespace oe::codec::native {
namespace {

using model::MapEntity;
using model::MapEntityKind;
using model::MapObject;
using model::MapObjectKind;
using model::MapPolygon;
using model::Mesh;
using model::PropertyNode;

constexpr std::uint32_t kMaxTerrainSide = 4097;
constexpr std::uint32_t kMaxFloorChunks = 128; // along each side
constexpr std::size_t kMaxFloorTiles = 4096;

constexpr const char* kRoadsFile = "network/roads.toml";
constexpr const char* kPaintFile = "paint.toml";

constexpr const char* kObjectKinds[] = {"object", "house", "vehicle", "person", "open_house"};

struct EntityFile {
    MapEntityKind kind;
    const char* name; // of its blocks
    const char* path; // empty: in the chunk's file
};
constexpr EntityFile kEntityFiles[] = {
    {MapEntityKind::Liquid, "liquid", "areas/liquids.toml"},
    {MapEntityKind::VirtualObject, "virtual_object", "areas/virtual.toml"},
    {MapEntityKind::Path, "path", "network/paths.toml"},
    {MapEntityKind::FireObject, "fire_object", "fire_objects.toml"},
    {MapEntityKind::Trigger, "trigger", "areas/triggers.toml"},
    {MapEntityKind::Street, "street", "network/streets.toml"},
    {MapEntityKind::SpawnPoint, "spawn_point", "spawns.toml"},
    {MapEntityKind::DetailPolygon, "detail_polygon", "areas/detail.toml"},
    {MapEntityKind::WaitingPoint, "waiting_point", "areas/waiting.toml"},
    {MapEntityKind::Sound, "sound", "areas/ambient.toml"},
    {MapEntityKind::Volume, "volume", "areas/volumes.toml"},
    {MapEntityKind::StoppingPoint, "stopping_point", "areas/stopping.toml"},
    {MapEntityKind::Decal, "decal", ""},
};

const EntityFile* entity_file(MapEntityKind kind) {
    for (const auto& f : kEntityFiles) {
        if (f.kind == kind) {
            return &f;
        }
    }
    return nullptr;
}

Bytes as_bytes(const std::string& text) {
    return Bytes(text.begin(), text.end());
}

// The chunk a point is in, along one axis.
std::int64_t chunk_of(double world) {
    const double c = std::floor(world / kMapChunkSize);
    return std::isfinite(c) ? static_cast<std::int64_t>(std::clamp(c, -99999.0, 99999.0)) : 0;
}

using Chunk = std::pair<std::int64_t, std::int64_t>;

std::string chunk_folder(Chunk c) {
    char text[64];
    std::snprintf(text, sizeof text, "chunks/x%03lld_y%03lld/", static_cast<long long>(c.first),
                  static_cast<long long>(c.second));
    return text;
}

// "chunks/x000_y-01/height.png" -> the chunk and "height.png".
std::optional<std::pair<Chunk, std::string_view>> chunk_path(std::string_view path) {
    if (!path.starts_with("chunks/x")) {
        return std::nullopt;
    }
    Chunk c;
    const char* at = path.data() + 8;
    const char* end = path.data() + path.size();
    auto x = std::from_chars(at, end, c.first);
    if (x.ec != std::errc() || end - x.ptr < 2 || x.ptr[0] != '_' || x.ptr[1] != 'y') {
        return std::nullopt;
    }
    auto y = std::from_chars(x.ptr + 2, end, c.second);
    if (y.ec != std::errc() || y.ptr == end || *y.ptr != '/') {
        return std::nullopt;
    }
    // Only the spelling the writer uses, so that no chunk can be there twice.
    const std::string_view name(y.ptr + 1, static_cast<std::size_t>(end - y.ptr - 1));
    if (chunk_folder(c) + std::string(name) != path) {
        return std::nullopt;
    }
    return std::pair(c, name);
}

// "paint_003.png": the weights of painted layer 3 in a chunk's folder.
std::string paint_name(std::uint32_t layer) {
    char text[32];
    std::snprintf(text, sizeof text, "paint_%03u.png", static_cast<unsigned>(layer));
    return text;
}
std::optional<std::uint32_t> paint_layer(std::string_view name) {
    if (!name.starts_with("paint_") || !name.ends_with(".png") || name.size() < 11) return std::nullopt;
    const auto digits = name.substr(6, name.size() - 10);
    std::uint32_t id = 0;
    const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), id);
    if (parsed.ec != std::errc{} || parsed.ptr != digits.data() + digits.size() || id == 0 || paint_name(id) != name) {
        return std::nullopt;
    }
    return id;
}

std::string tile_path(std::size_t i) {
    return "floor/" + floor_tile_name(i);
}

std::string mesh_path(std::uint64_t id) {
    return "meshes/" + model::id_text(id) + ".mesh";
}

// A surface's vertices and triangles are too long to be text: "OEMESH01", the counts of
// vertices, triangles and colours, then eight floats a vertex, four numbers a triangle (three
// vertices and the material) and one a colour, all little-endian.
constexpr std::string_view kMeshMagic = "OEMESH01";

void put_u32(Bytes& out, std::uint32_t v) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(v >> shift));
    }
}

Bytes mesh_data(const Mesh& mesh) {
    Bytes out(kMeshMagic.begin(), kMeshMagic.end());
    out.reserve(kMeshMagic.size() + 12 + mesh.vertices.size() * 32 + mesh.triangles.size() * 16 +
                mesh.vertex_colors.size() * 4);
    put_u32(out, static_cast<std::uint32_t>(mesh.vertices.size()));
    put_u32(out, static_cast<std::uint32_t>(mesh.triangles.size()));
    put_u32(out, static_cast<std::uint32_t>(mesh.vertex_colors.size()));
    for (const auto& v : mesh.vertices) {
        for (const float f :
             {v.position.x, v.position.y, v.position.z, v.normal.x, v.normal.y, v.normal.z, v.uv.x, v.uv.y}) {
            put_u32(out, std::bit_cast<std::uint32_t>(f));
        }
    }
    for (const auto& t : mesh.triangles) {
        for (const std::uint32_t n : {t.vertices[0], t.vertices[1], t.vertices[2], t.material}) {
            put_u32(out, n);
        }
    }
    for (const std::uint32_t c : mesh.vertex_colors) {
        put_u32(out, c);
    }
    return out;
}

bool read_mesh_data(const Bytes& data, Mesh& mesh) {
    ByteReader in{ByteView(data)};
    const auto magic = in.bytes(kMeshMagic.size());
    if (!magic || !std::equal(kMeshMagic.begin(), kMeshMagic.end(), magic->begin())) {
        return false;
    }
    const auto vertices = in.u32(), triangles = in.u32(), colors = in.u32();
    if (!vertices || !triangles || !colors ||
        std::uint64_t{*vertices} * 32 + std::uint64_t{*triangles} * 16 + std::uint64_t{*colors} * 4 !=
            data.size() - kMeshMagic.size() - 12) {
        return false;
    }
    const auto real = [&] { return std::bit_cast<float>(*in.u32()); }; // the sizes are checked
    mesh.vertices.resize(*vertices);
    for (auto& v : mesh.vertices) {
        v.position = {real(), real(), real()};
        v.normal = {real(), real(), real()};
        v.uv = {real(), real()};
    }
    mesh.triangles.resize(*triangles);
    for (auto& t : mesh.triangles) {
        t.vertices = {*in.u32(), *in.u32(), *in.u32()};
        t.material = *in.u32();
        if (t.vertices[0] >= *vertices || t.vertices[1] >= *vertices || t.vertices[2] >= *vertices) {
            return false;
        }
    }
    mesh.vertex_colors.resize(*colors);
    for (auto& c : mesh.vertex_colors) {
        c = *in.u32();
    }
    return true;
}

// --- values ---

// A float as the shortest text that gives it back, not as the double it is nearest to.
Value number(float v) {
    if (!std::isfinite(v)) {
        char bits[16];
        std::snprintf(bits, sizeof bits, "%08x", std::bit_cast<std::uint32_t>(v));
        Table t;
        t.set("bits", Value(std::string(bits)));
        return Value(std::move(t));
    }
    char text[64];
    const auto r = std::to_chars(text, text + sizeof text, v);
    double d = 0;
    std::from_chars(text, r.ptr, d);
    return Value(static_cast<float>(d) == v ? d : static_cast<double>(v));
}

Value numbers(std::initializer_list<float> values) {
    Array a;
    a.reserve(values.size());
    for (const float v : values) {
        a.push_back(number(v));
    }
    return Value(std::move(a));
}

Value value_of(Vec2 v) {
    return numbers({v.x, v.y});
}
Value value_of(Vec3 v) {
    return numbers({v.x, v.y, v.z});
}
Value value_of(const Aabb& b) {
    return numbers({b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z});
}
Value value_of(const Mat3& m) {
    return numbers(
        {m.m[0][0], m.m[0][1], m.m[0][2], m.m[1][0], m.m[1][1], m.m[1][2], m.m[2][0], m.m[2][1], m.m[2][2]});
}
Value value_of(const std::vector<Vec3>& points) {
    Array a;
    a.reserve(points.size());
    for (const Vec3& p : points) {
        a.push_back(value_of(p));
    }
    return Value(std::move(a));
}
Value value_of(const std::vector<std::string>& texts) {
    Array a;
    a.reserve(texts.size());
    for (const auto& t : texts) {
        a.push_back(Value(t));
    }
    return Value(std::move(a));
}

void put(Table& t, const char* key, Value value) {
    t.entries.emplace_back(key, std::move(value));
}
void put_text(Table& t, const char* key, const std::string& text) {
    if (!text.empty()) {
        put(t, key, Value(text));
    }
}

// --- PropertyNode ---

// A node whose properties have names of their own and nothing else is a plain table. Anything
// else keeps its parts under names that no property of a map has.
Value value_of(const PropertyNode& node);

Value property_value(const model::PropertyValue& v) {
    if (const auto* i = std::get_if<std::int32_t>(&v)) {
        return Value(static_cast<std::int64_t>(*i));
    }
    if (const auto* f = std::get_if<float>(&v)) {
        return number(*f);
    }
    return Value(std::get<std::string>(v));
}

Value value_of(const PropertyNode& node) {
    Table t;
    bool plain = node.name.empty() && node.children.empty() && node.child_groups.empty();
    std::set<std::string_view> keys;
    for (const auto& p : node.properties) {
        plain = plain && !p.key.starts_with('@') && keys.insert(p.key).second;
    }
    if (plain) {
        for (const auto& p : node.properties) {
            t.entries.emplace_back(p.key, property_value(p.value));
        }
        return Value(std::move(t));
    }
    put_text(t, "@name", node.name);
    if (!node.properties.empty()) {
        Array list;
        for (const auto& p : node.properties) {
            list.push_back(Value(Array{Value(p.key), property_value(p.value)}));
        }
        put(t, "@list", Value(std::move(list)));
    }
    if (!node.child_groups.empty()) {
        Array groups;
        for (const std::uint32_t g : node.child_groups) {
            groups.push_back(Value(static_cast<std::int64_t>(g)));
        }
        put(t, "@groups", Value(std::move(groups)));
    }
    if (!node.children.empty()) {
        Array children;
        for (const auto& child : node.children) {
            children.push_back(value_of(child));
        }
        put(t, "@children", Value(std::move(children)));
    }
    return Value(std::move(t));
}

void put_extra(Table& t, const char* key, const PropertyNode& node) {
    if (node != PropertyNode{}) {
        put(t, key, value_of(node));
    }
}

// --- reading ---

// The first thing wrong ends the read.
struct Problem {
    std::string text;
    bool ok() const { return text.empty(); }
    void set(const std::string& what) {
        if (text.empty()) {
            text = what;
        }
    }
};

std::optional<float> as_float(const Value& v) {
    if (const auto* f = std::get_if<double>(&v.data)) {
        return static_cast<float>(*f);
    }
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        return static_cast<float>(*i);
    }
    if (const auto* t = std::get_if<Table>(&v.data)) {
        const std::string bits = t->get_string("bits");
        std::uint32_t raw = 0;
        const auto r = std::from_chars(bits.data(), bits.data() + bits.size(), raw, 16);
        if (bits.size() == 8 && r.ec == std::errc() && r.ptr == bits.data() + bits.size()) {
            return std::bit_cast<float>(raw);
        }
    }
    return std::nullopt;
}

// One table being read: which keys have been taken, the rest is unknown.
class Fields {
  public:
    Fields(const Table& table, Problem& problem, std::string where)
        : table_(table), problem_(problem), where_(std::move(where)) {}

    const Value* take(std::string_view key) {
        for (std::size_t i = 0; i < table_.entries.size(); ++i) {
            if (table_.entries[i].first == key) {
                taken_.insert(i);
                return &table_.entries[i].second;
            }
        }
        return nullptr;
    }
    void wrong(std::string_view key, const char* must) {
        problem_.set(where_ + ": '" + std::string(key) + "' must be " + must);
    }
    void missing(std::string_view key) { problem_.set(where_ + ": '" + std::string(key) + "' is missing"); }

    template <class T> const T* typed(std::string_view key, const char* must) {
        const Value* v = take(key);
        if (!v) {
            return nullptr;
        }
        const T* out = std::get_if<T>(&v->data);
        if (!out) {
            wrong(key, must);
        }
        return out;
    }
    std::string text(std::string_view key) {
        const auto* s = typed<std::string>(key, "text");
        return s ? *s : std::string();
    }
    bool flag(std::string_view key) {
        const auto* b = typed<bool>(key, "true or false");
        return b && *b;
    }
    std::int64_t integer(std::string_view key, std::int64_t lo, std::int64_t hi, std::int64_t fallback = 0) {
        const auto* i = typed<std::int64_t>(key, "a whole number");
        if (!i) {
            return fallback;
        }
        if (*i < lo || *i > hi) {
            wrong(key, "within its range");
            return fallback;
        }
        return *i;
    }
    std::uint32_t u32(std::string_view key) {
        return static_cast<std::uint32_t>(integer(key, 0, std::numeric_limits<std::uint32_t>::max()));
    }
    float real(std::string_view key, float fallback = 0) {
        const Value* v = take(key);
        if (!v) {
            return fallback;
        }
        const auto f = as_float(*v);
        if (!f) {
            wrong(key, "a number");
        }
        return f.value_or(fallback);
    }
    std::uint64_t id(std::string_view key) {
        if (!take(key)) {
            return 0;
        }
        const auto parsed = model::parse_id_text(text(key));
        if (!parsed) {
            wrong(key, "an id of 13 characters");
        }
        return parsed.value_or(0);
    }
    template <std::size_t N> std::optional<std::array<float, N>> floats(std::string_view key) {
        const auto* a = typed<Array>(key, "a list of numbers");
        if (!a) {
            return std::nullopt;
        }
        std::array<float, N> out{};
        if (a->size() == N) {
            for (std::size_t i = 0; i < N; ++i) {
                const auto f = as_float((*a)[i]);
                if (!f) {
                    break;
                }
                out[i] = *f;
                if (i + 1 == N) {
                    return out;
                }
            }
        }
        wrong(key, "a list of numbers of the right length");
        return std::nullopt;
    }
    Vec2 vec2(std::string_view key) {
        const auto v = floats<2>(key).value_or(std::array<float, 2>{});
        return {v[0], v[1]};
    }
    Vec3 vec3(std::string_view key, Vec3 fallback = {}) {
        const auto v = floats<3>(key);
        return v ? Vec3{(*v)[0], (*v)[1], (*v)[2]} : fallback;
    }
    std::optional<Aabb> box(std::string_view key) {
        const auto v = floats<6>(key);
        if (!v) {
            return std::nullopt;
        }
        return Aabb{{(*v)[0], (*v)[1], (*v)[2]}, {(*v)[3], (*v)[4], (*v)[5]}};
    }
    std::vector<std::string> texts(std::string_view key) {
        std::vector<std::string> out;
        if (const auto* a = typed<Array>(key, "a list of texts")) {
            out.reserve(a->size());
            for (const Value& v : *a) {
                const auto* s = std::get_if<std::string>(&v.data);
                if (!s) {
                    wrong(key, "a list of texts");
                    break;
                }
                out.push_back(*s);
            }
        }
        return out;
    }
    std::vector<Vec3> points(std::string_view key) {
        std::vector<Vec3> out;
        if (const auto* a = typed<Array>(key, "a list of points")) {
            out.reserve(a->size());
            for (const Value& v : *a) {
                const auto* p = std::get_if<Array>(&v.data);
                const auto x = p && p->size() == 3 ? as_float((*p)[0]) : std::nullopt;
                const auto y = p && p->size() == 3 ? as_float((*p)[1]) : std::nullopt;
                const auto z = p && p->size() == 3 ? as_float((*p)[2]) : std::nullopt;
                if (!x || !y || !z) {
                    wrong(key, "a list of points");
                    break;
                }
                out.push_back({*x, *y, *z});
            }
        }
        return out;
    }
    // The tables of a list, [[key]].
    std::vector<const Table*> tables(std::string_view key) {
        std::vector<const Table*> out;
        if (const auto* a = typed<Array>(key, "a list of tables")) {
            out.reserve(a->size());
            for (const Value& v : *a) {
                const auto* t = std::get_if<Table>(&v.data);
                if (!t) {
                    wrong(key, "a list of tables");
                    break;
                }
                out.push_back(t);
            }
        }
        return out;
    }
    PropertyNode node(std::string_view key);
    const std::string& where() const { return where_; }
    Problem& problem() { return problem_; }

    Table unknown() const {
        Table out;
        for (std::size_t i = 0; i < table_.entries.size(); ++i) {
            if (!taken_.contains(i)) {
                out.entries.push_back(table_.entries[i]);
            }
        }
        return out;
    }
    // For tables that can hold no unknown keys.
    void done() {
        if (const Table rest = unknown(); !rest.entries.empty()) {
            problem_.set(where_ + ": unknown key '" + rest.entries.front().first + "'");
        }
    }

  private:
    const Table& table_;
    Problem& problem_;
    std::string where_;
    std::set<std::size_t> taken_;
};

std::optional<model::PropertyValue> property_from(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        if (*i < std::numeric_limits<std::int32_t>::min() || *i > std::numeric_limits<std::int32_t>::max()) {
            return std::nullopt;
        }
        return model::PropertyValue(static_cast<std::int32_t>(*i));
    }
    if (const auto* s = std::get_if<std::string>(&v.data)) {
        return model::PropertyValue(*s);
    }
    if (const auto f = as_float(v)) {
        return model::PropertyValue(*f);
    }
    return std::nullopt;
}

bool node_from(const Table& t, PropertyNode& out, int depth) {
    if (depth > 24) {
        return false;
    }
    const bool parts = std::any_of(t.entries.begin(), t.entries.end(),
                                   [](const auto& e) { return e.first.starts_with('@'); });
    if (!parts) {
        out.properties.reserve(t.entries.size());
        for (const auto& [key, value] : t.entries) {
            auto v = property_from(value);
            if (!v) {
                return false;
            }
            out.properties.push_back({key, std::move(*v)});
        }
        return true;
    }
    for (const auto& [key, value] : t.entries) {
        const auto* a = std::get_if<Array>(&value.data);
        if (key == "@name") {
            const auto* s = std::get_if<std::string>(&value.data);
            if (!s) {
                return false;
            }
            out.name = *s;
        } else if (key == "@list" && a) {
            for (const Value& item : *a) {
                const auto* pair = std::get_if<Array>(&item.data);
                const auto* name =
                    pair && pair->size() == 2 ? std::get_if<std::string>(&(*pair)[0].data) : nullptr;
                auto v = name ? property_from((*pair)[1]) : std::nullopt;
                if (!v) {
                    return false;
                }
                out.properties.push_back({*name, std::move(*v)});
            }
        } else if (key == "@groups" && a) {
            for (const Value& item : *a) {
                const auto* g = std::get_if<std::int64_t>(&item.data);
                if (!g || *g < 0 || *g > std::numeric_limits<std::uint32_t>::max()) {
                    return false;
                }
                out.child_groups.push_back(static_cast<std::uint32_t>(*g));
            }
        } else if (key == "@children" && a) {
            for (const Value& item : *a) {
                const auto* child = std::get_if<Table>(&item.data);
                if (!child || !node_from(*child, out.children.emplace_back(), depth + 1)) {
                    return false;
                }
            }
        } else {
            return false;
        }
    }
    return true;
}

PropertyNode Fields::node(std::string_view key) {
    PropertyNode out;
    if (const auto* t = typed<Table>(key, "a table")) {
        if (!node_from(*t, out, 0)) {
            wrong(key, "values the format knows");
        }
    }
    return out;
}

// --- meshes of decals and detail polygons ---

Result<Table> mesh_table(const Mesh& mesh) {
    if (!mesh.bones.empty() || !mesh.skin.empty() || !mesh.morph_animations.empty()) {
        return make_error("a surface with bones or animation cannot be saved");
    }
    Table t;
    put(t, "bounds", value_of(mesh.bounds));
    put(t, "sphere",
        numbers({mesh.sphere_center.x, mesh.sphere_center.y, mesh.sphere_center.z, mesh.sphere_radius}));
    put_extra(t, "metadata", mesh.metadata);
    if (!mesh.materials.empty()) {
        Array materials;
        for (const auto& m : mesh.materials) {
            Table mt;
            put_text(mt, "name", m.name);
            put_text(mt, "texture", m.texture);
            put_extra(mt, "extra", m.extra);
            materials.push_back(Value(std::move(mt)));
        }
        put(t, "material", Value(std::move(materials)));
    }
    return t;
}

Mesh mesh_from(const Table& table, const Bytes* data, Problem& problem, const std::string& where) {
    Mesh mesh;
    if (!data || !read_mesh_data(*data, mesh)) {
        problem.set(where + ": its .mesh file is not there or damaged");
    }
    Fields f(table, problem, where + ", mesh");
    mesh.bounds = f.box("bounds").value_or(Aabb{});
    const auto sphere = f.floats<4>("sphere").value_or(std::array<float, 4>{});
    mesh.sphere_center = {sphere[0], sphere[1], sphere[2]};
    mesh.sphere_radius = sphere[3];
    mesh.metadata = f.node("metadata");
    for (const Table* t : f.tables("material")) {
        Fields m(*t, problem, where + ", material");
        model::MeshMaterial material;
        material.name = m.text("name");
        material.texture = m.text("texture");
        material.extra = m.node("extra");
        m.done();
        mesh.materials.push_back(std::move(material));
    }
    f.done();
    return mesh;
}

// --- polygons ---

Table polygon_table(const MapPolygon& p) {
    Table t;
    put(t, "points", value_of(p.points));
    if (p.bounds) {
        put(t, "bounds", value_of(*p.bounds));
    }
    put_extra(t, "extra", p.extra);
    return t;
}

MapPolygon polygon_from(const Table& table, Problem& problem, const std::string& where) {
    Fields f(table, problem, where);
    MapPolygon p;
    p.points = f.points("points");
    p.bounds = f.box("bounds");
    p.extra = f.node("extra");
    f.done();
    return p;
}

// --- objects and entities ---

void append(Table& t, const Table& more) {
    for (const auto& e : more.entries) {
        if (!t.find(e.first)) {
            t.entries.push_back(e);
        }
    }
}

Table object_table(const MapObject& o, const NativeObject& n) {
    Table t;
    put(t, "id", Value(model::id_text(n.id)));
    put(t, "map_id", Value(static_cast<std::int64_t>(o.id)));
    put(t, "kind", Value(std::string(kObjectKinds[static_cast<std::size_t>(o.kind)])));
    put_text(t, "name", o.name);
    put_text(t, "category", o.category);
    put_text(t, "prototype", o.prototype);
    put(t, "position", value_of(o.position));
    put(t, "rotation", value_of(o.rotation));
    put(t, "bounds", value_of(o.bounds));
    if (n.scale != Vec3{1, 1, 1}) {
        put(t, "scale", value_of(n.scale));
    }
    if (n.group) {
        put(t, "group", Value(model::id_text(n.group)));
    }
    if (n.hidden) {
        put(t, "hidden", Value(true));
    }
    if (n.locked) {
        put(t, "locked", Value(true));
    }
    if (!o.children.empty()) {
        Array a;
        for (const std::uint32_t c : o.children) {
            a.push_back(Value(static_cast<std::int64_t>(c)));
        }
        put(t, "children", Value(std::move(a)));
    }
    put_text(t, "animation", o.animation);
    if (!o.commands.empty()) {
        put(t, "commands", value_of(o.commands));
    }
    put_text(t, "path", o.path);
    if (o.object_flags != 0) {
        put(t, "object_flags", Value(static_cast<std::int64_t>(o.object_flags)));
    }
    if (o.parked) put(t, "parked", Value(true));
    put_text(t, "linked_object", o.linked_object);
    put_extra(t, "extra", o.extra);
    return t;
}

void read_object(const Table& table, Problem& problem, const std::string& where, MapObject& o,
                 NativeObject& n, Table& unknown) {
    Fields f(table, problem, where + ", object " + table.get_string("id"));
    n.id = f.id("id");
    o.id = f.u32("map_id");
    const std::string kind = f.text("kind");
    const auto* at = std::find(std::begin(kObjectKinds), std::end(kObjectKinds), kind);
    if (at == std::end(kObjectKinds)) {
        f.wrong("kind", "object, house, vehicle, person or open_house");
    } else {
        o.kind = static_cast<MapObjectKind>(at - std::begin(kObjectKinds));
    }
    o.name = f.text("name");
    o.category = f.text("category");
    o.prototype = f.text("prototype");
    o.position = f.vec3("position");
    if (const auto m = f.floats<9>("rotation")) {
        for (int i = 0; i < 9; ++i) {
            o.rotation.m[static_cast<std::size_t>(i / 3)][static_cast<std::size_t>(i % 3)] =
                (*m)[static_cast<std::size_t>(i)];
        }
    }
    o.bounds = f.box("bounds").value_or(Aabb{});
    n.scale = f.vec3("scale", {1, 1, 1});
    n.group = f.id("group");
    n.hidden = f.flag("hidden");
    n.locked = f.flag("locked");
    if (const auto* a = f.typed<Array>("children", "a list of ids")) {
        for (const Value& v : *a) {
            const auto* c = std::get_if<std::int64_t>(&v.data);
            if (!c || *c < 0 || *c > std::numeric_limits<std::uint32_t>::max()) {
                f.wrong("children", "a list of ids");
                break;
            }
            o.children.push_back(static_cast<std::uint32_t>(*c));
        }
    }
    o.animation = f.text("animation");
    o.commands = f.texts("commands");
    o.path = f.text("path");
    o.extra = f.node("extra");
    o.object_flags = f.u32("object_flags");
    o.parked = f.flag("parked");
    o.linked_object = f.text("linked_object");
    // Early conversions kept placement fields in extra. Only promote the old object
    // records so arbitrary properties with the same names survive a round trip.
    if (o.extra.find("gover") && o.extra.find("sub_ver")) {
        if (!table.find("object_flags")) {
            o.object_flags = static_cast<std::uint32_t>(o.extra.get_int("flags").value_or(0));
        }
        // Old imports kept the parking byte in the ten-byte vehicle prefix.
        if (o.kind == MapObjectKind::Vehicle) {
            if (const auto prefix = o.extra.get_string("vehicle_a"); prefix && prefix->size() == 20) {
                if (!table.find("parked")) o.parked = prefix->substr(18) != "00";
                o.extra.set("vehicle_a", prefix->substr(0, 18));
            }
        }
        if (!table.find("linked_object") && o.kind == MapObjectKind::Vehicle) {
            o.linked_object = o.extra.get_string("linked_object").value_or("");
        }
        std::erase_if(o.extra.properties, [&](const auto& p) {
            return p.key == "flags" || (o.kind == MapObjectKind::Vehicle && p.key == "linked_object");
        });
    }
    unknown = f.unknown();
}

Result<Table> entity_table(const MapEntity& e, std::uint64_t id) {
    Table t;
    put(t, "id", Value(model::id_text(id)));
    put(t, "map_id", Value(static_cast<std::int64_t>(e.id)));
    put_text(t, "name", e.name);
    put_text(t, "reference", e.reference);
    if (e.bounds) {
        put(t, "bounds", value_of(*e.bounds));
    }
    if (!e.points.empty()) {
        put(t, "points", value_of(e.points));
    }
    if (!e.widths.empty()) {
        Array a;
        for (const float w : e.widths) {
            a.push_back(number(w));
        }
        put(t, "widths", Value(std::move(a)));
    }
    if (e.path_mode) {
        put(t, "path_mode", Value(static_cast<std::int64_t>(e.path_mode)));
    }
    if (e.spawn != model::MapSpawnSettings{}) {
        put(t, "spawn_kind", Value(static_cast<std::int64_t>(e.spawn.kind)));
        put(t, "spawn_interval", number(e.spawn.interval));
        put(t, "spawn_limit", number(e.spawn.limit));
        put(t, "spawn_speed", number(e.spawn.speed));
        put(t, "spawn_active", Value(static_cast<std::int64_t>(e.spawn.active)));
    }
    if (e.area) {
        put(t, "area", Value(polygon_table(*e.area)));
    }
    if (!e.spawns.empty()) {
        Array a;
        for (const auto& s : e.spawns) {
            Table st;
            put(st, "prototype", Value(s.prototype));
            put(st, "weight", number(s.weight));
            a.push_back(Value(std::move(st)));
        }
        put(t, "choice", Value(std::move(a)));
    }
    if (e.mesh) {
        auto mesh = mesh_table(*e.mesh);
        if (!mesh) {
            return mesh.error();
        }
        put(t, "mesh", Value(std::move(*mesh)));
    }
    if (e.waiting) {
        Table w;
        put(w, "direction", value_of(e.waiting->direction));
        put(w, "centre", value_of(e.waiting->centre));
        put(w, "radius", number(e.waiting->radius));
        put(w, "type", Value(static_cast<std::int64_t>(e.waiting->type)));
        if (e.waiting->click_radius != 0) put(w, "click_radius", number(e.waiting->click_radius));
        if (!e.waiting->active) put(w, "active", Value(false));
        put(t, "waiting", Value(std::move(w)));
    }
    put_extra(t, "extra", e.extra);
    return t;
}

void read_entity(const Table& table, const FileSet& files, Problem& problem, const std::string& where,
                 MapEntity& e, std::uint64_t& id, Table& unknown) {
    const std::string here = where + ", id " + table.get_string("id");
    Fields f(table, problem, here);
    id = f.id("id");
    e.id = f.u32("map_id");
    e.name = f.text("name");
    e.reference = f.text("reference");
    e.bounds = f.box("bounds");
    e.points = f.points("points");
    if (const auto* a = f.typed<Array>("widths", "a list of numbers")) {
        for (const Value& v : *a) {
            const auto w = as_float(v);
            if (!w) {
                f.wrong("widths", "a list of numbers");
                break;
            }
            e.widths.push_back(*w);
        }
    }
    e.path_mode = f.u32("path_mode");
    e.spawn.kind = f.u32("spawn_kind");
    e.spawn.interval = f.real("spawn_interval");
    e.spawn.limit = f.real("spawn_limit");
    e.spawn.speed = f.real("spawn_speed");
    e.spawn.active = static_cast<std::uint8_t>(f.integer("spawn_active", 0, 255, 1));
    if (const auto* t = f.typed<Table>("area", "a table")) {
        e.area = polygon_from(*t, problem, here + ", area");
    }
    for (const Table* t : f.tables("choice")) {
        Fields c(*t, problem, here + ", choice");
        e.spawns.push_back({c.text("prototype"), c.real("weight")});
        c.done();
    }
    if (const auto* t = f.typed<Table>("mesh", "a table")) {
        const auto data = files.find(mesh_path(id));
        e.mesh = mesh_from(*t, data == files.end() ? nullptr : &data->second, problem, here);
    }
    if (const auto* t = f.typed<Table>("waiting", "a table")) {
        Fields w(*t, problem, here + ", waiting");
        model::MapWaitingPoint point;
        point.direction = w.vec3("direction");
        point.centre = w.vec3("centre");
        point.radius = w.real("radius");
        point.type = static_cast<std::uint8_t>(w.integer("type", 0, 255));
        point.click_radius = w.real("click_radius");
        if (const auto* active = w.typed<bool>("active", "true or false")) point.active = *active;
        w.done();
        e.waiting = point;
    }
    e.extra = f.node("extra");
    if (e.kind == MapEntityKind::Liquid && !table.find("widths")) legacy::promote_liquid_widths(e);
    unknown = f.unknown();
}

// --- files ---

Table file_table(const std::string& kind) {
    Table t;
    put(t, "schema", Value(kMapSchema));
    put(t, "kind", Value(kind));
    return t;
}

void add_file(FileSet& out, const NativeMap& map, const std::string& path, Table table) {
    if (const auto at = map.unknown_of_file.find(path); at != map.unknown_of_file.end()) {
        append(table, at->second);
    }
    out[path] = as_bytes(write_toml_rows(table));
}

// Parses a file, checks its kind and brings it to the current schema.
std::optional<Table> open_bytes(const Bytes& bytes, const std::string& path, const std::string& kind,
                                Problem& problem) {
    auto parsed = read_table(bytes);
    if (!parsed) {
        problem.set(path + ": " + parsed.error().message);
        return std::nullopt;
    }
    if (auto r = upgrade_schema(*parsed, {}); !r) {
        problem.set(path + ": " + r.error().message);
        return std::nullopt;
    }
    if (parsed->get_string("kind") != kind) {
        problem.set(path + ": not a file of kind " + kind);
        return std::nullopt;
    }
    return std::move(*parsed);
}

std::optional<Table> open_file(const FileSet& files, const std::string& path, const std::string& kind,
                               Problem& problem) {
    const auto at = files.find(path);
    if (at == files.end()) {
        return std::nullopt;
    }
    return open_bytes(at->second, path, kind, problem);
}

// floor.toml: the tile grid, which tile each chunk shows (docs/formats/native-map.md).
Result<Table> floor_table(const model::TerrainTexture& floor) {
    if (floor.tiles.size() > kMaxFloorTiles) {
        return make_error("too many floor tiles");
    }
    Table table = file_table("map.floor");
    put(table, "tiles_x", Value(static_cast<std::int64_t>(floor.tiles_x)));
    put(table, "tiles_y", Value(static_cast<std::int64_t>(floor.tiles_y)));
    put(table, "tiles", Value(static_cast<std::int64_t>(floor.tiles.size())));
    const auto [columns, rows] = floor.chunks;
    if (!columns || !rows || columns > kMaxFloorChunks || rows > kMaxFloorChunks ||
        floor.chunk_tiles.size() != floor.chunks.count()) {
        return make_error("the floor's chunk table has the wrong size");
    }
    Array grid;
    for (std::size_t y = 0; y < rows; ++y) {
        Array row;
        for (std::size_t x = 0; x < columns; ++x) {
            row.push_back(Value(static_cast<std::int64_t>(floor.chunk_tiles[y * columns + x])));
        }
        grid.push_back(Value(std::move(row)));
    }
    put(table, "chunk_tiles", Value(std::move(grid)));
    return table;
}

// The floor's fields and its tiles, `read_tile(i)` giving tile i or an error that names its file.
model::TerrainTexture parse_floor(Fields& f, Problem& problem,
                                  const std::function<Result<model::Texture>(std::size_t)>& read_tile) {
    f.take("schema");
    f.take("kind");
    model::TerrainTexture floor;
    floor.tiles_x = f.u32("tiles_x");
    floor.tiles_y = f.u32("tiles_y");
    const auto count = static_cast<std::size_t>(f.integer("tiles", 0, kMaxFloorTiles));
    if (const auto* grid = f.typed<Array>("chunk_tiles", "rows of numbers, one for each terrain chunk")) {
        const auto* first = grid->empty() ? nullptr : std::get_if<Array>(&grid->front().data);
        const std::size_t rows = grid->size(), columns = first ? first->size() : 0;
        bool ok = columns > 0 && rows <= kMaxFloorChunks && columns <= kMaxFloorChunks;
        if (ok) {
            floor.chunks = {static_cast<std::uint32_t>(columns), static_cast<std::uint32_t>(rows)};
            floor.chunk_tiles.assign(floor.chunks.count(), 0);
        }
        for (std::size_t y = 0; ok && y < rows; ++y) {
            const auto* row = std::get_if<Array>(&(*grid)[y].data);
            ok = row && row->size() == columns;
            for (std::size_t x = 0; ok && x < columns; ++x) {
                const auto* v = std::get_if<std::int64_t>(&(*row)[x].data);
                ok = v && *v >= std::numeric_limits<std::int32_t>::min() &&
                     *v <= std::numeric_limits<std::int32_t>::max();
                floor.chunk_tiles[y * columns + x] = ok ? static_cast<std::int32_t>(*v) : 0;
            }
        }
        if (!ok) {
            f.wrong("chunk_tiles", "rows of equally many numbers, at most 128 by 128");
        }
    }
    for (std::size_t i = 0; i < count && problem.ok(); ++i) {
        auto tile = read_tile(i);
        if (!tile) {
            problem.set(tile.error().message);
            break;
        }
        floor.tiles.push_back(std::move(*tile));
    }
    return floor;
}

// The terrain's samples along one axis that each chunk owns: the first and how many.
std::map<std::int64_t, std::pair<std::uint32_t, std::uint32_t>> owned(float origin, float spacing,
                                                                      std::uint32_t count) {
    std::map<std::int64_t, std::pair<std::uint32_t, std::uint32_t>> out;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto c = chunk_of(static_cast<double>(origin) + static_cast<double>(spacing) * i);
        auto [at, fresh] = out.try_emplace(c, i, 0);
        ++at->second.second;
    }
    return out;
}

bool terrain_size_ok(std::uint32_t width, std::uint32_t height, float spacing, Vec2 origin) {
    return width >= 2 && height >= 2 && width <= kMaxTerrainSide && height <= kMaxTerrainSide &&
           std::isfinite(spacing) && spacing >= 1 && spacing <= kMapChunkSize && std::isfinite(origin.x) &&
           std::isfinite(origin.y) && std::abs(origin.x) < 1e7f && std::abs(origin.y) < 1e7f;
}

} // namespace

std::optional<HeightCode> height_code(std::span<const float> heights) {
    float low = 0, high = 0;
    for (const float h : heights) {
        if (!std::isfinite(h)) {
            return std::nullopt;
        }
        low = std::min(low, h);
        high = std::max(high, h);
    }
    for (const std::int64_t scale : {16, 8, 4, 2, 1}) {
        // The low zero is for mountains, which go further up than the sea goes down.
        for (const std::int64_t zero : {std::int64_t{32512}, std::int64_t{12288}}) {
            if (scale == 16 && zero != 32512) {
                continue; // the original's code or a coarser one
            }
            const auto s = static_cast<float>(scale), z = static_cast<float>(zero);
            if (low * s + z >= 0 && high * s + z <= 65535) {
                return HeightCode{zero, scale};
            }
        }
    }
    return std::nullopt;
}

bool is_map_file(std::string_view path) {
    if (path == kMapFile || path == "cells.png" || path == "minimap.png" || path == "floor/floor.toml" ||
        path == kRoadsFile || path == kPaintFile) {
        return true;
    }
    if (path.starts_with("floor/tile_") && path.ends_with(".dds")) {
        // This predicate also authorizes writes and removals during save recovery.
        const auto digits = path.substr(11, path.size() - 15);
        std::size_t index = 0;
        const auto end = digits.data() + digits.size();
        const auto parsed = std::from_chars(digits.data(), end, index);
        return parsed.ec == std::errc{} && parsed.ptr == end && index < kMaxFloorTiles &&
               tile_path(index) == path;
    }
    if (path.starts_with("meshes/") && path.ends_with(".mesh") && path.size() == 7 + model::kIdLength + 5 &&
        model::parse_id_text(path.substr(7, model::kIdLength))) {
        return true;
    }
    for (const auto& f : kEntityFiles) {
        if (f.path[0] && path == f.path) {
            return true;
        }
    }
    const auto chunk = chunk_path(path);
    return chunk && (chunk->second == "chunk.toml" || chunk->second == "height.png" || paint_layer(chunk->second));
}

Result<void> upgrade_schema(Table& file, std::span<const Upgrade> chain) {
    const std::int64_t schema = file.get_int("schema", 0);
    const auto current = static_cast<std::int64_t>(chain.size()) + 1;
    if (schema < 1) {
        return make_error("no 'schema' at its start");
    }
    if (schema > current) {
        return make_error("written by a newer OpenEmery (schema " + std::to_string(schema) +
                          "; this one reads " + std::to_string(current) + ")");
    }
    for (auto v = schema; v < current; ++v) {
        chain[static_cast<std::size_t>(v - 1)](file);
    }
    file.set("schema", Value(current));
    return {};
}

std::size_t change_references(model::Map& map,
                              const std::function<std::optional<std::string>(const std::string&)>& change) {
    std::size_t changed = 0;
    const auto one = [&](std::string& reference) {
        if (reference.empty()) {
            return;
        }
        if (auto to = change(reference); to && *to != reference) {
            reference = std::move(*to);
            ++changed;
        }
    };
    one(map.floor_texture);
    one(map.time_gradient);
    for (auto& p : map.precache) {
        one(p);
    }
    for (auto& o : map.objects) {
        one(o.prototype);
    }
    for (auto& e : map.entities) {
        if (e.kind == MapEntityKind::Sound) {
            one(e.reference);
        }
        for (auto& s : e.spawns) {
            one(s.prototype);
        }
        if (e.mesh) {
            for (auto& m : e.mesh->materials) {
                one(m.texture);
            }
        }
    }
    for (auto& layer : map.paint.layers) {
        one(layer.material);
    }
    for (auto& node : map.roads.nodes) {
        for (auto* list : {&node.gate.cars, &node.gate.buses, &node.gate.people}) {
            for (auto& s : *list) {
                one(s.prototype);
            }
        }
    }
    return changed;
}

Result<FileSet> write_map(const NativeMap& native) {
    const model::Map& map = native.map;
    if (native.objects.size() != map.objects.size() || native.entity_ids.size() != map.entities.size()) {
        return make_error("every object and entity needs an id");
    }
    std::set<std::uint64_t> ids;
    std::uint64_t last = 0;
    for (const auto& n : native.objects) {
        if (n.id == 0 || n.id <= last || !ids.insert(n.id).second) {
            return make_error("the objects' ids must be set and ascending");
        }
        last = n.id;
    }
    last = 0;
    for (const std::uint64_t id : native.entity_ids) {
        if (id == 0 || id <= last || !ids.insert(id).second) {
            return make_error("the entities' ids must be set, ascending and not an object's");
        }
        last = id;
    }
    const auto& t = map.terrain;
    if (!terrain_size_ok(t.width, t.height, t.spacing, t.origin) ||
        t.heights.size() != std::size_t{t.width} * t.height) {
        return make_error("the terrain cannot be saved: its size, spacing or origin is out of range");
    }

    FileSet out;
    Table head = file_table("map");
    put(head, "chunk_size", number(kMapChunkSize));
    put_text(head, "floor_texture", map.floor_texture);
    put_text(head, "time_gradient", map.time_gradient);
    if (map.start_time) {
        put(head, "start_time", Value(*map.start_time));
    }
    put_text(head, "preset", map.preset);
    if (!map.precache.empty()) {
        put(head, "precache", value_of(map.precache));
    }
    if (!map.cell_grid.empty()) {
        const model::GridSize size = model::cell_grid_size(map);
        if (!size.count()) {
            return make_error("the cell grid does not fit the terrain (16 x 16 cells for each chunk)");
        }
        image::GrayImage cells{size.x, size.y, 8, {map.cell_grid.begin(), map.cell_grid.end()}};
        auto png = image::write_gray_png(cells);
        if (!png) {
            return png.error();
        }
        out["cells.png"] = std::move(*png);
    }
    if (!native.picture.empty()) {
        out["minimap.png"] = native.picture;
    }
    const auto code = height_code(t.heights);
    if (!code) {
        return make_error("a terrain height is out of range (-12288 to 53247 units)");
    }
    Table terrain;
    put(terrain, "width", Value(static_cast<std::int64_t>(t.width)));
    put(terrain, "height", Value(static_cast<std::int64_t>(t.height)));
    put(terrain, "spacing", number(t.spacing));
    put(terrain, "origin", value_of(t.origin));
    put(terrain, "height_zero", Value(code->zero));
    put(terrain, "height_scale", Value(code->scale));
    put(head, "terrain", Value(std::move(terrain)));
    put_extra(head, "extra", map.extra);
    if (!map.boundaries.empty()) {
        Array a;
        for (const auto& b : map.boundaries) {
            a.push_back(Value(polygon_table(b)));
        }
        put(head, "boundary", Value(std::move(a)));
    }
    if (!map.groups.empty()) {
        Array a;
        for (const auto& g : map.groups) {
            Table gt;
            put(gt, "name", Value(g.name));
            put(gt, "members", value_of(g.members));
            a.push_back(Value(std::move(gt)));
        }
        put(head, "group", Value(std::move(a)));
    }
    if (!map.regions.empty()) {
        Array a;
        for (const auto& r : map.regions) {
            Table rt;
            put(rt, "name", Value(r.name));
            put(rt, "position", value_of(r.position));
            put(rt, "id", Value(static_cast<std::int64_t>(r.id)));
            a.push_back(Value(std::move(rt)));
        }
        put(head, "region", Value(std::move(a)));
    }
    if (!(map.environment == model::MapEnvironment{})) {
        const model::MapEnvironment& e = map.environment;
        Table env;
        put(env, "fog_intensity", number(e.fog_intensity));
        put(env, "fog_colour", value_of(e.fog_colour));
        put(env, "storm_intensity", number(e.storm_intensity));
        put(env, "storm_speed", number(e.storm_speed));
        put(env, "storm_flashes", number(e.storm_flashes));
        put(env, "snow", number(e.snow));
        put(env, "rain", number(e.rain));
        put(env, "lightning_flash", number(e.lightning_flash));
        put(env, "object_shadow", number(e.object_shadow));
        put(env, "terrain_shadow", number(e.terrain_shadow));
        put(env, "bloom", Value(e.bloom));
        put(env, "bloom_passes", Value(static_cast<std::int64_t>(e.bloom_passes)));
        put(env, "bloom_bias", number(e.bloom_bias));
        put(env, "bloom_exponent", number(e.bloom_exponent));
        put(env, "bloom_scale", number(e.bloom_scale));
        put(env, "bloom_offset", number(e.bloom_offset));
        put(env, "current_direction", value_of(e.current_direction));
        put(env, "current_min", number(e.current_min));
        put(env, "current_max", number(e.current_max));
        put(head, "environment", Value(std::move(env)));
    }
    if (!(map.scoring == model::MapScoring{})) {
        Table score;
        put(score, "budget", number(map.scoring.budget));
        Array rows;
        for (const model::MapScoreRow& r : map.scoring.rows) {
            Table row;
            put(row, "name", Value(r.name));
            put(row, "points", number(r.points));
            rows.push_back(Value(std::move(row)));
        }
        put(score, "row", Value(std::move(rows)));
        put(head, "scoring", Value(std::move(score)));
    }
    if (!map.conditions.empty()) {
        Array a;
        for (const model::MapCondition& c : map.conditions) {
            Table cond;
            put(cond, "positive", Value(c.positive));
            put(cond, "counter", Value(c.counter));
            put(cond, "comparison", Value(c.comparison));
            put(cond, "value", number(c.value));
            put(cond, "objective", Value(c.objective));
            put_text(cond, "text", c.text);
            a.push_back(Value(std::move(cond)));
        }
        put(head, "condition", Value(std::move(a)));
    }
    add_file(out, native, kMapFile, std::move(head));

    // What lies in each chunk.
    struct Contents {
        Array objects, decals;
    };
    std::map<Chunk, Contents> chunks;
    const auto with_unknown = [&](Table table, std::uint64_t id) {
        if (const auto at = native.unknown.find(id); at != native.unknown.end()) {
            append(table, at->second);
        }
        return Value(std::move(table));
    };
    for (std::size_t i = 0; i < map.objects.size(); ++i) {
        const MapObject& o = map.objects[i];
        if (static_cast<std::size_t>(o.kind) >= std::size(kObjectKinds)) {
            return make_error("an object of an unknown kind");
        }
        const Chunk c{chunk_of(o.position.x), chunk_of(o.position.y)};
        chunks[c].objects.push_back(with_unknown(object_table(o, native.objects[i]), native.objects[i].id));
    }
    std::map<MapEntityKind, Array> lists;
    for (std::size_t i = 0; i < map.entities.size(); ++i) {
        const MapEntity& e = map.entities[i];
        const EntityFile* file = entity_file(e.kind);
        if (!file) {
            return make_error("an entity of an unknown kind");
        }
        auto table = entity_table(e, native.entity_ids[i]);
        if (!table) {
            return table.error();
        }
        Value value = with_unknown(std::move(*table), native.entity_ids[i]);
        if (e.mesh) {
            out[mesh_path(native.entity_ids[i])] = mesh_data(*e.mesh);
        }
        if (file->path[0]) {
            lists[e.kind].push_back(std::move(value));
            continue;
        }
        Vec3 at{};
        if (!e.points.empty()) {
            at = e.points.front();
        } else if (e.mesh && !e.mesh->vertices.empty()) {
            at = e.mesh->vertices.front().position;
        }
        chunks[{chunk_of(at.x), chunk_of(at.y)}].decals.push_back(std::move(value));
    }
    for (auto& [kind, list] : lists) {
        const EntityFile* file = entity_file(kind);
        Table table = file_table(std::string("map.") + file->name);
        put(table, file->name, Value(std::move(list)));
        add_file(out, native, file->path, std::move(table));
    }
    if (!map.roads.empty()) {
        Table table = file_table("map.roads");
        put_roads(table, map.roads);
        add_file(out, native, kRoadsFile, std::move(table));
    }
    if (!map.paint.empty()) {
        Table table = file_table("map.paint");
        Array layers;
        for (const auto& layer : map.paint.layers) {
            Table row;
            put(row, "id", Value(static_cast<std::int64_t>(layer.id)));
            put(row, "material", Value(layer.material));
            layers.push_back(Value(std::move(row)));
            for (const auto& [c, weights] : layer.tiles) {
                if (weights.size() != model::kPaintSamples) {
                    return make_error("a painted chunk of the wrong size");
                }
                image::GrayImage picture{model::kPaintSide, model::kPaintSide, 8, {weights.begin(), weights.end()}};
                auto png = image::write_gray_png(picture);
                if (!png) {
                    return png.error();
                }
                out[chunk_folder({c.first, c.second}) + paint_name(layer.id)] = std::move(*png);
            }
        }
        put(table, "layer", Value(std::move(layers)));
        add_file(out, native, kPaintFile, std::move(table));
    }
    for (auto& [c, contents] : chunks) {
        Table table = file_table("map.chunk");
        if (!contents.objects.empty()) {
            put(table, "object", Value(std::move(contents.objects)));
        }
        if (!contents.decals.empty()) {
            put(table, "decal", Value(std::move(contents.decals)));
        }
        add_file(out, native, chunk_folder(c) + "chunk.toml", std::move(table));
    }

    // Heights: a picture for each chunk, of the samples it owns.
    const auto zero = static_cast<float>(code->zero), scale = static_cast<float>(code->scale);
    const auto columns = owned(t.origin.x, t.spacing, t.width);
    const auto rows = owned(t.origin.y, t.spacing, t.height);
    for (const auto& [cy, row] : rows) {
        for (const auto& [cx, column] : columns) {
            image::GrayImage picture{column.second, row.second, 16, {}};
            picture.samples.reserve(std::size_t{column.second} * row.second);
            for (std::uint32_t y = row.first; y < row.first + row.second; ++y) {
                for (std::uint32_t x = column.first; x < column.first + column.second; ++x) {
                    const float z = t.heights[std::size_t{y} * t.width + x];
                    float sample = z * scale + zero;
                    if (code->scale != 16) { // a tall map's heights are brought to its coarser steps
                        sample = std::round(sample);
                        picture.samples.push_back(static_cast<std::uint16_t>(std::clamp(sample, 0.0f, 65535.0f)));
                        continue;
                    }
                    if (!(sample >= 0 && sample <= 65535) || sample != std::floor(sample) ||
                        std::bit_cast<std::uint32_t>((sample - zero) / scale) !=
                            std::bit_cast<std::uint32_t>(z)) {
                        return make_error("a terrain height that 16 bits cannot hold");
                    }
                    picture.samples.push_back(static_cast<std::uint16_t>(sample));
                }
            }
            auto png = image::write_gray_png(picture);
            if (!png) {
                return png.error();
            }
            out[chunk_folder({cx, cy}) + "height.png"] = std::move(*png);
        }
    }

    if (native.floor) {
        const model::TerrainTexture& floor = *native.floor;
        auto table = floor_table(floor);
        if (!table) {
            return table.error();
        }
        add_file(out, native, "floor/floor.toml", std::move(*table));
        for (std::size_t i = 0; i < floor.tiles.size(); ++i) {
            auto dds = image::write_dds_bc(floor.tiles[i]);
            if (!dds) {
                return make_error("floor tile " + std::to_string(i) + ": " + dds.error().message);
            }
            out[tile_path(i)] = std::move(*dds);
        }
    }
    return out;
}

Result<NativeMap> read_map(const FileSet& files) {
    Problem problem;
    HeightCode code;
    NativeMap native;
    model::Map& map = native.map;
    const auto fail = [&] { return make_error(problem.text); };

    const auto head = open_file(files, kMapFile, "map", problem);
    if (!head) {
        problem.set(std::string(kMapFile) + ": not there");
        return fail();
    }
    const auto keep_file = [&](const std::string& path, const Fields& f) {
        if (Table rest = f.unknown(); !rest.entries.empty()) {
            native.unknown_of_file[path] = std::move(rest);
        }
    };
    {
        Fields f(*head, problem, kMapFile);
        f.take("schema");
        f.take("kind");
        if (f.real("chunk_size", kMapChunkSize) != kMapChunkSize) {
            f.wrong("chunk_size", "2048");
        }
        map.floor_texture = f.text("floor_texture");
        map.time_gradient = f.text("time_gradient");
        if (const Value* v = f.take("start_time")) {
            if (const auto* d = std::get_if<double>(&v->data)) {
                map.start_time = *d;
            } else if (const auto* i = std::get_if<std::int64_t>(&v->data)) {
                map.start_time = static_cast<double>(*i);
            } else {
                f.wrong("start_time", "a number of seconds");
            }
        }
        map.preset = f.text("preset");
        map.precache = f.texts("precache");
        if (const auto* t = f.typed<Table>("terrain", "a table")) {
            Fields terrain(*t, problem, "map.toml, terrain");
            auto& h = map.terrain;
            h.width = static_cast<std::uint32_t>(terrain.integer("width", 2, kMaxTerrainSide));
            h.height = static_cast<std::uint32_t>(terrain.integer("height", 2, kMaxTerrainSide));
            h.spacing = terrain.real("spacing");
            h.origin = terrain.vec2("origin");
            code.zero = terrain.integer("height_zero", 0, 65535, code.zero);
            code.scale = terrain.integer("height_scale", 1, 16, code.scale);
            if (!std::has_single_bit(static_cast<std::uint64_t>(code.scale))) {
                terrain.wrong("height_scale", "1, 2, 4, 8 or 16");
            }
            terrain.done();
        } else {
            f.missing("terrain");
        }
        map.extra = f.node("extra");
        for (const Table* t : f.tables("boundary")) {
            map.boundaries.push_back(polygon_from(*t, problem, "map.toml, boundary"));
        }
        for (const Table* t : f.tables("group")) {
            Fields g(*t, problem, "map.toml, group");
            map.groups.push_back({g.text("name"), g.texts("members")});
            g.done();
        }
        for (const Table* t : f.tables("region")) {
            Fields r(*t, problem, "map.toml, region");
            map.regions.push_back({r.text("name"), r.vec3("position"), r.u32("id")});
            r.done();
        }
        if (const auto* t = f.typed<Table>("environment", "a table")) {
            Fields e(*t, problem, "map.toml, environment");
            model::MapEnvironment& env = map.environment;
            env.fog_intensity = e.real("fog_intensity", env.fog_intensity);
            env.fog_colour = e.vec3("fog_colour", env.fog_colour);
            env.storm_intensity = e.real("storm_intensity", env.storm_intensity);
            env.storm_speed = e.real("storm_speed", env.storm_speed);
            env.storm_flashes = e.real("storm_flashes", env.storm_flashes);
            env.snow = e.real("snow", env.snow);
            env.rain = e.real("rain", env.rain);
            env.lightning_flash = e.real("lightning_flash", env.lightning_flash);
            env.object_shadow = e.real("object_shadow", env.object_shadow);
            env.terrain_shadow = e.real("terrain_shadow", env.terrain_shadow);
            env.bloom = e.flag("bloom");
            env.bloom_passes = static_cast<std::uint32_t>(e.integer("bloom_passes", 0, 16, env.bloom_passes));
            env.bloom_bias = e.real("bloom_bias", env.bloom_bias);
            env.bloom_exponent = e.real("bloom_exponent", env.bloom_exponent);
            env.bloom_scale = e.real("bloom_scale", env.bloom_scale);
            env.bloom_offset = e.real("bloom_offset", env.bloom_offset);
            env.current_direction = e.vec3("current_direction", env.current_direction);
            env.current_min = e.real("current_min", env.current_min);
            env.current_max = e.real("current_max", env.current_max);
            e.done();
        }
        if (const auto* t = f.typed<Table>("scoring", "a table")) {
            Fields sc(*t, problem, "map.toml, scoring");
            map.scoring.budget = sc.real("budget");
            for (const Table* row : sc.tables("row")) {
                Fields r(*row, problem, "map.toml, scoring row");
                map.scoring.rows.push_back({r.text("name"), r.real("points")});
                r.done();
            }
            sc.done();
        }
        for (const Table* t : f.tables("condition")) {
            Fields c(*t, problem, "map.toml, condition");
            model::MapCondition out;
            out.positive = c.flag("positive");
            out.counter = c.text("counter");
            out.comparison = c.text("comparison");
            out.value = c.real("value");
            out.objective = c.flag("objective");
            out.text = c.text("text");
            map.conditions.push_back(std::move(out));
            c.done();
        }
        keep_file(kMapFile, f);
    }
    auto& t = map.terrain;
    if (problem.ok() && !terrain_size_ok(t.width, t.height, t.spacing, t.origin)) {
        problem.set("map.toml: the terrain's size, spacing or origin is out of range");
    }
    if (!problem.ok()) {
        return fail();
    }

    if (const auto at = files.find("cells.png"); at != files.end()) {
        auto cells = image::read_gray_png(at->second, 8);
        const model::GridSize chunks = model::terrain_chunks(t);
        const bool fits = cells && cells->width == chunks.x * 16 && cells->height == chunks.y * 16;
        if (!cells || (!fits && (cells->width != 256 || cells->height != 256))) {
            return make_error("cells.png: not a picture of " + std::to_string(chunks.x * 16) + " x " +
                              std::to_string(chunks.y * 16));
        }
        map.cell_grid.resize(cells->samples.size());
        std::transform(cells->samples.begin(), cells->samples.end(), map.cell_grid.begin(),
                       [](std::uint16_t v) { return static_cast<std::uint8_t>(v); });
    }

    if (const auto at = files.find("minimap.png"); at != files.end()) {
        native.picture = at->second;
    }

    t.heights.assign(std::size_t{t.width} * t.height, 0);
    const auto zero = static_cast<float>(code.zero), scale = static_cast<float>(code.scale);
    const auto columns = owned(t.origin.x, t.spacing, t.width);
    const auto rows = owned(t.origin.y, t.spacing, t.height);
    using Span = std::remove_cvref_t<decltype(*rows.begin())>;
    std::vector<std::pair<const Span*, const Span*>> pictures;
    for (const auto& row : rows) {
        for (const auto& column : columns) {
            pictures.emplace_back(&row, &column);
        }
    }
    std::vector<std::string> wrong(pictures.size());
    parallel_for(pictures.size(), [&](std::size_t i) {
        const auto& [cy, row] = *pictures[i].first;
        const auto& [cx, column] = *pictures[i].second;
        const std::string path = chunk_folder({cx, cy}) + "height.png";
        const auto at = files.find(path);
        if (at == files.end()) {
            wrong[i] = path + ": not there";
            return;
        }
        auto picture = image::read_gray_png(at->second, 16);
        if (!picture || picture->width != column.second || picture->height != row.second) {
            wrong[i] = path + ": not a picture of " + std::to_string(column.second) + " x " +
                       std::to_string(row.second);
            return;
        }
        for (std::uint32_t y = 0; y < row.second; ++y) {
            for (std::uint32_t x = 0; x < column.second; ++x) {
                const auto sample = picture->samples[std::size_t{y} * column.second + x];
                t.heights[std::size_t{row.first + y} * t.width + column.first + x] =
                    (static_cast<float>(sample) - zero) / scale;
            }
        }
    }, 4);
    for (const std::string& what : wrong) {
        if (!what.empty()) {
            return make_error(what);
        }
    }

    struct Object {
        MapObject object;
        NativeObject native;
    };
    struct Entity {
        MapEntity entity;
        std::uint64_t id;
    };
    std::vector<Object> objects;
    std::vector<Entity> entities;
    // What one file holds. Files are read next to each other and put together in their order.
    struct Part {
        Problem problem;
        std::vector<Object> objects;
        std::vector<Entity> entities;
        std::vector<std::pair<std::uint64_t, Table>> unknown;
        Table unknown_of_file;
    };
    const auto read_entities = [&](Fields& f, const EntityFile& file, const std::string& path, Part& part) {
        for (const Table* table : f.tables(file.name)) {
            Entity e;
            e.entity.kind = file.kind;
            Table unknown;
            read_entity(*table, files, part.problem, path, e.entity, e.id, unknown);
            if (!unknown.entries.empty()) {
                part.unknown.emplace_back(e.id, std::move(unknown));
            }
            part.entities.push_back(std::move(e));
        }
    };
    // An entity file, or nullptr for the file of a chunk.
    std::vector<std::pair<std::string, const EntityFile*>> sources;
    for (const auto& file : kEntityFiles) {
        if (file.path[0] && files.contains(std::string_view(file.path))) {
            sources.emplace_back(file.path, &file);
        }
    }
    for (const auto& [path, bytes] : files) {
        if (const auto chunk = chunk_path(path); chunk && chunk->second == "chunk.toml") {
            sources.emplace_back(path, nullptr);
        }
    }
    std::vector<Part> parts(sources.size());
    parallel_for(sources.size(), [&](std::size_t i) {
        const auto& [path, file] = sources[i];
        Part& part = parts[i];
        const auto table =
            open_file(files, path, file ? std::string("map.") + file->name : "map.chunk", part.problem);
        if (!table) {
            return;
        }
        Fields f(*table, part.problem, path);
        f.take("schema");
        f.take("kind");
        if (file) {
            read_entities(f, *file, path, part);
        } else {
            for (const Table* one : f.tables("object")) {
                Object o;
                Table unknown;
                read_object(*one, part.problem, path, o.object, o.native, unknown);
                if (!unknown.entries.empty()) {
                    part.unknown.emplace_back(o.native.id, std::move(unknown));
                }
                part.objects.push_back(std::move(o));
            }
            read_entities(f, *entity_file(MapEntityKind::Decal), path, part);
        }
        part.unknown_of_file = f.unknown();
    });
    for (std::size_t i = 0; i < parts.size(); ++i) {
        Part& part = parts[i];
        if (!part.problem.ok()) {
            return make_error(part.problem.text);
        }
        std::move(part.objects.begin(), part.objects.end(), std::back_inserter(objects));
        std::move(part.entities.begin(), part.entities.end(), std::back_inserter(entities));
        for (auto& [id, unknown] : part.unknown) {
            native.unknown[id] = std::move(unknown);
        }
        if (!part.unknown_of_file.entries.empty()) {
            native.unknown_of_file[sources[i].first] = std::move(part.unknown_of_file);
        }
    }

    if (const auto table = open_file(files, kRoadsFile, "map.roads", problem)) {
        auto roads = roads_from(*table);
        if (!roads) {
            return make_error(std::string(kRoadsFile) + ": " + roads.error().message);
        }
        map.roads = std::move(*roads);
        Fields f(*table, problem, kRoadsFile);
        for (const char* key : {"schema", "kind", "left_hand", "node", "segment"}) {
            f.take(key);
        }
        keep_file(kRoadsFile, f);
    }
    if (const auto table = open_file(files, kPaintFile, "map.paint", problem)) {
        const std::string where = std::string(kPaintFile) + ": ";
        Fields f(*table, problem, kPaintFile);
        for (const char* key : {"schema", "kind", "layer"}) {
            f.take(key);
        }
        keep_file(kPaintFile, f);
        const Value* list = table->find("layer");
        const Array* layers = list ? std::get_if<Array>(&list->data) : nullptr;
        if ((list && !layers) || (layers && layers->size() > model::kMaxPaintLayers)) {
            return make_error(where + "'layer' is not a list of at most " + std::to_string(model::kMaxPaintLayers));
        }
        for (std::size_t i = 0; layers && i < layers->size(); ++i) {
            const Table* row = std::get_if<Table>(&(*layers)[i].data);
            const std::int64_t id = row ? row->get_int("id", 0) : 0;
            model::PaintLayer layer{static_cast<std::uint32_t>(id), row ? row->get_string("material") : std::string(), {}};
            const bool twice = std::any_of(map.paint.layers.begin(), map.paint.layers.end(),
                                           [&](const auto& l) { return l.id == layer.id; });
            if (id < 1 || id > 0xffffff || layer.material.empty() || twice) {
                return make_error(where + "a layer needs an 'id' of its own and a 'material'");
            }
            map.paint.layers.push_back(std::move(layer));
        }
    }
    for (const auto& [path, bytes] : files) {
        const auto chunk = chunk_path(path);
        const auto id = chunk ? paint_layer(chunk->second) : std::nullopt;
        if (!id) {
            continue;
        }
        const auto layer = std::find_if(map.paint.layers.begin(), map.paint.layers.end(),
                                        [&](const auto& l) { return l.id == *id; });
        if (layer == map.paint.layers.end()) {
            return make_error(path + ": paint.toml has no such layer");
        }
        const auto [cx, cy] = chunk->first;
        const auto picture = image::read_gray_png(bytes, 8);
        if (!picture || picture->width != model::kPaintSide || picture->height != model::kPaintSide ||
            std::max(std::abs(cx), std::abs(cy)) > model::kMaxPaintChunk) {
            return make_error(path + ": not a picture of 64 x 64 within the map");
        }
        model::PaintTile weights(model::kPaintSamples);
        std::transform(picture->samples.begin(), picture->samples.end(), weights.begin(),
                       [](std::uint16_t v) { return static_cast<std::uint8_t>(v); });
        layer->tiles.emplace(model::PaintChunk{static_cast<std::int32_t>(cx), static_cast<std::int32_t>(cy)},
                             std::move(weights));
    }
    if (const auto table = open_file(files, "floor/floor.toml", "map.floor", problem)) {
        Fields f(*table, problem, "floor/floor.toml");
        auto floor = parse_floor(f, problem, [&](std::size_t i) -> Result<model::Texture> {
            const auto at = files.find(tile_path(i));
            if (at == files.end()) {
                return make_error(tile_path(i) + ": not there");
            }
            auto tile = image::read_dds(at->second);
            if (!tile) {
                return make_error(tile_path(i) + ": " + tile.error().message);
            }
            return tile;
        });
        keep_file("floor/floor.toml", f);
        native.floor = std::move(floor);
    }
    if (!problem.ok()) {
        return fail();
    }

    std::sort(objects.begin(), objects.end(),
              [](const Object& a, const Object& b) { return a.native.id < b.native.id; });
    std::sort(entities.begin(), entities.end(), [](const Entity& a, const Entity& b) { return a.id < b.id; });
    std::set<std::uint64_t> ids;
    for (auto& o : objects) {
        if (o.native.id == 0 || !ids.insert(o.native.id).second) {
            return make_error("an object without an id of its own: " + model::id_text(o.native.id));
        }
        map.objects.push_back(std::move(o.object));
        native.objects.push_back(o.native);
    }
    for (auto& e : entities) {
        if (e.id == 0 || !ids.insert(e.id).second) {
            return make_error("an entity without an id of its own: " + model::id_text(e.id));
        }
        map.entities.push_back(std::move(e.entity));
        native.entity_ids.push_back(e.id);
    }
    return native;
}

std::string floor_tile_name(std::size_t i) {
    char text[32];
    std::snprintf(text, sizeof text, "tile_%03zu.dds", i);
    return text;
}

std::string native_floor_folder(std::string_view eft_path) {
    std::string stem(eft_path);
    const auto slash = stem.find_last_of("/\\");
    const auto dot = stem.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        stem.erase(dot);
    }
    return stem + ".floor/";
}

Result<Bytes> write_floor_toml(const model::TerrainTexture& floor) {
    auto table = floor_table(floor);
    if (!table) {
        return table.error();
    }
    return as_bytes(write_toml_rows(*table));
}

Result<FileSet> write_floor(const model::TerrainTexture& floor) {
    auto head = write_floor_toml(floor);
    if (!head) {
        return head.error();
    }
    FileSet out;
    out["floor.toml"] = std::move(*head);
    for (std::size_t i = 0; i < floor.tiles.size(); ++i) {
        auto dds = image::write_dds_bc(floor.tiles[i]);
        if (!dds) {
            return make_error("floor tile " + std::to_string(i) + ": " + dds.error().message);
        }
        out[floor_tile_name(i)] = std::move(*dds);
    }
    return out;
}

Result<model::TerrainTexture> read_floor(const std::function<std::optional<Bytes>(const std::string&)>& read) {
    Problem problem;
    const auto head = read("floor.toml");
    if (!head) {
        return make_error("floor.toml: not there");
    }
    const auto table = open_bytes(*head, "floor.toml", "map.floor", problem);
    if (!table) {
        return make_error(problem.ok() ? "floor.toml: not readable" : problem.text);
    }
    Fields f(*table, problem, "floor.toml");
    auto floor = parse_floor(f, problem, [&](std::size_t i) -> Result<model::Texture> {
        const std::string name = floor_tile_name(i);
        const auto data = read(name);
        if (!data) {
            return make_error(name + ": not there");
        }
        auto tile = image::read_dds(*data);
        if (!tile) {
            return make_error(name + ": " + tile.error().message);
        }
        return tile;
    });
    if (!problem.ok()) {
        return make_error(problem.text);
    }
    return floor;
}

Result<std::optional<model::TerrainTexture>>
read_floor_beside(std::string_view eft_path, const std::function<std::optional<Bytes>(const std::string&)>& read) {
    if (eft_path.empty()) {
        return std::optional<model::TerrainTexture>{};
    }
    const std::string folder = native_floor_folder(eft_path);
    const auto in_folder = [&](const std::string& name) { return read(folder + name); };
    const auto head = in_folder("floor.toml");
    if (!head) {
        return std::optional<model::TerrainTexture>{};
    }
    auto floor = read_floor([&](const std::string& name) -> std::optional<Bytes> {
        if (name == "floor.toml") {
            return head; // read already
        }
        return in_folder(name);
    });
    if (!floor) {
        return make_error(folder + floor.error().message);
    }
    return std::optional<model::TerrainTexture>(std::move(*floor));
}

} // namespace oe::codec::native

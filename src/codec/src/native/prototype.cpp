#include "oe/codec/native/prototype.hpp"

#include "oe/codec/native/lights.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace oe::codec::native {
namespace {

// Bad files must not cost unbounded memory or time.
constexpr std::size_t kMaxFileBytes = 16u << 20;
constexpr std::size_t kMaxNodes = 200000;
constexpr int kMaxTreeDepth = 32;
constexpr std::size_t kMaxLamps = 4096;
constexpr std::size_t kMaxLampPolygons = 4096;
constexpr std::size_t kMaxLampPoints = 64;
constexpr std::size_t kMaxWarnings = 100;
constexpr float kMaxCoordinate = 1e6f;

// Shortest text of a float, not of its double: 0.1f as 0.1, not 0.10000000149.
double short_double(float v) {
    if (!std::isfinite(v)) {
        return 0;
    }
    const double wide = v;
    for (double scale = 1; scale <= 1e9; scale *= 10) {
        const double r = std::round(wide * scale) / scale;
        if (static_cast<float>(r) == v) {
            return r;
        }
    }
    return wide;
}

Value vec_value(Vec3 v) {
    return Value(Array{Value(short_double(v.x)), Value(short_double(v.y)), Value(short_double(v.z))});
}

Value color_value(model::Color8 c) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string s = "#";
    for (const std::uint8_t v : {c.r, c.g, c.b, c.a}) {
        s += kHex[v >> 4];
        s += kHex[v & 15];
    }
    if (c.a == 255) {
        s.resize(7);
    }
    return Value(std::move(s));
}

// --- What a reader says about a file ------------------------------------------------------------

struct Reader {
    std::vector<std::string>* warnings = nullptr;
    std::size_t count = 0;
    std::size_t nodes = 0;

    void warn(const std::string& text) {
        if (warnings && count++ < kMaxWarnings) {
            warnings->push_back(text);
        }
    }

    static const Table* table(const Value* v) { return v ? std::get_if<Table>(&v->data) : nullptr; }
    static const Array* array(const Value* v) { return v ? std::get_if<Array>(&v->data) : nullptr; }

    std::optional<double> number(const Value& v) const {
        if (const auto* f = std::get_if<double>(&v.data)) {
            return std::isfinite(*f) ? std::optional<double>(*f) : std::nullopt;
        }
        if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
            return static_cast<double>(*i);
        }
        return std::nullopt;
    }

    float real(const Table& t, std::string_view key, float fallback, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return fallback;
        }
        if (const auto n = number(*v)) {
            return static_cast<float>(std::clamp(*n, -double{kMaxCoordinate}, double{kMaxCoordinate}));
        }
        warn(where + ": " + std::string(key) + " must be a number");
        return fallback;
    }

    std::int64_t integer(const Table& t, std::string_view key, std::int64_t fallback, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return fallback;
        }
        if (const auto* i = std::get_if<std::int64_t>(&v->data)) {
            return *i;
        }
        warn(where + ": " + std::string(key) + " must be a whole number");
        return fallback;
    }

    std::string text(const Table& t, std::string_view key, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return {};
        }
        if (const auto* s = std::get_if<std::string>(&v->data)) {
            return *s;
        }
        warn(where + ": " + std::string(key) + " must be a text");
        return {};
    }

    std::optional<Vec3> vec3(const Value& v, const std::string& where) {
        const Array* a = std::get_if<Array>(&v.data);
        if (a && a->size() == 3) {
            double d[3];
            bool ok = true;
            for (int i = 0; i < 3; ++i) {
                const auto n = number((*a)[static_cast<std::size_t>(i)]);
                ok = ok && n;
                d[i] = n ? std::clamp(*n, -double{kMaxCoordinate}, double{kMaxCoordinate}) : 0;
            }
            if (ok) {
                return Vec3{static_cast<float>(d[0]), static_cast<float>(d[1]), static_cast<float>(d[2])};
            }
        }
        warn(where + ": a point needs three numbers");
        return std::nullopt;
    }

    model::Color8 color(const Table& t, const std::string& where) {
        const Value* v = t.find("color");
        model::Color8 out;
        if (!v) {
            return out;
        }
        const auto* s = std::get_if<std::string>(&v->data);
        const auto hex = [](char c) {
            return c >= '0' && c <= '9'   ? c - '0'
                   : c >= 'a' && c <= 'f' ? c - 'a' + 10
                   : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                          : -1;
        };
        std::uint8_t rgba[4] = {0, 0, 0, 255};
        bool ok = s && (s->size() == 7 || s->size() == 9) && (*s)[0] == '#';
        for (std::size_t i = 0; ok && i < s->size() / 2; ++i) {
            const int a = hex((*s)[1 + 2 * i]), b = hex((*s)[2 + 2 * i]);
            ok = a >= 0 && b >= 0;
            rgba[i] = static_cast<std::uint8_t>(ok ? a * 16 + b : 0);
        }
        if (!ok) {
            warn(where + ": color must be \"#rrggbb\" or \"#rrggbbaa\"");
            return out;
        }
        return {rgba[0], rgba[1], rgba[2], rgba[3]};
    }
};

// --- The property tree ----------------------------------------------------------------------------

Value property_value(const model::PropertyValue& v) {
    if (const auto* i = std::get_if<std::int32_t>(&v)) {
        return Value(std::int64_t{*i});
    }
    if (const auto* f = std::get_if<float>(&v)) {
        return Value(short_double(*f));
    }
    return Value(std::get<std::string>(v));
}

Table node_table(const model::PropertyNode& node) {
    Table t;
    t.set("name", node.name);
    bool unique = true;
    for (std::size_t i = 0; unique && i < node.properties.size(); ++i) {
        for (std::size_t j = 0; unique && j < i; ++j) {
            unique = node.properties[i].key != node.properties[j].key;
        }
    }
    if (!node.properties.empty()) {
        if (unique) {
            Table props;
            for (const model::Property& p : node.properties) {
                props.entries.emplace_back(p.key, property_value(p.value));
            }
            t.set("props", Value(std::move(props)));
        } else {
            // Keys that repeat cannot be a table: a list of [key, value] pairs, in file order.
            Array list;
            for (const model::Property& p : node.properties) {
                list.emplace_back(Array{Value(p.key), property_value(p.value)});
            }
            t.set("plist", Value(std::move(list)));
        }
    }
    if (!node.child_groups.empty()) {
        Array groups;
        for (const std::uint32_t g : node.child_groups) {
            groups.emplace_back(std::int64_t{g});
        }
        t.set("groups", Value(std::move(groups)));
    }
    if (!node.children.empty()) {
        Array children;
        for (const model::PropertyNode& c : node.children) {
            children.emplace_back(node_table(c));
        }
        t.set("child", Value(std::move(children)));
    }
    return t;
}

std::optional<model::PropertyValue> property_from(const Value& v, const std::string& where, Reader& r) {
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        if (*i < std::numeric_limits<std::int32_t>::min() || *i > std::numeric_limits<std::int32_t>::max()) {
            r.warn(where + ": an integer does not fit 32 bits, clamped");
        }
        return model::PropertyValue(static_cast<std::int32_t>(
            std::clamp<std::int64_t>(*i, std::numeric_limits<std::int32_t>::min(),
                                     std::numeric_limits<std::int32_t>::max())));
    }
    if (const auto* f = std::get_if<double>(&v.data)) {
        return model::PropertyValue(std::isfinite(*f) ? static_cast<float>(*f) : 0.0f);
    }
    if (const auto* s = std::get_if<std::string>(&v.data)) {
        return model::PropertyValue(*s);
    }
    if (const auto* b = std::get_if<bool>(&v.data)) {
        return model::PropertyValue(std::int32_t{*b ? 1 : 0});
    }
    r.warn(where + ": a property must be a number or a text");
    return std::nullopt;
}

std::optional<model::PropertyNode> node_from(const Table& t, int depth, const std::string& parent, Reader& r) {
    if (depth > kMaxTreeDepth || ++r.nodes > kMaxNodes) {
        r.warn(parent + ": too many or too deep nodes, the rest is left out");
        return std::nullopt;
    }
    model::PropertyNode node;
    node.name = r.text(t, "name", parent);
    const std::string where = parent + "/" + node.name;
    if (const Table* props = Reader::table(t.find("props"))) {
        for (const auto& [key, value] : props->entries) {
            if (auto p = property_from(value, where + "." + key, r)) {
                node.properties.push_back({key, std::move(*p)});
            }
        }
    }
    if (const Array* list = Reader::array(t.find("plist"))) {
        for (const Value& item : *list) {
            const Array* pair = std::get_if<Array>(&item.data);
            const auto* key = pair && pair->size() == 2 ? std::get_if<std::string>(&(*pair)[0].data) : nullptr;
            if (!key) {
                r.warn(where + ": plist needs [key, value] pairs");
                continue;
            }
            if (auto p = property_from((*pair)[1], where + "." + *key, r)) {
                node.properties.push_back({*key, std::move(*p)});
            }
        }
    }
    if (const Array* children = Reader::array(t.find("child"))) {
        for (const Value& c : *children) {
            if (const Table* ct = std::get_if<Table>(&c.data)) {
                if (auto child = node_from(*ct, depth + 1, where, r)) {
                    node.children.push_back(std::move(*child));
                }
            }
        }
    }
    if (const Array* groups = Reader::array(t.find("groups"))) {
        std::uint64_t sum = 0;
        std::vector<std::uint32_t> sizes;
        for (const Value& g : *groups) {
            const auto* i = std::get_if<std::int64_t>(&g.data);
            if (!i || *i < 0 || *i > 1 << 24) {
                sum = std::numeric_limits<std::uint64_t>::max();
                break;
            }
            sizes.push_back(static_cast<std::uint32_t>(*i));
            sum += static_cast<std::uint64_t>(*i);
        }
        if (sum == node.children.size()) {
            node.child_groups = std::move(sizes);
        } else {
            r.warn(where + ": groups do not add up to the children, ignored");
        }
    }
    return node;
}

// --- Lamps ------------------------------------------------------------------------------------------

constexpr const char* kGroupNames[] = {"standard", "brake", "blue", "head", "special",
                                       "traffic_green", "traffic_yellow", "traffic_red", "blinker_left",
                                       "blinker_right"};
constexpr const char* kScheduleNames[] = {"always", "night", "random_night"};

Value lamp_value(const model::Light& l) {
    Table t;
    t.set("id", std::int64_t{l.id});
    t.set("group", kGroupNames[static_cast<int>(l.group)]);
    if (l.schedule != model::LightSchedule::Always) {
        t.set("schedule", kScheduleNames[static_cast<int>(l.schedule)]);
    }
    if (l.states != 7) {
        t.set("states", std::int64_t{l.states});
    }
    t.set("position", vec_value(l.position));
    if (!(l.flash == model::Flash{})) {
        Table f;
        f.set("hz", short_double(l.flash.rate_hz));
        f.set("offset", short_double(l.flash.phase));
        f.set("cutoff", short_double(l.flash.threshold));
        f.set("full", l.flash.full);
        t.set("flash", Value(std::move(f)));
    }
    if (l.corona) {
        Table c;
        if (!l.corona->texture.empty()) {
            c.set("texture", l.corona->texture);
        }
        c.set("size", short_double(l.corona->size));
        t.set("corona", Value(std::move(c)));
    }
    Array polygons;
    for (const model::LitPolygon& p : l.polygons) {
        Table polygon;
        Array points;
        for (const Vec3& v : p.points) {
            points.push_back(vec_value(v));
        }
        polygon.set("points", Value(std::move(points)));
        polygon.set("color", color_value(p.color));
        if (p.blend != model::PolygonBlend::Brighten) {
            polygon.set("blend", p.blend == model::PolygonBlend::Glow ? "glow" : "darken");
        }
        if (!p.texture.empty()) {
            polygon.set("texture", p.texture);
        }
        polygons.emplace_back(std::move(polygon));
    }
    if (!polygons.empty()) {
        t.set("polygon", Value(std::move(polygons)));
    }
    if (l.glow) {
        Table quad;
        Array corners;
        for (const Vec3& v : l.glow->corners) {
            corners.push_back(vec_value(v));
        }
        quad.set("corners", Value(std::move(corners)));
        quad.set("color", color_value(l.glow->color));
        quad.set("texture", l.glow->texture);
        t.set("quad", Value(std::move(quad)));
    }
    return Value(std::move(t));
}

template <std::size_t N>
std::size_t index_of(const char* const (&names)[N], const std::string& s, std::size_t fallback) {
    for (std::size_t i = 0; i < N; ++i) {
        if (s == names[i]) {
            return i;
        }
    }
    return fallback;
}

model::Light lamp_from(const Table& t, std::size_t at, Reader& r) {
    const std::string where = "lamp " + std::to_string(at);
    model::Light l;
    l.id = static_cast<std::uint32_t>(std::clamp<std::int64_t>(r.integer(t, "id", 0, where), 0, 0x7fffffff));
    const std::string group = r.text(t, "group", where);
    l.group = static_cast<model::LightGroup>(index_of(kGroupNames, group, 0));
    if (!group.empty() && group != kGroupNames[static_cast<int>(l.group)]) {
        r.warn(where + ": unknown group \"" + group + "\"");
    }
    l.schedule = static_cast<model::LightSchedule>(index_of(kScheduleNames, r.text(t, "schedule", where), 0));
    l.states = static_cast<std::uint8_t>(std::clamp<std::int64_t>(r.integer(t, "states", 7, where), 0, 255));
    if (const Value* v = t.find("position")) {
        l.position = r.vec3(*v, where).value_or(Vec3{});
    }
    if (const Table* f = Reader::table(t.find("flash"))) {
        l.flash.rate_hz = std::clamp(r.real(*f, "hz", 0, where), 0.0f, 1000.0f);
        l.flash.phase = std::clamp(r.real(*f, "offset", 0, where), 0.0f, 1.0f);
        l.flash.threshold = std::clamp(r.real(*f, "cutoff", 0, where), 0.0f, 1.0f);
        const Value* full = f->find("full");
        const auto* b = full ? std::get_if<bool>(&full->data) : nullptr;
        l.flash.full = b ? *b : true;
    }
    if (const Table* c = Reader::table(t.find("corona"))) {
        l.corona = model::Corona{r.text(*c, "texture", where), std::clamp(r.real(*c, "size", 0, where), 0.0f, 4096.0f)};
    }
    if (const Array* polygons = Reader::array(t.find("polygon"))) {
        for (const Value& pv : *polygons) {
            const Table* pt = std::get_if<Table>(&pv.data);
            if (!pt || l.polygons.size() >= kMaxLampPolygons) {
                continue;
            }
            model::LitPolygon p;
            const Array* points = Reader::array(pt->find("points"));
            for (std::size_t i = 0; points && i < points->size() && i < kMaxLampPoints; ++i) {
                if (const auto v = r.vec3((*points)[i], where)) {
                    p.points.push_back(*v);
                }
            }
            p.color = r.color(*pt, where);
            const std::string blend = r.text(*pt, "blend", where);
            p.blend = blend == "glow"     ? model::PolygonBlend::Glow
                      : blend == "darken" ? model::PolygonBlend::Darken
                                          : model::PolygonBlend::Brighten;
            p.texture = r.text(*pt, "texture", where);
            if (p.points.size() >= 3) {
                l.polygons.push_back(std::move(p));
            } else {
                r.warn(where + ": a polygon needs three points");
            }
        }
    }
    if (const Table* q = Reader::table(t.find("quad"))) {
        const Array* corners = Reader::array(q->find("corners"));
        model::GroundGlow g;
        bool ok = corners && corners->size() == 4;
        for (std::size_t i = 0; ok && i < 4; ++i) {
            const auto v = r.vec3((*corners)[i], where);
            ok = v.has_value();
            g.corners[i] = v.value_or(Vec3{});
        }
        if (ok) {
            g.texture = r.text(*q, "texture", where);
            g.color = r.color(*q, where);
            l.glow = std::move(g);
        } else {
            r.warn(where + ": a quad needs four corners");
        }
    }
    return l;
}

// --- Keys, merging and differences --------------------------------------------------------------------

bool tree_array(std::string_view key) {
    return key == "node" || key == "child";
}

bool list_of_tables(const Value& v) {
    const auto* a = std::get_if<Array>(&v.data);
    return a && !a->empty() && std::all_of(a->begin(), a->end(), [](const Value& item) {
               return std::holds_alternative<Table>(item.data);
           });
}

std::string scalar_text(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        return std::to_string(*i);
    }
    if (const auto* s = std::get_if<std::string>(&v.data)) {
        return *s;
    }
    if (const auto* f = std::get_if<double>(&v.data)) {
        return std::to_string(*f);
    }
    return {};
}

// Order-insensitive for tables (a merge keeps the base's order of keys), ordered for lists.
bool same(const Value& a, const Value& b);

bool same_table(const Table& a, const Table& b) {
    if (a.entries.size() != b.entries.size()) {
        return false;
    }
    for (const auto& [key, value] : a.entries) {
        const Value* other = b.find(key);
        if (!other || !same(value, *other)) {
            return false;
        }
    }
    return true;
}

bool same(const Value& a, const Value& b) {
    if (a.data.index() != b.data.index()) {
        return false;
    }
    if (const auto* ta = std::get_if<Table>(&a.data)) {
        return same_table(*ta, std::get<Table>(b.data));
    }
    if (const auto* aa = std::get_if<Array>(&a.data)) {
        const auto& ab = std::get<Array>(b.data);
        return aa->size() == ab.size() && std::equal(aa->begin(), aa->end(), ab.begin(), same);
    }
    return a == b;
}

// The keys of a tree list ("Child#2", "Doors@0") computed from the nodes: by name and an identifying
// property, else by place among the siblings of that name.
std::vector<std::string> tree_keys(const Array& list, bool by_ident = true) {
    struct Item {
        std::string name, ident;
    };
    std::vector<Item> items;
    for (const Value& v : list) {
        const Table& t = std::get<Table>(v.data);
        Item it{t.get_string("name"), {}};
        if (const Table* props = by_ident ? Reader::table(t.find("props")) : nullptr) {
            for (const char* key : {"ID", "id", "Name", "name"}) {
                if (const Value* p = props->find(key)) {
                    it.ident = scalar_text(*p);
                    if (!it.ident.empty()) {
                        break;
                    }
                }
            }
        }
        items.push_back(std::move(it));
    }
    std::map<std::string, int> seen;
    for (const Item& it : items) {
        if (!it.ident.empty()) {
            ++seen[it.name + "#" + it.ident];
        }
    }
    std::vector<std::string> keys;
    std::map<std::string, int> ordinal;
    for (const Item& it : items) {
        const std::string with_ident = it.name + "#" + it.ident;
        if (!it.ident.empty() && seen[with_ident] == 1) {
            keys.push_back(with_ident);
        } else {
            keys.push_back(it.name + "@" + std::to_string(ordinal[it.name]));
        }
        ++ordinal[it.name];
    }
    return keys;
}

// The identity of an item of a generic list: its id, else its name, else its `legacy` id.
std::optional<std::string> item_identity(const Table& t) {
    for (const char* key : {"id", "name", "legacy"}) {
        if (const Value* v = t.find(key)) {
            std::string s = scalar_text(*v);
            if (!s.empty()) {
                if (const Value* index = t.find("index"); index && std::string_view(key) == "legacy") {
                    s += "/" + scalar_text(*index);
                }
                return std::string(key) + "=" + s;
            }
        }
    }
    return std::nullopt;
}

// The identities of a complete list, or nullopt when it has no usable ones (an item without or two
// with the same): such a list is replaced as a whole.
std::optional<std::vector<std::string>> list_keys(std::string_view array, const Array& list) {
    if (tree_array(array)) {
        // The top nodes are told apart by place: a variant may change the prototype's own Name.
        return tree_keys(list, array != "node");
    }
    std::vector<std::string> keys;
    std::set<std::string> seen;
    for (const Value& v : list) {
        const auto id = item_identity(std::get<Table>(v.data));
        if (!id || !seen.insert(*id).second) {
            return std::nullopt;
        }
        keys.push_back(*id);
    }
    return keys;
}

bool marker(std::string_view key) {
    return key == "key" || key == "drop" || key == "del" || key == "del_props" || key.ends_with("_order");
}

// A table without the markers of an override, which an added item must not carry.
Value strip(const Value& v, bool props);

Table strip_table(const Table& t, bool props) {
    Table out;
    for (const auto& [key, value] : t.entries) {
        if (!props && marker(key)) {
            continue;
        }
        out.entries.emplace_back(key, strip(value, key == "props"));
    }
    return out;
}

Value strip(const Value& v, bool props) {
    if (const auto* t = std::get_if<Table>(&v.data)) {
        return Value(strip_table(*t, props));
    }
    if (const auto* a = std::get_if<Array>(&v.data)) {
        Array out;
        for (const Value& item : *a) {
            const auto* it = std::get_if<Table>(&item.data);
            if (it) {
                const Value* drop = it->find("drop");
                if (drop && std::get_if<bool>(&drop->data) && std::get<bool>(drop->data)) {
                    continue;
                }
            }
            out.push_back(strip(item, false));
        }
        return Value(std::move(out));
    }
    return v;
}

Table merge_tables(const Table& base, const Table& over, bool props);

bool is_drop(const Table& t) {
    const Value* d = t.find("drop");
    const auto* b = d ? std::get_if<bool>(&d->data) : nullptr;
    return b && *b;
}

std::vector<std::string> string_list(const Table& t, std::string_view key) {
    std::vector<std::string> out;
    if (const Array* a = Reader::array(t.find(key))) {
        for (const Value& v : *a) {
            if (const auto* s = std::get_if<std::string>(&v.data)) {
                out.push_back(*s);
            }
        }
    }
    return out;
}

Value strings_value(const std::vector<std::string>& list) {
    Array a;
    for (const std::string& s : list) {
        a.emplace_back(s);
    }
    return Value(std::move(a));
}

// The list `over` changes in `base`, both of tables. `order`: from the parent's `<key>_order`.
Array merge_list(std::string_view key, const Array& base, const Array& over,
                 const std::vector<std::string>& order) {
    const auto keys = list_keys(key, base);
    if (!keys) {
        // No usable identities: the override replaces the list.
        return std::get<Array>(strip(Value(over), false).data);
    }
    Array result = base;
    std::vector<bool> removed(base.size(), false);
    Array added;
    for (const Value& v : over) {
        const Table& item = std::get<Table>(v.data);
        std::optional<std::string> id;
        if (tree_array(key)) {
            if (const Value* k = item.find("key")) {
                id = scalar_text(*k);
            }
        } else {
            id = item_identity(item);
        }
        std::size_t at = keys->size();
        if (id) {
            at = static_cast<std::size_t>(std::find(keys->begin(), keys->end(), *id) - keys->begin());
        }
        if (at < keys->size()) {
            if (is_drop(item)) {
                removed[at] = true;
            } else {
                result[at] = Value(merge_tables(std::get<Table>(base[at].data), item, false));
            }
        } else if (!is_drop(item)) {
            added.emplace_back(strip_table(item, false));
        }
    }
    Array out;
    std::vector<std::string> out_keys;
    for (std::size_t i = 0; i < result.size(); ++i) {
        if (!removed[i]) {
            out.push_back(std::move(result[i]));
            out_keys.push_back((*keys)[i]);
        }
    }
    for (std::size_t i = 0; i < added.size(); ++i) {
        out.push_back(std::move(added[i]));
        out_keys.push_back("+" + std::to_string(i));
    }
    if (!order.empty()) {
        Array sorted;
        std::vector<bool> used(out.size(), false);
        for (const std::string& want : order) {
            for (std::size_t i = 0; i < out.size(); ++i) {
                if (!used[i] && out_keys[i] == want) {
                    used[i] = true;
                    sorted.push_back(out[i]);
                    break;
                }
            }
        }
        for (std::size_t i = 0; i < out.size(); ++i) {
            if (!used[i]) {
                sorted.push_back(out[i]);
            }
        }
        out = std::move(sorted);
    }
    return out;
}

Table merge_tables(const Table& base, const Table& over, bool props) {
    Table result = base;
    for (const auto& [key, value] : over.entries) {
        if (!props && marker(key)) {
            continue;
        }
        const Value* old = result.find(key);
        const bool is_props = key == "props" && !props;
        if (const auto* t = std::get_if<Table>(&value.data); t && old && std::holds_alternative<Table>(old->data)) {
            result.set(key, Value(merge_tables(std::get<Table>(old->data), *t, is_props)));
        } else if (list_of_tables(value) && old && list_of_tables(*old)) {
            result.set(key, Value(merge_list(key, std::get<Array>(old->data), std::get<Array>(value.data),
                                             string_list(over, key + "_order"))));
        } else {
            result.set(key, strip(value, is_props));
        }
    }
    if (!props) {
        for (const std::string& key : string_list(over, "del")) {
            std::erase_if(result.entries, [&](const auto& e) { return e.first == key; });
        }
        if (const Value* props_value = result.find("props")) {
            if (const Table* pt = std::get_if<Table>(&props_value->data)) {
                Table filtered = *pt;
                for (const std::string& key : string_list(over, "del_props")) {
                    std::erase_if(filtered.entries, [&](const auto& e) { return e.first == key; });
                }
                result.set("props", Value(std::move(filtered)));
            }
        }
    }
    return result;
}

// The override that turns `base` into `x`; empty when they are the same.
Table diff_tables(const Table& base, const Table& x);

Array diff_list(std::string_view key, const Array& base, const Array& x, std::vector<std::string>& order,
                bool& changed) {
    const auto bkeys = list_keys(key, base);
    const auto xkeys = list_keys(key, x);
    changed = false;
    if (!bkeys || !xkeys) {
        changed = !same(Value(base), Value(x));
        return changed ? x : Array{};
    }
    Array out;
    std::vector<std::string> merged_keys; // what the merge gives, to see whether `order` is needed
    std::vector<std::string> x_keys;
    std::set<std::string> in_x(xkeys->begin(), xkeys->end());
    std::size_t added = 0;
    const auto marker_for = [&](Table& item, const std::string& id, const Table& source) {
        if (tree_array(key)) {
            item.entries.insert(item.entries.begin(), {"key", Value(id)});
        } else {
            for (const char* field : {"id", "name", "legacy", "index"}) {
                if (const Value* v = source.find(field)) {
                    if (std::string_view(field) == "index" && !source.find("legacy")) {
                        continue;
                    }
                    item.set(field, *v);
                }
            }
        }
    };
    for (std::size_t i = 0; i < xkeys->size(); ++i) {
        const Table& item = std::get<Table>(x[i].data);
        const auto it = std::find(bkeys->begin(), bkeys->end(), (*xkeys)[i]);
        if (it == bkeys->end()) {
            out.emplace_back(item);
            x_keys.push_back("+" + std::to_string(added++));
            changed = true;
            continue;
        }
        x_keys.push_back(*it);
        const Table& before = std::get<Table>(base[static_cast<std::size_t>(it - bkeys->begin())].data);
        Table d = diff_tables(before, item);
        if (!d.entries.empty()) {
            Table with_marker;
            marker_for(with_marker, *it, item);
            for (auto& e : d.entries) {
                with_marker.set(e.first, std::move(e.second));
            }
            out.emplace_back(std::move(with_marker));
            changed = true;
        }
    }
    for (std::size_t i = 0; i < bkeys->size(); ++i) {
        if (!in_x.contains((*bkeys)[i])) {
            Table gone;
            marker_for(gone, (*bkeys)[i], std::get<Table>(base[i].data));
            gone.set("drop", true);
            out.emplace_back(std::move(gone));
            changed = true;
        } else {
            merged_keys.push_back((*bkeys)[i]);
        }
    }
    for (std::size_t i = 0; i < added; ++i) {
        merged_keys.push_back("+" + std::to_string(i));
    }
    if (merged_keys != x_keys) {
        order = x_keys;
        changed = true;
    }
    return out;
}

Table diff_tables(const Table& base, const Table& x) {
    Table out;
    std::vector<std::string> gone;
    for (const auto& [key, value] : x.entries) {
        const Value* old = base.find(key);
        if (!old) {
            out.set(key, value);
        } else if (const auto* t = std::get_if<Table>(&value.data); t && std::holds_alternative<Table>(old->data)) {
            const Table& before = std::get<Table>(old->data);
            Table d;
            if (key == "props") {
                // Properties are replaced one by one, and listed in `del_props` when they are gone.
                for (const auto& [pkey, pvalue] : t->entries) {
                    const Value* bp = before.find(pkey);
                    if (!bp || !same(*bp, pvalue)) {
                        d.set(pkey, pvalue);
                    }
                }
                std::vector<std::string> removed;
                for (const auto& entry : before.entries) {
                    if (!t->find(entry.first)) {
                        removed.push_back(entry.first);
                    }
                }
                if (!removed.empty()) {
                    out.set("del_props", strings_value(removed));
                }
            } else {
                d = diff_tables(before, *t);
            }
            if (!d.entries.empty()) {
                out.set(key, Value(std::move(d)));
            }
        } else if (list_of_tables(value) && list_of_tables(*old)) {
            std::vector<std::string> order;
            bool changed = false;
            Array d = diff_list(key, std::get<Array>(old->data), std::get<Array>(value.data), order, changed);
            if (changed) {
                out.set(key, Value(std::move(d)));
                if (!order.empty()) {
                    out.set(key + "_order", strings_value(order));
                }
            }
        } else if (!same(value, *old)) {
            out.set(key, value);
        }
    }
    for (const auto& [key, value] : base.entries) {
        if (!x.find(key)) {
            if (key == "props") {
                std::vector<std::string> all;
                for (const auto& e : std::get<Table>(value.data).entries) {
                    all.push_back(e.first);
                }
                out.set("del_props", strings_value(all));
            } else {
                gone.push_back(key);
            }
        }
    }
    if (!gone.empty()) {
        out.set("del", strings_value(gone));
    }
    return out;
}

} // namespace

// (The anonymous helpers above are used by the public functions below.)

Table prototype_table(const model::PrototypeDefinition& p) {
    Table root;
    root.set("schema", kPrototypeSchema);
    root.set("kind", "prototype");
    if (!p.origin.empty()) {
        root.set("origin", p.origin);
    }
    if (!p.extends.empty()) {
        root.set("extends", p.extends);
    }
    if (!p.tree.path.empty()) {
        root.set("path", p.tree.path);
    }
    Array nodes;
    for (const model::PropertyNode& n : p.tree.root.children) {
        nodes.emplace_back(node_table(n));
    }
    if (!p.tree.root.child_groups.empty()) {
        Array groups;
        for (const std::uint32_t g : p.tree.root.child_groups) {
            groups.emplace_back(std::int64_t{g});
        }
        root.set("node_groups", Value(std::move(groups)));
    }
    if (!nodes.empty()) {
        root.set("node", Value(std::move(nodes)));
    }
    Array lamps;
    for (const model::Light& l : p.lamps) {
        lamps.push_back(lamp_value(l));
    }
    if (!lamps.empty()) {
        root.set("lamp", Value(std::move(lamps)));
    }
    if (!p.setup.empty() || p.setup.sync || !p.setup.blue_switch.empty() || !p.setup.patterns.empty()) {
        Table setup = light_setup_table(p.setup);
        if (const Value* lights = setup.find("lights")) {
            root.set("lights", *lights);
        }
    }
    return root;
}

Result<model::PrototypeDefinition> prototype_from_table(const Table& table, std::vector<std::string>* warnings) {
    if (table.get_string("kind") != "prototype") {
        return make_error("kind must be \"prototype\"");
    }
    const std::int64_t schema = table.get_int("schema", 0);
    if (schema < 1) {
        return make_error("schema = 1 is missing");
    }
    if (schema > kPrototypeSchema) {
        return make_error("schema " + std::to_string(schema) + " is newer than this engine reads (" +
                          std::to_string(kPrototypeSchema) + ")");
    }
    Reader r;
    r.warnings = warnings;
    model::PrototypeDefinition out;
    out.extends = table.get_string("extends");
    out.origin = table.get_string("origin");
    out.tree.path = table.get_string("path");
    if (const Array* nodes = Reader::array(table.find("node"))) {
        for (const Value& v : *nodes) {
            if (const Table* t = std::get_if<Table>(&v.data)) {
                if (auto node = node_from(*t, 1, "", r)) {
                    out.tree.root.children.push_back(std::move(*node));
                }
            }
        }
    }
    if (const Array* groups = Reader::array(table.find("node_groups"))) {
        std::uint64_t sum = 0;
        std::vector<std::uint32_t> sizes;
        for (const Value& g : *groups) {
            const auto* i = std::get_if<std::int64_t>(&g.data);
            if (!i || *i < 0 || *i > 1 << 24) {
                sum = std::numeric_limits<std::uint64_t>::max();
                break;
            }
            sizes.push_back(static_cast<std::uint32_t>(*i));
            sum += static_cast<std::uint64_t>(*i);
        }
        if (sum == out.tree.root.children.size()) {
            out.tree.root.child_groups = std::move(sizes);
        }
    }
    if (const Array* lamps = Reader::array(table.find("lamp"))) {
        for (const Value& v : *lamps) {
            const Table* t = std::get_if<Table>(&v.data);
            if (t && out.lamps.size() < kMaxLamps) {
                out.lamps.push_back(lamp_from(*t, out.lamps.size(), r));
            }
        }
    }
    if (const Value* lights = table.find("lights")) {
        Table root;
        root.set("schema", kLightSchema);
        root.set("kind", "lights");
        root.set("lights", *lights);
        auto setup = light_setup_from_table(root);
        if (!setup) {
            return make_error("lights: " + setup.error().message);
        }
        out.setup = std::move(setup->setup);
        for (const std::string& w : setup->warnings) {
            r.warn("lights: " + w);
        }
    }
    return out;
}

Result<Table> parse_prototype(std::string_view text) {
    if (text.size() > kMaxFileBytes) {
        return make_error("larger than 16 MiB");
    }
    auto parsed = read_table({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    if (!parsed) {
        return make_error(parsed.error().message);
    }
    if (parsed->get_string("kind") != "prototype") {
        return make_error("kind must be \"prototype\"");
    }
    const std::int64_t schema = parsed->get_int("schema", 0);
    if (schema < 1) {
        return make_error("schema = 1 is missing");
    }
    if (schema > kPrototypeSchema) {
        return make_error("schema " + std::to_string(schema) + " is newer than this engine reads (" +
                          std::to_string(kPrototypeSchema) + ")");
    }
    // Older schemas would be upgraded here (docs/editor-plan.md 3.3); 1 is the first.
    return parsed;
}

std::string prototype_extends(const Table& table) {
    return table.get_string("extends");
}

std::string write_prototype_table(const Table& table) {
    return write_toml_rows(table);
}

std::string write_prototype(const model::PrototypeDefinition& prototype) {
    return write_prototype_table(prototype_table(prototype));
}

Result<model::PrototypeDefinition> read_prototype(std::string_view text, std::vector<std::string>* warnings) {
    auto table = parse_prototype(text);
    if (!table) {
        return make_error(table.error().message);
    }
    if (!prototype_extends(*table).empty()) {
        return make_error("the prototype extends another: it needs that one to be read");
    }
    return prototype_from_table(*table, warnings);
}

Result<Table> resolve_prototype(const Table& base, const Table& own) {
    // Only the header of `own` is its own: extends, origin and the markers are consumed here.
    Table merged = merge_tables(base, own, false);
    auto definition = prototype_from_table(merged);
    if (!definition) {
        return make_error(definition.error().message);
    }
    definition->extends = own.get_string("extends");
    definition->origin = own.get_string("origin");
    return prototype_table(*definition);
}

Table diff_prototype(const Table& base, const Table& resolved) {
    Table body = diff_tables(base, resolved);
    Table out;
    out.set("schema", kPrototypeSchema);
    out.set("kind", "prototype");
    for (const char* key : {"origin", "extends"}) {
        if (const Value* v = resolved.find(key)) {
            out.set(key, *v);
        }
    }
    for (auto& [key, value] : body.entries) {
        if (key != "schema" && key != "kind" && key != "origin" && key != "extends") {
            out.set(key, std::move(value));
        }
    }
    return out;
}

std::vector<std::string> own_property_paths(const Table& base, const Table& resolved) {
    std::vector<std::string> out;
    struct Walk {
        std::vector<std::string>& out;
        void nodes(const Array* b, const Array& x, const std::string& path) {
            const bool by_ident = !path.empty();
            const auto xkeys = tree_keys(x, by_ident);
            std::optional<std::vector<std::string>> bkeys;
            if (b) {
                bkeys = tree_keys(*b, by_ident);
            }
            for (std::size_t i = 0; i < x.size(); ++i) {
                const Table& xt = std::get<Table>(x[i].data);
                const Table* bt = nullptr;
                if (bkeys) {
                    const auto it = std::find(bkeys->begin(), bkeys->end(), xkeys[i]);
                    if (it != bkeys->end()) {
                        bt = &std::get<Table>((*b)[static_cast<std::size_t>(it - bkeys->begin())].data);
                    }
                }
                const std::string here = path + (path.empty() ? "" : "/") + xkeys[i];
                if (const Table* props = Reader::table(xt.find("props"))) {
                    const Table* bprops = bt ? Reader::table(bt->find("props")) : nullptr;
                    for (const auto& [key, value] : props->entries) {
                        const Value* old = bprops ? bprops->find(key) : nullptr;
                        if (!old || !same(*old, value)) {
                            out.push_back(here + "/" + key);
                        }
                    }
                }
                if (const Array* children = Reader::array(xt.find("child"))) {
                    nodes(bt ? Reader::array(bt->find("child")) : nullptr, *children, here);
                }
            }
        }
    };
    Walk walk{out};
    if (const Array* x = Reader::array(resolved.find("node"))) {
        walk.nodes(Reader::array(base.find("node")), *x, "");
    }
    return out;
}

std::vector<std::string> child_keys(const model::PropertyNode& parent, bool top) {
    Array shallow;
    for (const model::PropertyNode& c : parent.children) {
        model::PropertyNode bare;
        bare.name = c.name;
        bare.properties = c.properties;
        shallow.emplace_back(node_table(bare));
    }
    return tree_keys(shallow, !top);
}

std::optional<model::PropertyValue> property_at(const Table& table, std::string_view path) {
    const std::size_t last = path.find_last_of('/');
    if (last == std::string_view::npos) {
        return std::nullopt;
    }
    const std::string key(path.substr(last + 1));
    const Array* list = Reader::array(table.find("node"));
    const Table* node = nullptr;
    std::size_t start = 0;
    bool top = true;
    for (;;) {
        const std::size_t end = std::min(path.find('/', start), last);
        const std::string wanted(path.substr(start, end - start));
        if (!list) {
            return std::nullopt;
        }
        const auto keys = tree_keys(*list, !top);
        const auto it = std::find(keys.begin(), keys.end(), wanted);
        if (it == keys.end()) {
            return std::nullopt;
        }
        node = &std::get<Table>((*list)[static_cast<std::size_t>(it - keys.begin())].data);
        list = Reader::array(node->find("child"));
        top = false;
        if (end >= last) {
            break;
        }
        start = end + 1;
    }
    const Table* props = node ? Reader::table(node->find("props")) : nullptr;
    const Value* v = props ? props->find(key) : nullptr;
    if (!v) {
        return std::nullopt;
    }
    Reader quiet;
    return property_from(*v, "", quiet);
}

std::string native_prototype_path(std::string_view path) {
    for (const std::string_view ext : {std::string_view(kPrototypeExtension), std::string_view(".e4p"),
                                       std::string_view(".e3p")}) {
        if (path.size() >= ext.size()) {
            std::string tail(path.substr(path.size() - ext.size()));
            std::transform(tail.begin(), tail.end(), tail.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (tail == ext) {
                return std::string(path.substr(0, path.size() - ext.size())) + kPrototypeExtension;
            }
        }
    }
    return std::string(path) + kPrototypeExtension;
}

} // namespace oe::codec::native

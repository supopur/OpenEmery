#include "oe/codec/native/material.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <set>

namespace oe::codec::native {
namespace {

using model::MapRef;
using model::SurfaceMaterial;

constexpr std::size_t kMaxFile = 256 * 1024;
constexpr int kMaxDepth = 8;
constexpr std::size_t kMaxLayers = 4;

constexpr std::array<std::string_view, 5> kTypes{"standard", "car_paint", "glass", "foliage", "layered"};
constexpr std::array<std::string_view, 3> kAlpha{"opaque", "cutout", "blend"};
constexpr std::array<std::string_view, 3> kBreakUp{"off", "natural", "patterned"};

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string folder_of(std::string_view path) {
    const auto at = path.find_last_of("/\\");
    return at == std::string_view::npos ? std::string() : std::string(path.substr(0, at + 1));
}

// "a/./b/../c" -> "a/c"; never above the root.
std::string tidy(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    std::vector<std::string> parts;
    for (std::size_t at = 0; at <= path.size();) {
        const auto end = std::min(path.find('/', at), path.size());
        const std::string part = path.substr(at, end - at);
        if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        at = end + 1;
    }
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : "/") + part;
    return out;
}

std::optional<double> number(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) return static_cast<double>(*i);
    if (const auto* d = std::get_if<double>(&v.data); d && std::isfinite(*d)) return *d;
    return std::nullopt;
}

struct Reader {
    std::string file;
    const MaterialExists& exists;
    std::vector<std::string>* warnings;

    void warn(const std::string& text) const {
        if (warnings && warnings->size() < 64) warnings->push_back(file + ": " + text);
    }

    std::string whole(const std::string& path) const {
        if (path.empty() || path.find(':') != std::string::npos) return path; // a device says where
        const std::string beside = tidy(folder_of(file) + path);
        const std::string root = tidy(path);
        return !exists || exists(beside) || !exists(root) ? beside : root;
    }

    MapRef map(const std::string& text) const {
        MapRef out{text, 0};
        if (const auto n = text.size(); n > 2 && text[n - 2] == ':') { // "arm.png:g"
            const char c = lower(text.substr(n - 1))[0];
            if (c == 'r' || c == 'g' || c == 'b' || c == 'a') {
                out = {text.substr(0, n - 2), c};
            }
        }
        out.path = whole(out.path);
        return out;
    }

    void value(const std::string& key, const Value& v, float& to, double low, double high) const {
        const auto n = number(v);
        if (!n) return warn(key + " must be a number");
        if (*n < low || *n > high) warn(key + " is out of range and was cut");
        to = static_cast<float>(std::clamp(*n, low, high));
    }

    // A list of `count` numbers; one number fills them all where `spread`.
    void values(const std::string& key, const Value& v, float* to, std::size_t least, std::size_t most, double low,
                double high, bool spread = false) const {
        if (spread && number(v)) {
            for (std::size_t i = 0; i < most; ++i) value(key, v, to[i], low, high);
            return;
        }
        const auto* list = std::get_if<Array>(&v.data);
        if (!list || list->size() < least || list->size() > most) {
            return warn(key + " must be a list of " + std::to_string(most) + " numbers");
        }
        for (std::size_t i = 0; i < list->size(); ++i) value(key, (*list)[i], to[i], low, high);
    }

    void flag(const std::string& key, const Value& v, bool& to) const {
        if (const auto* b = std::get_if<bool>(&v.data)) to = *b;
        else warn(key + " must be true or false");
    }

    template <typename E, std::size_t N>
    void choice(const std::string& key, const Value& v, E& to, const std::array<std::string_view, N>& names) const {
        const auto* s = std::get_if<std::string>(&v.data);
        for (std::size_t i = 0; s && i < N; ++i) {
            if (lower(*s) == names[i]) {
                to = static_cast<E>(i);
                return;
            }
        }
        warn("unknown " + key);
    }

    void apply(const Table& root, SurfaceMaterial& m) const {
        const bool had_metallic_map = !m.metallic.empty();
        const bool had_emission_map = !m.emission.empty();
        bool metallic_said = false;
        for (const auto& [key, v] : root.entries) {
            if (key == "schema" || key == "kind" || key == "extends") {
            } else if (key == "type") {
                choice(key, v, m.type, kTypes);
            } else if (key == "layers") {
                layers(v, m);
            } else if (const auto* t = std::get_if<Table>(&v.data);
                       t && (key == "maps" || key == "surface" || key == "mapping")) {
                for (const auto& [name, x] : t->entries) {
                    if (key == "maps") {
                        maps(name, x, m);
                    } else if (key == "surface") {
                        metallic_said |= name == "metallic";
                        surface(name, x, m);
                    } else {
                        mapping(name, x, m);
                    }
                }
            } else {
                warn("unknown key " + key);
            }
        }
        if (!m.metallic.empty() && !had_metallic_map && !metallic_said) m.metallic_value = 1;
        // Only where this file brings the first emission map: a parent's 0 stays.
        if (!m.emission.empty() && !had_emission_map && m.emission_strength == 0 && !said(root, "emission_strength")) {
            m.emission_strength = 1;
        }
        if (m.roughness_min > m.roughness_max) std::swap(m.roughness_min, m.roughness_max);
    }

    static bool said(const Table& root, std::string_view key) {
        const Value* s = root.find("surface");
        const auto* t = s ? std::get_if<Table>(&s->data) : nullptr;
        return t && t->find(key);
    }

    void maps(const std::string& name, const Value& v, SurfaceMaterial& m) const {
        const auto* s = std::get_if<std::string>(&v.data);
        if (!s) return warn(name + " must be a file");
        MapRef* to = name == "base_color"  ? &m.base_color
                     : name == "normal"    ? &m.normal
                     : name == "roughness" ? &m.roughness
                     : name == "metallic"  ? &m.metallic
                     : name == "height"    ? &m.height
                     : name == "occlusion" ? &m.occlusion
                     : name == "alpha"     ? &m.alpha
                     : name == "emission"  ? &m.emission
                                           : nullptr;
        if (!to) return warn("unknown map " + name);
        *to = s->empty() ? MapRef{} : map(*s); // "" takes an inherited map away
    }

    void surface(const std::string& k, const Value& v, SurfaceMaterial& m) const {
        if (k == "color") values(k, v, &m.color.x, 3, 4, 0, 1);
        else if (k == "roughness") value(k, v, m.roughness_value, 0, 1);
        else if (k == "roughness_range") {
            float r[2] = {m.roughness_min, m.roughness_max};
            values(k, v, r, 2, 2, 0, 1);
            m.roughness_min = r[0];
            m.roughness_max = r[1];
        } else if (k == "gloss") flag(k, v, m.gloss);
        else if (k == "metallic") value(k, v, m.metallic_value, 0, 1);
        else if (k == "occlusion") value(k, v, m.occlusion_strength, 0, 1);
        else if (k == "normal_strength") value(k, v, m.normal_strength, 0, 4);
        else if (k == "normal_format") {
            int which = m.normal_directx ? 1 : 0;
            choice(k, v, which, std::array<std::string_view, 2>{"opengl", "directx"});
            m.normal_directx = which == 1;
        } else if (k == "height_cm") value(k, v, m.height_cm, 0, 50);
        else if (k == "height_level") value(k, v, m.height_level, 0, 1);
        else if (k == "ior") value(k, v, m.ior, 1, 3);
        else if (k == "emission_color") values(k, v, &m.emission_color.x, 3, 3, 0, 1);
        else if (k == "emission_strength") value(k, v, m.emission_strength, 0, 100);
        else if (k == "coat") value(k, v, m.coat, 0, 1);
        else if (k == "coat_roughness") value(k, v, m.coat_roughness, 0, 1);
        else if (k == "flakes") value(k, v, m.flakes, 0, 1);
        else if (k == "translucency") value(k, v, m.translucency, 0, 1);
        else if (k == "absorbs") value(k, v, m.absorbs, 0, 1);
        else if (k == "alpha") choice(k, v, m.alpha_mode, kAlpha);
        else if (k == "alpha_cutoff") value(k, v, m.alpha_cutoff, 0.01, 1);
        else warn("unknown value " + k);
    }

    void mapping(const std::string& k, const Value& v, SurfaceMaterial& m) const {
        if (k == "size_m") values(k, v, m.size_m, 2, 2, 0.02, 1000, true);
        else if (k == "rotation") {
            float r = 0;
            value(k, v, r, -360000, 360000);
            m.rotation = std::remainder(r, 360.0f);
        } else if (k == "uv_scale") values(k, v, &m.uv_scale.x, 2, 2, -1000, 1000, true);
        else if (k == "uv_offset") values(k, v, &m.uv_offset.x, 2, 2, -1000, 1000);
        else if (k == "break_up") choice(k, v, m.break_up, kBreakUp);
        else if (k == "seamless") flag(k, v, m.seamless);
        else if (k == "edge_blend") value(k, v, m.edge_blend, 0, 1);
        else if (k == "resolution") {
            float r = 0;
            value(k, v, r, 0, 8192);
            m.resolution = static_cast<std::uint32_t>(r);
        } else warn("unknown mapping " + k);
    }

    void layers(const Value& v, SurfaceMaterial& m) const {
        const auto* list = std::get_if<Array>(&v.data);
        if (!list) return warn("layers must be a list of tables");
        m.layers.clear();
        for (const Value& entry : *list) {
            const auto* t = std::get_if<Table>(&entry.data);
            if (!t || t->get_string("material").empty()) {
                warn("a layer needs a material");
                continue;
            }
            if (m.layers.size() == kMaxLayers) return warn("more than 4 layers: the rest are left out");
            model::MaterialLayer layer;
            layer.material = whole(t->get_string("material"));
            if (const std::string mask = t->get_string("mask"); !mask.empty()) layer.mask = map(mask);
            if (const Value* x = t->find("amount")) value("amount", *x, layer.amount, 0, 1);
            if (const Value* x = t->find("height_blend")) value("height_blend", *x, layer.height_blend, 0, 1);
            m.layers.push_back(std::move(layer));
        }
    }
};

Result<Table> table_of(ByteView data) {
    if (data.size() > kMaxFile) return make_error("larger than 256 KiB");
    auto table = read_table(data);
    if (!table) return table;
    if (const std::string kind = table->get_string("kind"); kind != "material") return make_error("not a material");
    if (table->get_int("schema") > 1) return make_error("made by a newer version of OpenEmery");
    return table;
}

Result<void> read_into(const std::string& file, const MaterialReader& read, const MaterialExists& exists,
                       std::vector<std::string>* warnings, std::set<std::string>& seen, SurfaceMaterial& out) {
    if (!seen.insert(lower(file)).second) return make_error("materials extend each other in a circle");
    if (seen.size() > kMaxDepth) return make_error("extends more than 8 deep");
    const auto data = read(file);
    if (!data) return data.error();
    const auto table = table_of(*data);
    if (!table) return table.error();
    const Reader reader{file, exists, warnings};
    if (std::string parent = table->get_string("extends"); !parent.empty()) {
        if (!is_material_path(parent)) parent += kMaterialSuffix;
        parent = reader.whole(parent);
        if (auto r = read_into(parent, read, exists, warnings, seen, out); !r) {
            return make_error(parent + ": " + r.error().message);
        }
    }
    reader.apply(*table, out);
    return {};
}

} // namespace

bool is_material_path(std::string_view path) {
    const std::string s = lower(path);
    return s.ends_with(kMaterialSuffix);
}

std::string material_name(std::string_view path) {
    const auto at = path.find_last_of("/\\:");
    if (at != std::string_view::npos) path.remove_prefix(at + 1);
    if (is_material_path(path)) path.remove_suffix(kMaterialSuffix.size());
    return std::string(path);
}

Result<SurfaceMaterial> read_material(const std::string& file, const MaterialReader& read,
                                      const MaterialExists& exists, std::vector<std::string>* warnings) {
    SurfaceMaterial out;
    std::set<std::string> seen;
    if (auto r = read_into(file, read, exists, warnings, seen, out); !r) return r.error();
    return out;
}

std::string material_parent(ByteView data) {
    const auto table = table_of(data);
    return table ? table->get_string("extends") : std::string();
}

Result<std::vector<MaterialSlot>> read_material_slots(ByteView data) {
    if (data.size() > kMaxFile) return make_error("larger than 256 KiB");
    const auto table = read_table(data);
    if (!table) return table.error();
    if (table->get_string("kind") != "material_slots") return make_error("not a list of material slots");
    if (table->get_int("schema") > 1) return make_error("made by a newer version of OpenEmery");
    std::vector<MaterialSlot> out;
    const Value* slots = table->find("slots");
    const auto* t = slots ? std::get_if<Table>(&slots->data) : nullptr;
    if (!t) return out;
    for (const auto& [name, v] : t->entries) {
        const auto* path = std::get_if<std::string>(&v.data);
        if (!path || !is_material_path(*path)) return make_error("slot " + name + " must name an .oemat.toml file");
        out.push_back({name, *path});
    }
    return out;
}

std::string write_material_slots(const std::vector<MaterialSlot>& slots) {
    Table root, t;
    root.set("schema", 1);
    root.set("kind", "material_slots");
    for (const auto& s : slots) t.set(s.slot, s.material);
    root.set("slots", std::move(t));
    return write_toml(root);
}

std::string slot_material(const std::vector<MaterialSlot>& slots, std::string_view name, std::size_t index) {
    const std::string wanted = lower(name), number = std::to_string(index);
    std::string by_number;
    for (const auto& s : slots) {
        if (!wanted.empty() && lower(s.slot) == wanted) return s.material;
        if (s.slot == number) by_number = s.material;
    }
    return by_number;
}

std::string write_material(const SurfaceMaterial& m, const std::string& file, const std::string& extends,
                           const SurfaceMaterial* parent) {
    const SurfaceMaterial fresh;
    const SurfaceMaterial& base = parent ? *parent : fresh;
    const std::string folder = folder_of(file);
    // Shortest text that reads back as the same float, so that 0.1 is not 0.10000000149.
    const auto num = [](float v) { return Value(std::round(static_cast<double>(v) * 1e5) / 1e5); };
    const auto list = [&](const float* v, std::size_t n) {
        Array a;
        for (std::size_t i = 0; i < n; ++i) a.push_back(num(v[i]));
        return Value(std::move(a));
    };
    const auto path = [&](const std::string& p) {
        return !folder.empty() && lower(p).starts_with(lower(folder)) ? p.substr(folder.size()) : p;
    };
    const auto ref = [&](const MapRef& r) { return path(r.path) + (r.channel ? std::string(":") + r.channel : ""); };

    Table root;
    root.set("schema", 1);
    root.set("kind", "material");
    if (!extends.empty()) root.set("extends", path(extends));
    if (m.type != base.type || !parent) root.set("type", std::string(kTypes[static_cast<std::size_t>(m.type)]));

    Table maps;
    const std::pair<const char*, MapRef SurfaceMaterial::*> kMaps[] = {
        {"base_color", &SurfaceMaterial::base_color}, {"normal", &SurfaceMaterial::normal},
        {"roughness", &SurfaceMaterial::roughness},   {"metallic", &SurfaceMaterial::metallic},
        {"height", &SurfaceMaterial::height},         {"occlusion", &SurfaceMaterial::occlusion},
        {"alpha", &SurfaceMaterial::alpha},           {"emission", &SurfaceMaterial::emission}};
    for (const auto& [name, field] : kMaps) {
        if (!(m.*field == base.*field)) maps.set(name, ref(m.*field));
    }
    if (!maps.entries.empty()) root.set("maps", std::move(maps));

    Table s;
    const auto put = [&](const char* name, float v, float was) {
        if (v != was) s.set(name, num(v));
    };
    if (!(m.color == base.color)) s.set("color", list(&m.color.x, 4));
    put("roughness", m.roughness_value, base.roughness_value);
    if (m.roughness_min != base.roughness_min || m.roughness_max != base.roughness_max) {
        const float r[2] = {m.roughness_min, m.roughness_max};
        s.set("roughness_range", list(r, 2));
    }
    if (m.gloss != base.gloss) s.set("gloss", m.gloss);
    // A new metallic map reads as 1 without a value (Reader::apply).
    put("metallic", m.metallic_value, !m.metallic.empty() && base.metallic.empty() ? 1.0f : base.metallic_value);
    put("occlusion", m.occlusion_strength, base.occlusion_strength);
    put("normal_strength", m.normal_strength, base.normal_strength);
    if (m.normal_directx != base.normal_directx) s.set("normal_format", m.normal_directx ? "directx" : "opengl");
    put("height_cm", m.height_cm, base.height_cm);
    put("height_level", m.height_level, base.height_level);
    put("ior", m.ior, base.ior);
    if (!(m.emission_color == base.emission_color)) s.set("emission_color", list(&m.emission_color.x, 3));
    put("emission_strength", m.emission_strength,
        !m.emission.empty() && base.emission.empty() && base.emission_strength == 0 ? 1.0f : base.emission_strength);
    put("coat", m.coat, base.coat);
    put("coat_roughness", m.coat_roughness, base.coat_roughness);
    put("flakes", m.flakes, base.flakes);
    put("translucency", m.translucency, base.translucency);
    put("absorbs", m.absorbs, base.absorbs);
    if (m.alpha_mode != base.alpha_mode) s.set("alpha", std::string(kAlpha[static_cast<std::size_t>(m.alpha_mode)]));
    put("alpha_cutoff", m.alpha_cutoff, base.alpha_cutoff);
    if (!s.entries.empty()) root.set("surface", std::move(s));

    Table map;
    if (m.size_m[0] != base.size_m[0] || m.size_m[1] != base.size_m[1] || !parent) map.set("size_m", list(m.size_m, 2));
    if (m.rotation != base.rotation) map.set("rotation", num(m.rotation));
    if (!(m.uv_scale == base.uv_scale)) map.set("uv_scale", list(&m.uv_scale.x, 2));
    if (!(m.uv_offset == base.uv_offset)) map.set("uv_offset", list(&m.uv_offset.x, 2));
    if (m.break_up != base.break_up) map.set("break_up", std::string(kBreakUp[static_cast<std::size_t>(m.break_up)]));
    if (m.seamless != base.seamless) map.set("seamless", m.seamless);
    if (m.edge_blend != base.edge_blend) map.set("edge_blend", num(m.edge_blend));
    if (m.resolution != base.resolution) map.set("resolution", static_cast<std::int64_t>(m.resolution));
    if (!map.entries.empty()) root.set("mapping", std::move(map));

    if (m.layers != base.layers) {
        Array layers;
        for (const auto& layer : m.layers) {
            Table t;
            t.set("material", path(layer.material));
            if (!layer.mask.empty()) t.set("mask", ref(layer.mask));
            if (layer.amount != 1) t.set("amount", num(layer.amount));
            if (layer.height_blend != 0.5f) t.set("height_blend", num(layer.height_blend));
            layers.push_back(Value(std::move(t)));
        }
        root.set("layers", std::move(layers));
    }
    return write_toml(root);
}

} // namespace oe::codec::native

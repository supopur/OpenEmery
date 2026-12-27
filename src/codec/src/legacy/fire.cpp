#include "oe/codec/legacy/fire.hpp"

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/core/parallel.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <optional>
#include <vector>
#include <string_view>

namespace oe::codec::legacy {
namespace {

char lower_char(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ci(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lower_char(x) == lower_char(y); });
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), lower_char);
    return s;
}

const model::PropertyNode* find_child_ci(const model::PropertyNode& n, std::string_view name) {
    for (const auto& c : n.children) {
        if (equal_ci(c.name, name)) {
            return &c;
        }
    }
    return nullptr;
}

std::optional<std::string> get_string_ci(const model::PropertyNode& n, std::string_view key) {
    for (const auto& p : n.properties) {
        if (equal_ci(p.key, key)) {
            return model::to_string(p.value);
        }
    }
    return std::nullopt;
}

std::optional<model::FireClass> opt_fire_class(const model::PropertyNode& n, std::size_t* bad_values = nullptr) {
    const auto s = get_string_ci(n, "fireclass");
    if (!s || s->empty()) {
        return std::nullopt;
    }
    const auto cls = model::parse_fire_class(*s);
    if (!cls && bad_values) {
        ++(*bad_values);
    }
    return cls;
}

std::optional<Bytes> from_hex(std::string_view hex) {
    if (hex.size() % 2 != 0) {
        return std::nullopt;
    }
    Bytes out(hex.size() / 2);
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        c = lower_char(c);
        return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = digit(hex[2 * i]), lo = digit(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return out;
}

float f32_at(const Bytes& b, std::size_t offset) {
    std::uint32_t bits = 0;
    for (int i = 0; i < 4; ++i) {
        bits |= static_cast<std::uint32_t>(b[offset + static_cast<std::size_t>(i)]) << (8 * i);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

} // namespace

Result<FireMaterialsResult> read_fire_materials(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = find_child_ci(doc->root, "Materials");
    if (!root) {
        return make_error("no <Materials> element");
    }
    FireMaterialsResult out;
    for (const auto& n : root->children) {
        if (!equal_ci(n.name, "material")) {
            continue;
        }
        model::FireMaterial m;
        m.name = n.get_string("name").value_or("");
        auto number = [&](std::string_view key) {
            if (auto v = n.get_float(key)) {
                return *v;
            }
            ++out.bad_values;
            return 0.0f;
        };
        m.ignition_heat = number("combustion");
        m.heat_output = number("maxtemp");
        m.burn_time = number("burntime");
        m.growth_time = number("chargetime");
        m.cooling = number("cooling");
        m.heat_resistance = number("heatres");
        m.force = number("force");
        m.force_radius = number("forceradius");
        m.explodes = number("explode") != 0;
        m.fire_class = opt_fire_class(n, &out.bad_values);
        out.materials.materials.push_back(std::move(m));
    }
    return out;
}

model::FirePrototype fire_prototype(const model::PropertyDocument& doc) {
    model::FirePrototype out;
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto) {
        return out;
    }
    // Material and SmokeLevelDuration sit on the Prototype node or on its type node
    // (Vehicle, Person); take the first found.
    auto scan = [&](const model::PropertyNode& n) {
        if (out.material.empty()) {
            if (auto m = n.get_string("Material")) {
                out.material = *m;
            }
        }
        if (!out.fire_class) {
            out.fire_class = opt_fire_class(n);
        }
        if (out.smoke_level_duration == 0) {
            if (auto s = n.get_float("SmokeLevelDuration")) {
                out.smoke_level_duration = *s;
            }
        }
    };
    scan(*proto);
    for (const auto& c : proto->children) {
        if (!equal_ci(c.name, "FireChild") && !equal_ci(c.name, "Children")) {
            scan(c);
        }
    }
    out.has_half_burned_model = !proto->get_string("HalfBurnedModelName").value_or("").empty();
    out.has_full_burned_model = !proto->get_string("FullBurnedModelName").value_or("").empty();
    // FireChild nodes sit in the Prototype's Children node, next to the Child nodes
    // (attached prototypes); a few files may have them directly under Prototype.
    std::vector<const model::PropertyNode*> fire_children;
    for (const auto& c : proto->children) {
        if (equal_ci(c.name, "FireChild")) {
            fire_children.push_back(&c);
        } else if (equal_ci(c.name, "Children")) {
            for (const auto& k : c.children) {
                if (equal_ci(k.name, "FireChild")) {
                    fire_children.push_back(&k);
                }
            }
        }
    }
    for (const model::PropertyNode* cp : fire_children) {
        const model::PropertyNode& c = *cp;
        model::FireChildSpec f;
        f.name = c.get_string("Name").value_or("");
        f.id = static_cast<std::uint32_t>(c.get_int("ID").value_or(0));
        f.position = {c.get_float("PosX").value_or(0), c.get_float("PosY").value_or(0),
                      c.get_float("PosZ").value_or(0)};
        f.inner_radius = std::max(0.0f, c.get_float("InnerRadius").value_or(0));
        f.outer_radius = std::max(f.inner_radius, c.get_float("OuterRadius").value_or(0));
        f.material = c.get_string("Material").value_or("");
        f.fire_class = opt_fire_class(c);
        f.inside = c.get_int("Inhouse").value_or(0) != 0;
        f.unlink = c.get_int("Unlink").value_or(0) != 0;
        for (const auto& effect : c.children) {
            const bool small = equal_ci(effect.name, "SmallFire");
            if (!small && !equal_ci(effect.name, "LargeFire")) continue;
            auto& stage = small ? f.effects.small : f.effects.large;
            auto name = effect.get_string("Effect").value_or("");
            if (name.empty() || stage.size() >= 64) continue;
            const auto num = [&](const char* key) {
                const float v = effect.get_float(key).value_or(0);
                return std::isfinite(v) && std::abs(v) < 1e7f ? v : 0.0f;
            };
            stage.push_back({lower(name), {num("PosX"), num("PosY"), num("PosZ")},
                              {num("RotX"), num("RotY"), num("RotZ")}});
        }
        out.children.push_back(std::move(f));
    }
    return out;
}

std::unordered_map<std::string, model::FirePrototype> fire_prototypes(const FileReader& read,
                                                                      const model::Map& map) {
    std::unordered_map<std::string, model::FirePrototype> out;
    std::unordered_map<std::string, bool> tried;
    struct Wanted {
        std::string key;
        const std::string* path;
        std::optional<model::FirePrototype> made;
    };
    std::vector<Wanted> wanted; // each once, in map order
    const auto add = [&](const std::string& path) {
        if (path.empty()) {
            return;
        }
        std::string key = lower(path);
        if (tried.emplace(key, true).second) {
            wanted.push_back({std::move(key), &path, {}});
        }
    };
    for (const auto& o : map.objects) {
        add(o.prototype);
    }
    for (const auto& e : map.entities) {
        if (e.kind == model::MapEntityKind::SpawnPoint) {
            for (const auto& c : e.spawns) {
                add(c.prototype);
            }
        }
    }
    parallel_for(
        wanted.size(),
        [&](std::size_t i) {
            if (const auto doc = read_prototype_tree(read, *wanted[i].path)) {
                wanted[i].made = fire_prototype(*doc);
            }
        },
        8);
    for (Wanted& w : wanted) {
        if (w.made) {
            out.emplace(std::move(w.key), std::move(*w.made));
        }
    }
    return out;
}

std::vector<model::InitialFire> initial_fires(
    const model::Map& map, const std::unordered_map<std::string, model::FirePrototype>& prototypes) {
    std::vector<model::InitialFire> result;
    for (std::size_t i = 0; i < map.objects.size(); ++i) {
        const auto& object = map.objects[i];
        // Historical extra key retained for round trips and previously imported maps.
        const auto* p = object.extra.find("lights");
        const auto* hex = p ? std::get_if<std::string>(&p->value) : nullptr;
        if (!hex || hex->empty()) continue;
        const auto proto = prototypes.find(lower(object.prototype));
        if (proto == prototypes.end()) continue;
        const auto bytes = from_hex(*hex);
        if (!bytes || bytes->size() % 6 != 0) continue;
        ByteReader records(*bytes);
        const auto& children = proto->second.children;
        while (records.remaining() >= 6) {
            const auto id = *records.u32();
            const auto active = *records.u8();
            const auto burning = *records.u8();
            if (active > 1 || burning > 1) continue;
            const auto child = std::ranges::find(children, id, &model::FireChildSpec::id);
            if (child != children.end()) {
                result.push_back({i, static_cast<std::size_t>(child - children.begin()), active != 0,
                                  active != 0 && burning != 0});
            }
        }
    }
    return result;
}

std::vector<model::MapFireObject> map_fire_objects(const model::Map& map) {
    // The record's first 48 bytes (kept as "b48"): bounds (6 f32), u32 0x104, the
    // position (3 f32), the inner and outer radius (f32 each). Checked on the
    // FireObjects of the base maps: the inner radius is half the bounds' width.
    std::vector<model::MapFireObject> out;
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::FireObject) {
            continue;
        }
        const model::Property* p = e.extra.find("b48");
        const auto* hex = p ? std::get_if<std::string>(&p->value) : nullptr;
        const auto bytes = hex ? from_hex(*hex) : std::nullopt;
        if (!bytes || bytes->size() != 48) {
            continue;
        }
        model::MapFireObject f;
        f.id = e.id;
        f.name = e.name;
        f.position = {f32_at(*bytes, 28), f32_at(*bytes, 32), f32_at(*bytes, 36)};
        f.inner_radius = f32_at(*bytes, 40);
        f.outer_radius = f32_at(*bytes, 44);
        f.material = e.reference;
        f.fire_class = opt_fire_class(e.extra);
        const auto finite = [](float v) { return v == v && v > -1e9f && v < 1e9f; };
        if (!finite(f.position.x) || !finite(f.position.y) || !finite(f.position.z) || !finite(f.inner_radius) ||
            !finite(f.outer_radius)) {
            continue;
        }
        f.inner_radius = std::max(0.0f, f.inner_radius);
        f.outer_radius = std::max(f.inner_radius, f.outer_radius);
        for (const auto& node : e.extra.children) {
            if (node.name != "particles_a" && node.name != "particles_b") continue;
            auto& stage = node.name == "particles_a" ? f.effects.small : f.effects.large;
            const auto data = node.get_string("data");
            auto name = node.get_string("name").value_or("");
            if (!data || data->size() != 48 || name.empty() || stage.size() >= 64) continue;
            const auto raw = from_hex(*data);
            if (!raw) continue;
            const auto vec = [&](std::size_t offset) {
                return Vec3{f32_at(*raw, offset), f32_at(*raw, offset + 4), f32_at(*raw, offset + 8)};
            };
            const auto pos = vec(0), rot = vec(12);
            if (finite(pos.x) && finite(pos.y) && finite(pos.z) && finite(rot.x) && finite(rot.y) &&
                finite(rot.z)) {
                stage.push_back({lower(name), pos, rot});
            }
        }
        out.push_back(std::move(f));
    }
    return out;
}

} // namespace oe::codec::legacy

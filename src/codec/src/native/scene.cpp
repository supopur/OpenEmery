#include "oe/codec/native/scene.hpp"

#include "oe/codec/native/toml.hpp"
#include "oe/model/unit.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>

namespace oe::codec::native {
namespace {

constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxWarnings = 64;

using model::SceneDef;
using model::ScenePart;
using model::ScenePhase;
using model::SceneRole;

// Cut to at most `max` bytes, not inside a UTF-8 sequence.
std::string cut(std::string s, std::size_t max) {
    if (s.size() > max) {
        std::size_t n = max;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) {
            --n;
        }
        s.resize(n);
    }
    return s;
}

struct Warnings {
    std::vector<std::string>& out;
    std::string where; // of the layer, then of the scene
    void operator()(std::string_view text) const {
        if (out.size() < kMaxWarnings) {
            out.push_back(cut(where + ": " + std::string(text), 300));
        }
    }
};

std::string lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

const Table* table_of(const Value& v) {
    return std::get_if<Table>(&v.data);
}

const Array* array_of(const Table& t, std::string_view key) {
    const Value* v = t.find(key);
    return v ? std::get_if<Array>(&v->data) : nullptr;
}

// A string of 1 to kMaxSceneName bytes.
std::optional<std::string> name_of(const Value* v) {
    const auto* s = v ? std::get_if<std::string>(&v->data) : nullptr;
    if (!s || s->empty() || s->size() > model::kMaxSceneName) {
        return std::nullopt;
    }
    return *s;
}

std::optional<double> number_of(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        return static_cast<double>(*i);
    }
    if (const auto* f = std::get_if<double>(&v.data)) {
        return *f; // may be infinite or nan: the callers check
    }
    return std::nullopt;
}

float clamped(double v, float lo, float hi, std::string_view what, const Warnings& warn) {
    const double out = std::clamp(v, static_cast<double>(lo), static_cast<double>(hi));
    if (out != v) {
        warn(std::string(what) + " is out of range and was clamped");
    }
    return static_cast<float>(out);
}

// [x, y] or [x, y, z]. Nothing if it is not that; a number that is not finite reads as 0.
std::optional<Vec3> vector_of(const Value* v, std::string_view what, const Warnings& warn) {
    const auto* a = v ? std::get_if<Array>(&v->data) : nullptr;
    if (!a || a->size() < 2 || a->size() > 3) {
        return std::nullopt;
    }
    float out[3] = {0, 0, 0};
    for (std::size_t i = 0; i < a->size(); ++i) {
        const auto n = number_of((*a)[i]);
        if (!n) {
            return std::nullopt;
        }
        if (!std::isfinite(*n)) {
            warn(std::string(what) + " has a number that is not finite; 0 is used");
            continue;
        }
        out[i] = clamped(*n, -model::kMaxSceneOffset, model::kMaxSceneOffset, what, warn);
    }
    return Vec3{out[0], out[1], out[2]};
}

std::optional<std::uint32_t> equipment_of(std::string_view name) {
    constexpr std::pair<std::string_view, std::uint32_t> kNames[] = {
        {"extinguisher", model::kEquipFireExtinguisher},
        {"shears", model::kEquipShears},
        {"chainsaw", model::kEquipChainsaw},
        {"jumppad", model::kEquipJumppad},
        {"roadblock", model::kEquipRoadblock},
        {"flashgrenade", model::kEquipFlashGrenade},
        {"firehose", model::kEquipFireHose},
        {"fireaxe", model::kEquipFireAxe},
        {"emergencycase", model::kEquipEmergencyCase},
        {"megaphone", model::kEquipMegaphone},
        {"jackhammer", model::kEquipJackhammer},
    };
    const std::string folded = lower(std::string(name));
    for (const auto& [known, bit] : kNames) {
        if (folded == known) {
            return bit;
        }
    }
    return std::nullopt;
}

void unknown_keys(const Table& t, std::initializer_list<std::string_view> known, std::string_view in,
                  const Warnings& warn) {
    for (const auto& [key, value] : t.entries) {
        if (std::find(known.begin(), known.end(), key) == known.end()) {
            warn("unknown key '" + cut(key, 64) + "' in " + std::string(in));
        }
    }
}

// How many entries of a list to read.
std::size_t limited(const Array& a, std::size_t max, std::string_view what, const Warnings& warn) {
    if (a.size() > max) {
        warn("more than " + std::to_string(max) + " " + std::string(what) + "; the rest are ignored");
    }
    return std::min(a.size(), max);
}

bool read_roles(const Table& scene, SceneDef& def, const Warnings& warn) {
    const Array* list = array_of(scene, "roles");
    if (!list || list->empty()) {
        warn("no roles");
        return false;
    }
    const std::size_t count = limited(*list, model::kMaxSceneRoles, "roles", warn);
    for (std::size_t i = 0; i < count; ++i) {
        const Table* t = table_of((*list)[i]);
        if (!t) {
            warn("a role is not a table");
            return false;
        }
        unknown_keys(*t, {"name", "equipment", "at", "from"}, "a role", warn);
        SceneRole role;
        const auto name = name_of(t->find("name"));
        const auto same = [&](const SceneRole& r) { return name && r.name == *name; };
        if (!name || *name == "all" || std::any_of(def.roles.begin(), def.roles.end(), same)) {
            warn("a role needs a name of its own, other than 'all'");
            return false;
        }
        role.name = *name;
        if (const Value* v = t->find("equipment")) {
            const auto text = name_of(v);
            const auto bit = text ? equipment_of(*text) : std::nullopt;
            if (!bit) {
                warn("role '" + role.name + "': unknown equipment");
                return false;
            }
            role.equipment = *bit;
        }
        const auto at = vector_of(t->find("at"), "at", warn);
        if (!at) {
            warn("role '" + role.name + "': 'at' must be [x, y] or [x, y, z]");
            return false;
        }
        role.at = *at;
        if (const Value* v = t->find("from")) {
            const auto from = name_of(v);
            if (!from || (*from != "door" && *from != "vehicle" && *from != "object")) {
                warn("role '" + role.name + "': 'from' must be \"object\", \"vehicle\" or \"door\"");
                return false;
            }
            role.from_door = *from == "door";
            if (role.from_door && def.on != model::SceneOn::Vehicle) {
                warn("role '" + role.name + "': only a vehicle has a door to measure from");
                return false;
            }
        }
        def.roles.push_back(std::move(role));
    }
    return true;
}

bool read_parts(const Table& scene, SceneDef& def, const Warnings& warn) {
    const Value* value = scene.find("parts");
    if (!value) {
        return true;
    }
    const auto* list = std::get_if<Array>(&value->data);
    if (!list) {
        warn("'parts' is not a list");
        return false;
    }
    if (def.on != model::SceneOn::Vehicle && !list->empty()) {
        warn("only a vehicle has parts to take off");
        return false;
    }
    const std::size_t count = limited(*list, model::kMaxSceneParts, "parts", warn);
    for (std::size_t i = 0; i < count; ++i) {
        const Table* t = table_of((*list)[i]);
        if (!t) {
            warn("a part is not a table");
            return false;
        }
        unknown_keys(*t, {"name", "part", "height"}, "a part", warn);
        ScenePart part;
        const auto name = name_of(t->find("name"));
        const auto same = [&](const ScenePart& p) { return name && p.name == *name; };
        if (!name || std::any_of(def.parts.begin(), def.parts.end(), same)) {
            warn("a part needs a name of its own");
            return false;
        }
        part.name = *name;
        const std::string what = t->get_string("part");
        if (what == "door") {
            part.kind = ScenePart::Kind::Door;
        } else if (what == "roof") {
            part.kind = ScenePart::Kind::Roof;
        } else if (what.starts_with("child:") && what.size() > 6 && what.size() <= 6 + model::kMaxSceneName) {
            part.kind = ScenePart::Kind::Child;
            part.child = lower(what.substr(6));
        } else {
            warn("part '" + part.name + "': 'part' must be \"door\", \"roof\" or \"child:<name>\"");
            return false;
        }
        if (const Value* v = t->find("height")) {
            const auto n = number_of(*v);
            if (n && std::isfinite(*n)) {
                part.height = clamped(*n, 0.05f, 0.95f, "height", warn);
            } else {
                warn("part '" + part.name + "': 'height' is not a finite number");
            }
        }
        def.parts.push_back(std::move(part));
    }
    return true;
}

bool read_move(const Value& value, const SceneDef& def, ScenePhase& phase, const Warnings& warn) {
    const Table* t = table_of(value);
    if (!t) {
        warn("'move' is not a table");
        return false;
    }
    unknown_keys(*t, {"part", "to", "lay", "fall"}, "'move'", warn);
    const std::string name = t->get_string("part");
    for (std::size_t i = 0; i < def.parts.size(); ++i) {
        if (def.parts[i].name == name) {
            phase.part = static_cast<int>(i);
        }
    }
    if (phase.part < 0) {
        warn("'move' names no part of the scene");
        return false;
    }
    if (const Value* v = t->find("fall")) {
        const auto* fall = std::get_if<bool>(&v->data);
        if (!fall) {
            warn("'fall' must be true or false");
            return false;
        }
        phase.fall = *fall;
    }
    if (phase.fall) {
        if (t->find("to") || t->find("lay")) {
            warn("'to' and 'lay' are not used with 'fall'");
        }
        return true;
    }
    if (const Value* v = t->find("to")) {
        const auto to = vector_of(v, "to", warn);
        if (!to) {
            warn("'to' must be [x, y] or [x, y, z]");
            return false;
        }
        phase.has_to = true;
        phase.to = *to;
    }
    if (const Value* v = t->find("lay")) {
        const auto* lay = std::get_if<bool>(&v->data);
        if (!lay) {
            warn("'lay' must be true or false");
            return false;
        }
        phase.lay = *lay;
    }
    return true;
}

void read_clips(const Value& value, const SceneDef& def, ScenePhase& phase, const Warnings& warn) {
    const Table* t = table_of(value);
    if (!t) {
        warn("'clips' is not a table");
        return;
    }
    std::string all;
    std::vector<bool> own(def.roles.size(), false);
    for (const auto& [key, clip] : t->entries) {
        const auto* text = std::get_if<std::string>(&clip.data);
        if (!text || text->size() > model::kMaxSceneName) {
            warn("the clip of '" + cut(key, 64) + "' is not a short text");
            continue;
        }
        if (key == "all") {
            all = *text;
            continue;
        }
        const auto role = std::find_if(def.roles.begin(), def.roles.end(),
                                       [&](const SceneRole& r) { return r.name == key; });
        if (role == def.roles.end()) {
            warn("'clips' names no role '" + cut(key, 64) + "'");
            continue;
        }
        const auto i = static_cast<std::size_t>(role - def.roles.begin());
        phase.clips[i] = *text;
        own[i] = true;
    }
    for (std::size_t i = 0; i < own.size(); ++i) {
        if (!own[i]) {
            phase.clips[i] = all;
        }
    }
}

void read_stand(const Value& value, const SceneDef& def, ScenePhase& phase, const Warnings& warn) {
    const Table* t = table_of(value);
    if (!t) {
        warn("'stand' is not a table");
        return;
    }
    if (phase.part >= 0 && phase.has_to) {
        warn("'stand' is not used in a phase that carries a part");
        return;
    }
    for (const auto& [key, at] : t->entries) {
        const auto role = std::find_if(def.roles.begin(), def.roles.end(),
                                       [&](const SceneRole& r) { return r.name == key; });
        if (role == def.roles.end()) {
            warn("'stand' names no role '" + cut(key, 64) + "'");
            continue;
        }
        const auto to = vector_of(&at, "stand", warn);
        if (!to) {
            warn("the 'stand' of '" + cut(key, 64) + "' must be [x, y] or [x, y, z]");
            continue;
        }
        phase.stand.resize(def.roles.size());
        phase.stand[static_cast<std::size_t>(role - def.roles.begin())] = *to;
    }
}

bool read_phases(const Table& scene, SceneDef& def, const Warnings& warn) {
    const Array* list = array_of(scene, "phase");
    if (!list || list->empty()) {
        warn("no phases");
        return false;
    }
    const std::size_t count = limited(*list, model::kMaxScenePhases, "phases", warn);
    for (std::size_t i = 0; i < count; ++i) {
        const Table* t = table_of((*list)[i]);
        if (!t) {
            warn("a phase is not a table");
            return false;
        }
        unknown_keys(*t, {"name", "seconds", "clips", "move", "stand", "event"}, "a phase", warn);
        ScenePhase phase;
        phase.name = name_of(t->find("name")).value_or("phase" + std::to_string(i + 1));
        const Value* seconds = t->find("seconds");
        const auto n = seconds ? number_of(*seconds) : std::nullopt;
        if (n && std::isfinite(*n)) {
            phase.seconds = clamped(*n, model::kMinSceneSeconds, model::kMaxSceneSeconds, "seconds", warn);
        } else {
            warn("phase '" + phase.name + "': no finite 'seconds'; 1 is used");
        }
        phase.clips.resize(def.roles.size());
        if (const Value* v = t->find("clips")) {
            read_clips(*v, def, phase, warn);
        }
        if (const Value* v = t->find("move"); v && !read_move(*v, def, phase, warn)) {
            return false;
        }
        if (const Value* v = t->find("stand")) {
            read_stand(*v, def, phase, warn);
        }
        if (const Value* v = t->find("event")) {
            if (const auto name = name_of(v)) {
                phase.event = *name;
            } else {
                warn("phase '" + phase.name + "': 'event' must be a name");
            }
        }
        def.phases.push_back(std::move(phase));
    }
    return true;
}

std::optional<SceneDef> read_scene(const std::string& name, const Value& value, const Warnings& warn) {
    const Table* t = table_of(value);
    if (!t) {
        warn("not a table");
        return std::nullopt;
    }
    unknown_keys(*t, {"on", "target", "roles", "parts", "phase"}, "the scene", warn);
    SceneDef def;
    def.name = name;
    if (const Value* v = t->find("on")) {
        constexpr std::pair<std::string_view, model::SceneOn> kKinds[] = {
            {"vehicle", model::SceneOn::Vehicle},
            {"person", model::SceneOn::Person},
            {"object", model::SceneOn::Object},
            {"house", model::SceneOn::House},
        };
        const auto text = name_of(v);
        const auto* kind = std::find_if(std::begin(kKinds), std::end(kKinds),
                                        [&](const auto& k) { return text && k.first == *text; });
        if (kind == std::end(kKinds)) {
            warn("'on' must be \"vehicle\", \"person\", \"object\" or \"house\"");
            return std::nullopt;
        }
        def.on = kind->second;
    }
    // The older spelling, which only ever allowed a vehicle.
    if (const Value* v = t->find("target")) {
        if (name_of(v) != "vehicle" || def.on != model::SceneOn::Vehicle) {
            warn("'target' must be \"vehicle\"; use 'on' for anything else");
            return std::nullopt;
        }
    }
    if (!read_roles(*t, def, warn) || !read_parts(*t, def, warn) || !read_phases(*t, def, warn)) {
        return std::nullopt;
    }
    return def;
}

} // namespace

SceneFile read_scenes(std::span<const SceneLayer> layers) {
    SceneFile out;
    for (const SceneLayer& layer : layers) {
        const Warnings warn{out.warnings, layer.where};
        if (layer.text.size() > kMaxFileBytes) {
            warn("skipped: over 256 KB");
            continue;
        }
        const auto root = parse_toml(layer.text);
        if (!root) {
            warn("skipped: " + root.error().message);
            continue;
        }
        unknown_keys(*root, {"scene"}, "the file", warn);
        const Value* value = root->find("scene");
        const Table* scenes = value ? table_of(*value) : nullptr;
        if (!scenes) {
            warn("no [scene.<name>] tables");
            continue;
        }
        for (const auto& [name, scene] : scenes->entries) {
            const Warnings in_scene{out.warnings, layer.where + ": scene '" + cut(name, 64) + "'"};
            if (name.empty() || name.size() > model::kMaxSceneName) {
                in_scene("left out: the name is empty or too long");
                continue;
            }
            auto def = read_scene(name, scene, in_scene);
            if (!def) {
                in_scene("left out");
                continue;
            }
            const auto same = std::find_if(out.scenes.begin(), out.scenes.end(),
                                           [&](const SceneDef& s) { return s.name == name; });
            if (same != out.scenes.end()) {
                *same = std::move(*def);
            } else if (out.scenes.size() >= model::kMaxScenes) {
                in_scene("left out: too many scenes");
            } else {
                out.scenes.push_back(std::move(*def));
            }
        }
    }
    return out;
}

} // namespace oe::codec::native

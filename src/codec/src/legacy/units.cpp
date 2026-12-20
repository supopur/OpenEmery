#include "oe/codec/legacy/units.hpp"

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/xml.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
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

// ObjectFlag bits for equipment a unit carries, and the EquipmentType each stands for.
constexpr std::pair<std::uint32_t, std::uint32_t> kCarriedEquipment[] = {
    {1u << 16, model::kEquipFireExtinguisher}, // OF_HAS_FIRE_EXTINGUISHER
    {1u << 17, model::kEquipShears},           // OF_HAS_SHEARS
    {1u << 18, model::kEquipChainsaw},         // OF_HAS_CHAINSAW
    {1u << 19, model::kEquipFireHose},         // OF_HAS_HOSE
    {1u << 20, model::kEquipJumppad},          // OF_HAS_JUMPPAD
    {1u << 21, model::kEquipRoadblock},        // OF_HAS_ROADBLOCK
    {1u << 22, model::kEquipFlashGrenade},     // OF_HAS_FLASHGRENADE
    {1u << 23, model::kEquipFireAxe},          // OF_HAS_FIREAXE
};

// "connector<n>": the n of a hose connector child, or -1.
int connector_number(std::string_view name) {
    constexpr std::string_view kPrefix = "connector";
    if (name.size() <= kPrefix.size() || name.size() > kPrefix.size() + 2 ||
        !equal_ci(name.substr(0, kPrefix.size()), kPrefix)) {
        return -1;
    }
    int n = 0;
    for (const char c : name.substr(kPrefix.size())) {
        if (c < '0' || c > '9') {
            return -1;
        }
        n = n * 10 + (c - '0');
    }
    return n;
}

bool contains_ci(std::string_view s, std::string_view part) {
    for (std::size_t i = 0; i + part.size() <= s.size(); ++i) {
        if (equal_ci(s.substr(i, part.size()), part)) {
            return true;
        }
    }
    return false;
}

int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::optional<Bytes> hex_bytes(std::string_view s) {
    if (s.size() % 2 != 0) {
        return std::nullopt;
    }
    Bytes out(s.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = hex_digit(s[2 * i]), lo = hex_digit(s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return out;
}

std::uint32_t u32_at(const Bytes& b, std::size_t at) {
    return static_cast<std::uint32_t>(b[at]) | static_cast<std::uint32_t>(b[at + 1]) << 8 |
           static_cast<std::uint32_t>(b[at + 2]) << 16 | static_cast<std::uint32_t>(b[at + 3]) << 24;
}

// A float of the record; values that are not finite read as `fallback`.
float f32_at(const Bytes& b, std::size_t at, float fallback) {
    const float v = std::bit_cast<float>(u32_at(b, at));
    return std::isfinite(v) ? v : fallback;
}

// Person data of a prototype: <Prototype Role SquadType Gender AnimalRole OEVest>,
// <Resistance><Type index value/></Resistance> and the animations that mark the
// paramedic team and the rescue dog (docs/formats/e4p.md, "Person data").
model::PersonPrototype person_prototype(const model::PropertyNode& proto) {
    model::PersonPrototype p;
    p.role = proto.get_int("Role").value_or(1);
    p.squad_type = proto.get_int("SquadType").value_or(0);
    p.gender = proto.get_int("Gender").value_or(0);
    p.animal_role = proto.get_int("AnimalRole").value_or(0);
    // OpenEmery extension: a ballistic vest (share of a torso hit's damage it stops).
    if (const auto vest = proto.get_float("OEVest"); vest && std::isfinite(*vest)) {
        p.vest = std::clamp(*vest, 0.0f, 1.0f);
    }
    if (const model::PropertyNode* res = find_child_ci(proto, "Resistance")) {
        for (const auto& t : res->children) {
            const int index = t.get_int("index").value_or(-1);
            const float value = t.get_float("value").value_or(0);
            if (index >= 0 && index < static_cast<int>(model::kInjuryReasonCount) && std::isfinite(value)) {
                p.resistance[static_cast<std::size_t>(index)] = value;
            }
        }
    }
    if (const model::PropertyNode* anims = find_child_ci(proto, "animations")) {
        for (const auto& a : anims->children) {
            const std::string name = lower(a.get_string("name").value_or(""));
            p.paramedic_team = p.paramedic_team || name == "paramedicget";
            p.rescue_dog = p.rescue_dog || name == "findperson";
        }
    }
    return p;
}

} // namespace

bool is_hydrant_name(std::string_view name) {
    constexpr std::string_view kWord = "hydrant";
    if (name.size() < kWord.size() || !equal_ci(name.substr(0, kWord.size()), kWord)) {
        return false;
    }
    const std::string_view rest = name.substr(kWord.size());
    if (!rest.empty() && rest.front() != ' ' && (rest.front() < '0' || rest.front() > '9')) {
        return false; // "Hydrantenschild" (a sign)
    }
    return !contains_ci(rest, "sign");
}

std::optional<model::PersonTraits> person_traits(const model::MapObject& object) {
    if (object.kind != model::MapObjectKind::Person) {
        return std::nullopt;
    }
    const auto raw = hex_bytes(object.extra.get_string("person_a").value_or(""));
    if (!raw || raw->size() != 120) {
        return std::nullopt;
    }
    const Bytes& b = *raw;
    model::PersonTraits t;
    t.flags = u32_at(b, 0);
    const std::uint32_t state = u32_at(b, 4);
    t.injured = (state & 1u) != 0;
    t.state = state & ~1u;
    t.health = std::max(0.0f, f32_at(b, 8, 1000));
    t.life = std::max(0.0f, f32_at(b, 12, 1000));
    t.injury_reason = static_cast<std::int32_t>(std::min<std::uint32_t>(u32_at(b, 16), model::kInjuryReasonCount - 1));
    // Resistances: u32 count (8) at 39, then count pairs of u32 index and f32 value.
    const std::uint32_t count = std::min<std::uint32_t>(u32_at(b, 39), 8);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t index = u32_at(b, 43 + i * 8);
        if (index < model::kInjuryReasonCount) {
            t.resistance[index] = f32_at(b, 47 + i * 8, 0);
        }
    }
    t.injured_life_drain = std::max(0.0f, f32_at(b, 107, 2));
    t.contamination_life_drain = std::max(0.0f, f32_at(b, 111, 2));
    t.medical_life_gain = std::max(0.0f, f32_at(b, 115, 10));
    t.blood_puddle = b[119] != 0;
    return t;
}

std::string prototype_name(const model::PropertyDocument& doc) {
    const model::PropertyNode* proto = doc.root.child("Prototype");
    return proto ? proto->get_string("Name").value_or("") : std::string{};
}

std::uint32_t equipment_flag(model::Equipment item) {
    for (const auto& [flag, equipment] : kCarriedEquipment) {
        if (equipment == item) {
            return flag;
        }
    }
    return 0;
}

model::UnitPrototype unit_prototype(const model::PropertyDocument& doc) {
    model::UnitPrototype out;
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto) {
        return out;
    }
    if (const auto* rig = proto->child("Aerial")) {
        model::AerialRig a;
        bool valid = true;
        auto get = [&](const char* name) {
            const float value = rig->get_float(name).value_or(0.f);
            // Bound spatial queries and subdivision counts even on malformed assets.
            if (!std::isfinite(value) || std::abs(value) > 10000) valid = false;
            return value;
        };
        a.pivot = get("pivot");
        a.shoulder = get("shoulder");
        a.height = get("height");
        a.boom = get("boom");
        a.rise = get("rise");
        a.extension = get("extension");
        a.jib = get("jib");
        a.bend = get("bend");
        a.floor_x = get("floor_x");
        a.floor_z = get("floor_z");
        a.elevation_limit = get("elevation_limit");
        a.jib_limit = get("jib_limit");
        a.max_radius = get("max_radius");
        a.max_height = get("max_height");
        a.half_depth = get("half_depth");
        a.half_width = get("half_width");
        a.front = get("front");
        a.rear = get("rear");
        a.spread = get("spread");
        a.foot = get("foot");
        a.stroke = get("stroke");
        a.lift = get("lift");
        a.monitor_flow = get("monitor_flow");
        a.nozzle_x = get("nozzle_x");
        a.nozzle_z = get("nozzle_z");
        a.inlet = get("inlet");
        if (valid && a.boom > 0 && a.extension >= 0 && a.elevation_limit > 0 &&
            a.elevation_limit <= 3.142f && a.jib_limit >= 0 && a.jib_limit <= 3.142f &&
            a.monitor_flow >= 0 && a.foot >= 0 &&
            a.max_radius > 0 && a.max_height > 0 && a.half_depth > 0 && a.half_width > 0 &&
            a.spread > 0 && a.stroke > a.foot && a.lift > 0) out.aerial = a;
    }
    // TaskType holds the VehicleType number of vehicles (TLF 8, RTW 24, ITW 20,
    // taxi 25, civil cars 0) and, likely, the PersonType of persons.
    out.type = std::max(0, proto->get_int("TaskType").value_or(0));
    const int terrain = proto->get_int("TerrainClass").value_or(0);
    if (terrain >= 0 && terrain < static_cast<int>(model::kMoverClassCount)) {
        out.mover_class = static_cast<model::MoverClass>(terrain);
    }
    // A typed vehicle with 0 seats has none unless the catalogue gives them (apply_seats): a mod's
    // alarm panel built as a vehicle takes nobody. Civil cars (type 0) keep the engine's default,
    // as missions put people into them.
    if (const auto n = proto->get_int("NumPassengers"); n && (*n > 0 || (*n == 0 && out.type != 0))) {
        out.passengers = *n;
    }
    if (const int n = proto->get_int("NumTransports").value_or(0); n > 0) {
        out.transports = n;
    }
    // Door children: <Doors><Child PosX PosY PosZ><Door ActionType Entrance/></Child></Doors>.
    if (const model::PropertyNode* doors = find_child_ci(*proto, "Doors")) {
        for (const auto& c : doors->children) {
            const model::PropertyNode* d = find_child_ci(c, "Door");
            if (!equal_ci(c.name, "Child") || !d) {
                continue;
            }
            model::UnitDoor door;
            door.position = {c.get_float("PosX").value_or(0), c.get_float("PosY").value_or(0),
                             c.get_float("PosZ").value_or(0)};
            const int use = d->get_int("ActionType").value_or(0);
            door.use = use >= 1 && use <= 3 ? static_cast<model::DoorUse>(use) : model::DoorUse::None;
            door.entrance = d->get_int("Entrance").value_or(0) != 0;
            out.doors.push_back(door);
        }
    }
    // <commands><command name="MoveTo"/>...</commands>
    if (const model::PropertyNode* commands = find_child_ci(*proto, "commands")) {
        for (const auto& c : commands->children) {
            if (!equal_ci(c.name, "command")) {
                continue;
            }
            if (auto name = c.get_string("name"); name && !name->empty()) {
                out.commands.push_back(std::move(*name));
            }
        }
    }
    // Object flags; the OF_HAS_* bits say which equipment the unit carries.
    out.object_flags = static_cast<std::uint32_t>(proto->get_int("Flags").value_or(0));
    for (const auto& [flag, equipment] : kCarriedEquipment) {
        if (out.object_flags & flag) {
            out.carries |= equipment;
        }
    }
    out.hydrant = is_hydrant_name(proto->get_string("Name").value_or(""));
    out.surface_terrain = proto->get_string("TerrainNameN").value_or("");
    out.collision = proto->get_int("Collision").value_or(1) != 0;
    // Hose connectors: attached children named connector0, connector1, … (the GTF's
    // superstructures), in any child list.
    for (const char* list : {"Superstructures", "Children", "Doors", "Wheels"}) {
        const model::PropertyNode* l = find_child_ci(*proto, list);
        if (!l) {
            continue;
        }
        for (const auto& c : l->children) {
            const int n = equal_ci(c.name, "Child") ? connector_number(c.get_string("Name").value_or("")) : -1;
            if (n < 0 || n >= 16) {
                continue;
            }
            if (out.connectors.size() <= static_cast<std::size_t>(n)) {
                out.connectors.resize(static_cast<std::size_t>(n) + 1, Vec3{0, 0, 0});
            }
            out.connectors[static_cast<std::size_t>(n)] = {c.get_float("PosX").value_or(0),
                                                           c.get_float("PosY").value_or(0),
                                                           c.get_float("PosZ").value_or(0)};
        }
    }
    // Attached children, by name and number, and the animations of the prototype.
    for (const char* list : {"Children", "Wheels", "Doors", "Superstructures"}) {
        const model::PropertyNode* l = find_child_ci(*proto, list);
        if (!l) {
            continue;
        }
        if (equal_ci(list, "Wheels")) {
            // Each wheel is a Child with a VehicleWheel node.
            for (const auto& c : l->children) {
                if (equal_ci(c.name, "VehicleWheel") || find_child_ci(c, "VehicleWheel")) {
                    ++out.wheels;
                }
            }
        }
        for (const auto& c : l->children) {
            if (!equal_ci(c.name, "Child")) {
                continue;
            }
            model::UnitChild child;
            child.name = c.get_string("Name").value_or("");
            child.id = c.get_int("ID").value_or(static_cast<int>(out.children.size()));
            child.position = {c.get_float("PosX").value_or(0), c.get_float("PosY").value_or(0),
                              c.get_float("PosZ").value_or(0)};
            child.instantiate = c.get_int("Instantiate").value_or(1) != 0;
            out.children.push_back(std::move(child));
        }
    }
    if (const model::PropertyNode* anims = find_child_ci(*proto, "animations")) {
        for (const auto& a : anims->children) {
            if (std::string name = lower(a.get_string("name").value_or("")); !name.empty()) {
                out.animations.push_back(std::move(name));
            }
        }
    }
    if (proto->find("Role") || find_child_ci(*proto, "Resistance")) {
        out.person = person_prototype(*proto);
    }
    // Helicopters fly whatever their terrain class says: mods' rescue helicopters
    // (KH's DRF, REGA and BMI) keep TerrainClass 1 (car) with TaskType 22 (likely the
    // engine flies the helicopter vehicle types: VT_POLICE_PHC 16, VT_AMBULANCE_RHC 22,
    // VT_TV_HELI 29).
    if (!out.person && (out.type == 16 || out.type == 22 || out.type == 29)) {
        out.mover_class = model::MoverClass::Airplane;
    }
    return out;
}

Result<std::unordered_map<std::string, std::pair<int, int>>> read_vehicle_seats(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = find_child_ci(doc->root, "vehiclespecs");
    if (!root) {
        return make_error("no <vehiclespecs> element");
    }
    std::unordered_map<std::string, std::pair<int, int>> out;
    for (const auto& group : root->children) {
        for (const auto& v : group.children) {
            if (!equal_ci(v.name, "vehicle")) {
                continue;
            }
            const auto proto = v.get_string("prototype");
            if (!proto || proto->empty()) {
                continue;
            }
            const int space = std::max(0, v.get_int("space").value_or(0));
            const int load = std::max(0, v.get_int("loadspace").value_or(0));
            out.insert_or_assign(lower(*proto), std::pair{space, load});
        }
    }
    return out;
}

Result<std::unordered_map<std::string, bool>> read_clip_loops(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = find_child_ci(doc->root, "animationinfo");
    if (!root) {
        return make_error("no <animationinfo> element");
    }
    std::unordered_map<std::string, bool> out;
    for (const auto& set : root->children) { // <adultset>
        for (const auto& a : set.children) {
            if (!equal_ci(a.name, "animation")) {
                continue;
            }
            const auto name = a.get_string("name");
            if (!name || name->empty()) {
                continue;
            }
            out.insert_or_assign(lower(*name), a.get_int("mode").value_or(1) != 0);
        }
    }
    return out;
}

namespace {

// Seats and transport places the prototype leaves open, from the vehicle catalogue.
void apply_seats(model::UnitPrototype& u, const std::unordered_map<std::string, std::pair<int, int>>& seats,
                 const std::string& key) {
    const auto it = seats.find(key);
    if (it == seats.end()) {
        return;
    }
    if (u.passengers <= 0) {
        u.passengers = it->second.first;
    }
    if (u.transports < 0) {
        u.transports = it->second.second;
    }
}

} // namespace

model::PrototypeData prototype_data(const FileReader& read, const std::string& path,
                                    const std::unordered_map<std::string, std::pair<int, int>>& seats) {
    model::PrototypeData out;
    const auto doc = read_prototype_tree(read, path);
    if (!doc) {
        return out;
    }
    out.unit = unit_prototype(*doc);
    apply_seats(*out.unit, seats, lower(path));
    out.fire = fire_prototype(*doc);
    if (const auto b = prototype_model_bounds(read, path)) {
        out.size = std::pair{b->max.x - b->min.x, b->max.y - b->min.y};
    }
    return out;
}

std::unordered_map<std::string, model::UnitPrototype>
unit_prototypes(const FileReader& read, const model::Map& map,
                const std::unordered_map<std::string, std::pair<int, int>>& seats,
                const std::vector<std::string>& more) {
    std::unordered_map<std::string, model::UnitPrototype> out;
    std::unordered_map<std::string, bool> tried;
    const auto add = [&](const std::string& path, bool only_if_relevant = false) {
        if (path.empty()) {
            return;
        }
        std::string key = lower(path);
        if (!tried.emplace(key, true).second) {
            return;
        }
        const auto doc = read_prototype_tree(read, path);
        if (!doc) {
            return;
        }
        model::UnitPrototype u = unit_prototype(*doc);
        if (only_if_relevant && u.object_flags == 0 && !u.hydrant && u.connectors.empty() && u.doors.empty() &&
            u.animations.empty() && u.surface_terrain.empty()) {
            return; // plain scenery: nothing a unit uses
        }
        apply_seats(u, seats, key);
        out.emplace(std::move(key), std::move(u));
    };
    for (const auto& o : map.objects) {
        if (o.kind == model::MapObjectKind::Vehicle || o.kind == model::MapObjectKind::Person ||
            o.kind == model::MapObjectKind::OpenHouse) {
            add(o.prototype);
        } else if (o.kind == model::MapObjectKind::Object || o.kind == model::MapObjectKind::House) {
            add(o.prototype, true); // hydrants, hose boxes, flags scripts read
        }
    }
    for (const auto& e : map.entities) {
        if (e.kind == model::MapEntityKind::SpawnPoint) {
            for (const auto& c : e.spawns) {
                add(c.prototype);
            }
        }
    }
    // The catalogue's vehicles: the player's units, created while the game runs.
    for (const auto& [path, seat] : seats) {
        add(path);
    }
    for (const auto& path : more) {
        add(path);
    }
    return out;
}

} // namespace oe::codec::legacy

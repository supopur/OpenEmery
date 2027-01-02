#include "oe/codec/legacy/units.hpp"

#include "oe/codec/gltf/gltf.hpp"
#include "oe/model/mesh_children.hpp"
#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/vmo.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/core/parallel.hpp"
#include "oe/model/vehicle_type.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace oe::codec::legacy {
namespace {

// A door's ActionType that starts an inner door locked (**likely**, docs/formats/e4p.md).
constexpr int kLockedInnerDoorAction = 17;

Mat4 parse_child_transform(const model::PropertyNode& c);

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
    // Gangsters often use civilian prototypes. The placed role and behaviour
    // are what mission scripts inspect when the prisoner leaves the map.
    const auto mode = object.extra.get_int("pmode");
    // Keep the historical property names so existing native imports still work.
    if (object.extra.get_int("b_no_hall") == 0) {
        t.message_group = object.extra.get_string("waiting_point").value_or("");
    }
    if (mode == 1) {
        // A civilian placement can reuse a gangster prototype as a bystander.
        const auto block = hex_bytes(object.extra.get_string("person_b").value_or(""));
        if (block && block->size() == 5) t.role = 1;
    } else if (mode == 5) {
        // A placed animal can use another behaviour than its prototype.
        const auto block = hex_bytes(object.extra.get_string("person_b").value_or(""));
        if (block && block->size() == 5) {
            const auto behaviour = u32_at(*block, 1);
            if (behaviour <= 13) {
                t.role = 5;
                t.behaviour = static_cast<std::int8_t>(behaviour);
            }
        }
    } else if (mode == 4) {
        t.role = 4; // Drowning. Injury reason alone also occurs on dry, staged civilians.
    } else if (mode == 3) {
        const auto block = hex_bytes(object.extra.get_string("person_b").value_or(""));
        if (block && block->size() == 48) {
            const auto behaviour = u32_at(*block, 25);
            if (behaviour <= 9) {
                t.role = 3;
                t.behaviour = static_cast<std::int8_t>(behaviour);
            }
        }
    }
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

std::span<const PrototypeFlag> prototype_flags() {
    static const PrototypeFlag kFlags[] = {
        {"Interaction", "Usable", 1u << 2},
        {"Interaction", "Accessible", 1u << 6},
        {"Interaction", "Locked", 1u << 1},
        {"Interaction", "Blocked", 1u << 31},
        {"Interaction", "Hidden", 1u << 13},
        {"Interaction", "Person enclosed", 1u << 0},
        {"Interaction", "Coolable", 1u << 7},
        {"Interaction", "Shootable", 1u << 8},
        {"Interaction", "Cuttable", 1u << 9},
        {"Interaction", "Usable with megaphone", 1u << 10},
        {"Movement and recovery", "Transportable", 1u << 4},
        {"Movement and recovery", "Pullable", 1u << 5},
        {"Movement and recovery", "Recoverable", 1u << 11},
        {"Movement and recovery", "Flotsam", 1u << 12},
        {"Movement and recovery", "Bulldozable", 1u << 3},
        {"Movement and recovery", "Carryable by bulldozer", 1u << 15},
        {"Equipment", "Fire extinguisher", equipment_flag(model::kEquipFireExtinguisher)},
        {"Equipment", "Rescue shears", equipment_flag(model::kEquipShears)},
        {"Equipment", "Chainsaw", equipment_flag(model::kEquipChainsaw)},
        {"Equipment", "Fire hose", equipment_flag(model::kEquipFireHose)},
        {"Equipment", "Jump pad", equipment_flag(model::kEquipJumppad)},
        {"Equipment", "Roadblock", equipment_flag(model::kEquipRoadblock)},
        {"Equipment", "Flash grenade", equipment_flag(model::kEquipFlashGrenade)},
        {"Equipment", "Fire axe", equipment_flag(model::kEquipFireAxe)},
    };
    return kFlags;
}

std::string_view campaign_siren(std::int32_t vehicle_type) {
    namespace vt = model::vehicle_type;
    switch (vehicle_type) {
    case vt::kDekonP: case vt::kTurntableLadder: case vt::kRw: case vt::kTlf: case vt::kLpf:
    case vt::kBoatTrailer: // fire service
        return "mod:Audio/FX/sirens/Emsiren01.wav";
    case vt::kPoliceCar: case vt::kPoliceMtw:
        return "mod:Audio/FX/sirens/Emsiren02.wav";
    case vt::kBkf: case vt::kBridgeLayer: case vt::kEkw: // technical assistance
        return "mod:Audio/FX/sirens/Emsiren03.wav";
    case vt::kAmbulanceItw: case vt::kAmbulanceNef: case vt::kAmbulanceRhf: case vt::kAmbulanceRtw:
        return "mod:Audio/FX/sirens/Emsiren04.wav";
    case vt::kFlb: // fire boat
        return "mod:Audio/FX/sirens/Emsiren05.wav";
    default:
        return {};
    }
}

std::string prototype_livery(const model::PropertyDocument& doc) {
    const model::PropertyNode* proto = doc.root.child("Prototype");
    std::string path = proto ? proto->get_string(kLiveryKey).value_or("") : std::string();
    std::replace(path.begin(), path.end(), '\\', '/');
    if (const auto device = path.find(':'); device != std::string::npos) {
        path.erase(0, device + 1);
    }
    return path;
}

model::UnitPrototype unit_prototype(const model::PropertyDocument& doc) {
    model::UnitPrototype out;
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto) {
        return out;
    }
    if (const auto* pad = proto->child("JumppadTarget"); pad && pad->get_int("IsUsed").value_or(0)) {
        const auto x = pad->get_float("PosX"), y = pad->get_float("PosY"), z = pad->get_float("PosZ");
        if (x && y && z && std::isfinite(*x) && std::isfinite(*y) && std::isfinite(*z))
            out.jumppad_target = Vec3{*x, *y, *z};
        const auto xx = pad->get_float("m00"), yx = pad->get_float("m03");
        if (xx && yx && std::isfinite(*xx) && std::isfinite(*yx))
            out.jumppad_heading = std::atan2(*yx, *xx);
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
            // Likely a locked inner door, e.g. the tyre warehouse office.
            // A placed house's entrance lock comes from its own flags.
            door.initially_locked = !door.entrance && use == kLockedInnerDoorAction;
            door.id = c.get_int("ID").value_or(static_cast<int>(out.doors.size() + 1));
            door.group = d->get_int("GroupId").value_or(0);
            const auto xf = parse_child_transform(c);
            door.front = {xf.m[0][0], xf.m[1][0], xf.m[2][0]};
            door.name = c.get_string("Name").value_or("");
            out.doors.push_back(std::move(door));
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
    // Provenance unknown: neither field has been seen in the original's or a target mod's
    // prototypes. OpenEmery reads them as an extension (docs/formats/e4p.md).
    if (auto s = proto->get_string("Siren"); s && !s->empty()) {
        out.siren = *s;
    } else if (auto ss = proto->get_string("SirenSound"); ss && !ss->empty()) {
        out.siren = *ss;
    }
    // People name the voice directly. Vehicles pair Sound with Gender for the driver.
    const auto voice = proto->get_int("Voice").value_or(proto->get_int("Sound").value_or(-1));
    const auto gender = proto->get_int("Gender").value_or(0);
    if (voice >= 0 && (gender == 0 || gender == 1)) {
        out.command_voice = std::string(gender == 1 ? "woman/" : "man/") + std::to_string(voice);
    }
    out.label = prototype_name(doc);
    out.hydrant = is_hydrant_name(out.label);
    out.jumppad = equal_ci(out.label, "Jump Pad 02");
    out.surface_terrain = proto->get_string("TerrainNameN").value_or("");
    out.collision = proto->get_int("Collision").value_or(1) != 0;
    out.placement = static_cast<std::int32_t>(proto->get_int("Placement").value_or(0));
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
            child.hose_size = c.get_int("HoseSize").value_or(0);
            child.water_direction = c.get_int("WaterDirection").value_or(-1);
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
    // engine flies the helicopter vehicle types: VT_POLICE_PHC, VT_AMBULANCE_RHC,
    // VT_TV_HELI).
    namespace vt = model::vehicle_type;
    if (!out.person &&
        (out.type == vt::kPoliceHeli || out.type == vt::kAmbulanceRhc || out.type == vt::kTvHeli)) {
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

Result<std::unordered_map<std::string, int>> read_vehicle_speeds(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = find_child_ci(doc->root, "vehiclespecs");
    if (!root) {
        return make_error("no <vehiclespecs> element");
    }
    std::unordered_map<std::string, int> out;
    for (const auto& group : root->children) {
        for (const auto& v : group.children) {
            if (!equal_ci(v.name, "vehicle")) {
                continue;
            }
            const auto proto = v.get_string("prototype");
            if (!proto || proto->empty()) {
                continue;
            }
            if (const int speed = v.get_int("speed").value_or(0); speed > 0) {
                out.insert_or_assign(lower(*proto), speed);
            }
        }
    }
    return out;
}

model::JumpPadProfile jump_pad_profile(const FileReader& read, const std::string& deployed,
                                       const std::string& folded) {
    return equipment_profiles(read, deployed, folded).jump_pad;
}

EquipmentProfiles equipment_profiles(const FileReader& read, const std::string& deployed,
                                     const std::string& folded) {
    EquipmentProfiles profiles;
    auto& profile = profiles.jump_pad;

    const auto duration = [](double ms, float speed, double fallback) {
        if (!(speed > 0)) return fallback;
        const double seconds = ms / (1000.0 * speed);
        return seconds > 0 && seconds <= 600 ? seconds : fallback;
    };
    const auto load = [&](const std::string& path, bool packed) {
        const auto doc = read_prototype_tree(read, path);
        const auto* proto = doc ? doc->root.child("Prototype") : nullptr;
        if (!proto) return;
        if (!packed) profile.shapes = collision_shapes(*doc);
        const auto name = proto->get_string("ModelName");
        if (!name || name->empty()) return;
        const auto data = read(*name);
        if (!data) return;
        const auto mesh = read_v3o(*data);
        if (!mesh) return;
        if (packed) {
            profile.packed_model = *name;
        } else {
            const auto& box = mesh->bounds;
            const Vec3 size{box.max.x - box.min.x, box.max.y - box.min.y, box.max.z - box.min.z};
            if (size.z > 0 && size.x >= 0 && size.y >= 0) {
                profile.pad_height = size.z;
                profile.pad_radius = 0.5f * std::hypot(size.x, size.y);
                profile.centre = {box.min.x + size.x / 2, box.min.y + size.y / 2, box.min.z + size.z / 2};
            }
        }
        const char* clip = packed ? "blowup" : "packup";
        float speed = 1;
        if (const auto* animations = proto->child("animations")) {
            for (const auto& anim : animations->children) {
                if (equal_ci(anim.get_string("name").value_or(""), clip))
                    speed = anim.get_float("speed").value_or(1);
            }
        }
        for (const auto& anim : mesh->morph_animations) {
            if (!equal_ci(anim.name, clip)) continue;
            double ms = 0;
            for (const auto& key : anim.keys) ms += key.duration_ms;
            double& seconds = packed ? profile.inflate : profile.pack;
            seconds = duration(ms, speed, seconds);
            break;
        }
    };
    if (!deployed.empty()) load(deployed, false);
    if (!folded.empty()) load(folded, true);
    // Resolve shared adult clips in one pass, including when a mod omits the pad.
    auto& actions = profiles.actions;
    std::unordered_map<std::string, model::ClipPlayback> playback;
    if (const auto data = read("mod:Specs/animationinfo.xml")) {
        if (auto info = read_clip_playback(*data)) playback = std::move(*info);
    }
    if (const auto data = read("mod:Models/Persons/adult_anim.vmo")) {
        if (const auto animations = read_vmo(*data)) {
            for (const auto& clip : animations->clips) {
                if (clip.key_times_ms.empty()) continue;
                const auto key = lower(clip.name);
                const auto it = playback.find(key);
                const float speed = it == playback.end() ? 1 : it->second.speed;
                const double seconds = duration(clip.key_times_ms.back(), speed, 0);
                if (seconds <= 0) continue;
                const auto length = static_cast<float>(seconds);
                actions.clip_seconds.emplace(key, length);
                if (key == "scout_sitdown") actions.scout_sit = length;
                if (key == "scout_standup") actions.scout_stand = length;
                if (key == "putobj") actions.put_toolbag = length;
                if (key == "putobj_b") actions.lift_toolbag = length;
                if (key == "putobj03") {
                    profile.put_down = seconds;
                    if (!clip.key_bounds.empty()) {
                        const auto& box = clip.key_bounds.front();
                        if (box.max.z > box.min.z) profile.person_height = box.max.z - box.min.z;
                    }
                } else if (key == "putobj03_b") {
                    profile.lift = seconds;
                }
            }
        }
    }
    return profiles;
}

Result<std::unordered_map<std::string, model::ClipPlayback>> read_clip_playback(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = find_child_ci(doc->root, "animationinfo");
    if (!root) {
        return make_error("no <animationinfo> element");
    }
    std::unordered_map<std::string, model::ClipPlayback> out;
    for (const auto& set : root->children) { // <adultset>
        for (const auto& a : set.children) {
            if (!equal_ci(a.name, "animation")) {
                continue;
            }
            const auto name = a.get_string("name");
            if (!name || name->empty()) {
                continue;
            }
            const float speed = a.get_float("speed").value_or(1);
            out.insert_or_assign(lower(*name), model::ClipPlayback{a.get_int("mode").value_or(1) != 0,
                                                                   std::isfinite(speed) && speed > 0 ? speed : 1});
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

namespace {

Mat4 parse_child_transform(const model::PropertyNode& c) {
    Mat4 m = Mat4::identity();
    if (const auto rot = c.get_string("Rotation")) {
        float v[9]{1, 0, 0, 0, 1, 0, 0, 0, 1};
        std::size_t at = 0;
        int got = 0;
        while (got < 9 && at < rot->size()) {
            while (at < rot->size() && (*rot)[at] == ' ') {
                ++at;
            }
            if (at >= rot->size()) {
                break;
            }
            char* end = nullptr;
            const float f = std::strtof(rot->c_str() + at, &end);
            if (end == rot->c_str() + at || !std::isfinite(f)) {
                break;
            }
            v[got++] = f;
            at = static_cast<std::size_t>(end - rot->c_str());
        }
        if (got == 9) {
            for (int r = 0; r < 3; ++r) {
                for (int col = 0; col < 3; ++col) {
                    m.m[r][col] = v[r * 3 + col];
                }
            }
        }
    }
    const float sx = c.get_float("ScaleX").value_or(1.0f);
    const float sy = c.get_float("ScaleY").value_or(1.0f);
    const float sz = c.get_float("ScaleZ").value_or(1.0f);
    for (int r = 0; r < 3; ++r) {
        m.m[r][0] *= sx;
        m.m[r][1] *= sy;
        m.m[r][2] *= sz;
    }
    m.m[0][3] = c.get_float("PosX").value_or(0.0f);
    m.m[1][3] = c.get_float("PosY").value_or(0.0f);
    m.m[2][3] = c.get_float("PosZ").value_or(0.0f);
    return m;
}

Mat4 mul_mat4(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) {
                s += a.m[i][k] * b.m[k][j];
            }
            r.m[i][j] = s;
        }
    }
    return r;
}

Vec3 mul_point(const Mat4& m, Vec3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3],
            m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}

void add_light_group(std::vector<std::string>& groups, const std::string& name) {
    const auto it = std::lower_bound(groups.begin(), groups.end(), name);
    if (it == groups.end() || *it != name) groups.insert(it, name);
}

// The light groups a prototype's own file defines: a native one embeds them, a legacy one has them
// in the sidecar next to it.
void read_light_groups(const FileReader& read, const std::string& path, model::UnitPrototype& out) {
    model::LightSetup setup;
    // Only a native one is read again: the caller has the tree of a legacy file already.
    if (read(native::baked_prototype_path(path)) || read(native::native_prototype_path(path))) {
        if (auto source = read_prototype_source(read, path)) setup = std::move(source->setup);
    } else if (const auto data = read(native::light_setup_path(path))) {
        const std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());
        if (auto file = native::read_light_setup(text)) setup = std::move(file->setup);
    }
    for (const auto& group : setup.groups) add_light_group(out.light_groups, group.name);
    for (const auto& beacon : setup.beacons) add_light_group(out.beacons, beacon.id);
}

// An attached prototype, parsed once however many vehicles and places hold it (wheels).
struct ChildProto {
    model::PropertyDocument doc;
    model::UnitPrototype unit;
};
// Several threads may share one: what a file gives never depends on who asks first.
struct ChildCache {
    ChildCache() = default;
    explicit ChildCache(const model::RotorAnimations& clips) : rotor(clips) {}
    model::RotorAnimations rotor;
    std::unordered_map<std::string, std::shared_ptr<const ChildProto>> prototypes; // null if unreadable
    struct Timing {
        float start = 0, stop = 0;
    };
    std::unordered_map<std::string, Timing> rotors;
    std::unordered_map<std::string, std::shared_ptr<const std::vector<model::MeshNode>>> nodes;
    std::mutex mutex;
};
// Attached prototypes one vehicle may hold: a few files that each list many could ask for millions.
constexpr int kMaxAttached = 1024;

const ChildProto* child_prototype(const FileReader& read, const std::string& file, const std::string& key,
                                  ChildCache& cache) {
    {
        const std::scoped_lock lock(cache.mutex);
        if (const auto it = cache.prototypes.find(key); it != cache.prototypes.end()) {
            return it->second.get();
        }
    }
    std::shared_ptr<const ChildProto> made;
    if (auto doc = read_prototype_tree(read, file)) {
        model::UnitPrototype unit = unit_prototype(*doc);
        read_light_groups(read, file, unit);
        made = std::make_shared<const ChildProto>(ChildProto{std::move(*doc), std::move(unit)});
    }
    const std::scoped_lock lock(cache.mutex);
    return cache.prototypes.try_emplace(key, std::move(made)).first->second.get(); // the first one stays
}

// Rotor clips may live on the aircraft body or a separate animated child.
// Only a mesh with a flight loop controls the timing of the flight action.
ChildCache::Timing rotor_times(const model::Mesh& mesh, const model::RotorAnimations& rotor) {
    if (!std::ranges::any_of(mesh.morph_animations, [&](const auto& clip) {
            return !clip.keys.empty() && equal_ci(clip.name, rotor.loop);
        })) return {};
    ChildCache::Timing timing;
    for (const auto& clip : mesh.morph_animations) {
        const bool start = equal_ci(clip.name, rotor.start);
        if (!start && !equal_ci(clip.name, rotor.stop)) continue;
        double ms = 0;
        for (const auto& key : clip.keys) ms += key.duration_ms;
        if (!(ms > 0 && ms <= 120000)) continue;
        auto& seconds = start ? timing.start : timing.stop;
        seconds = std::max(seconds, static_cast<float>(ms / 1000));
    }
    return timing;
}

void read_rotor_times(const FileReader& read, const model::PropertyNode& proto, model::UnitPrototype& out,
                      ChildCache& cache) {
    const auto path = proto.get_string("ModelName");
    if (!path || path->empty()) return;
    const std::string key = lower(*path);
    std::optional<ChildCache::Timing> timing;
    {
        const std::scoped_lock lock(cache.mutex);
        if (const auto it = cache.rotors.find(key); it != cache.rotors.end()) timing = it->second;
    }
    if (!timing) {
        timing.emplace();
        if (const auto bytes = read(*path)) {
            if (const auto mesh = read_v3o_summary(*bytes, true)) timing = rotor_times(*mesh, cache.rotor);
        }
        const std::scoped_lock lock(cache.mutex);
        cache.rotors.try_emplace(key, *timing);
    }
    out.rotor_start_seconds = std::max(out.rotor_start_seconds, timing->start);
    out.rotor_stop_seconds = std::max(out.rotor_stop_seconds, timing->stop);
}

// `instantiated`: every attachment on the way here is on at the start.
void merge_children_recursive(const FileReader& read, const model::PropertyNode& proto, const Mat4& parent_xf,
                              int depth, const std::string& root_attachment, model::UnitChild* root_child,
                              bool instantiated, model::UnitPrototype& out,
                              std::vector<std::string>& visiting, ChildCache& cache, int& budget,
                              const std::string& scope) {
    if (depth > 4) {
        return;
    }
    // A part's place among all attached children in file order: assets scopes its light ids so
    // ("c0/name", model::merge_child_light_setup).
    std::unordered_map<const model::PropertyNode*, std::size_t> ordinals;
    for (const auto& list : proto.children) {
        for (const auto& c : list.children) {
            if (c.name == "Child" && !c.get_string("Filename").value_or("").empty()) {
                const std::size_t ord = ordinals.size();
                ordinals.emplace(&c, ord);
            }
        }
    }
    std::size_t child_index = 0;
    for (const char* list_name : {"Children", "Wheels", "Doors", "Superstructures"}) {
        const model::PropertyNode* l = find_child_ci(proto, list_name);
        if (!l) {
            continue;
        }
        for (const auto& c : l->children) {
            if (!equal_ci(c.name, "Child")) {
                continue;
            }
            const std::size_t idx = child_index++;
            const std::string file = c.get_string("Filename").value_or("");
            if (file.empty()) {
                continue;
            }
            const std::string key = lower(file);
            if (std::find(visiting.begin(), visiting.end(), key) != visiting.end()) {
                continue; // cycle guard
            }
            if (budget <= 0) {
                return;
            }
            --budget;
            const ChildProto* parsed = child_prototype(read, file, key, cache);
            if (!parsed) {
                continue;
            }
            const model::PropertyNode* child_proto = parsed->doc.root.child("Prototype");
            if (!child_proto) {
                continue;
            }
            const Mat4 xf = mul_mat4(parent_xf, parse_child_transform(c));
            model::UnitChild* target_child = root_child;
            std::string att = root_attachment;
            if (depth == 0) {
                if (idx < out.children.size()) {
                    target_child = &out.children[idx];
                    att = lower(target_child->name);
                }
            }
            const model::UnitPrototype& cu = parsed->unit;
            const bool on = instantiated && c.get_int("Instantiate").value_or(1) != 0;
            // Spawned vehicles can show optional children even when the map
            // default is off. Bound extra mesh reads for deeply nested mods.
            if (out.flying() && budget >= kMaxAttached - 32)
                read_rotor_times(read, *child_proto, out, cache);
            if (target_child) {
                target_child->carries |= cu.carries;
                for (const std::string& cmd : cu.commands) {
                    if (std::find(target_child->commands.begin(), target_child->commands.end(), cmd) ==
                        target_child->commands.end()) {
                        target_child->commands.push_back(cmd);
                    }
                }
                if (target_child->siren.empty() && !cu.siren.empty()) {
                    target_child->siren = cu.siren;
                }
            }
            for (std::size_t di = 0; di < cu.doors.size(); ++di) {
                model::UnitDoor d = cu.doors[di];
                d.position = mul_point(xf, d.position);
                const std::string base_name = d.name.empty() ? "door_" + std::to_string(di) : d.name;
                d.name = att.empty() ? base_name : att + "/" + base_name;
                d.attachment = att;
                out.doors.push_back(std::move(d));
            }
            // Connectors carry no attachment to switch them by: a part that is off adds none.
            if (on) {
                for (const Vec3& conn : cu.connectors) {
                    out.connectors.push_back(mul_point(xf, conn));
                }
                for (const std::string& group : cu.light_groups) {
                    add_light_group(out.light_groups, group);
                }
            }
            const auto ordinal = ordinals.find(&c);
            const std::string child_scope = (scope.empty() ? std::string() : scope + "/") + "c" +
                                            std::to_string(ordinal != ordinals.end() ? ordinal->second : 0);
            if (on) {
                for (const std::string& beacon : cu.beacons) {
                    add_light_group(out.beacons, child_scope + "/" + beacon);
                }
            }
            visiting.push_back(key);
            merge_children_recursive(read, *child_proto, xf, depth + 1, att, target_child, on, out, visiting,
                                     cache, budget, child_scope);
            visiting.pop_back();
        }
    }
}

// Keep only the node table on the server. A lightbar may occur on hundreds of vehicles.
std::vector<model::MeshNode> read_nodes(const FileReader& read, const std::string& path) {
    const auto key = lower(path);
    const bool baked = key.ends_with(".oemesh");
    if (baked) {
        if (const auto bytes = read(path)) {
            if (auto result = native::read_baked_mesh(*bytes))
                return std::move(result->mesh.nodes);
        }
        return {};
    }
    const auto source = read(path);
    if (!source)
        return read_nodes(read, native::baked_mesh_path(path));
    gltf::ImportSettings settings;
    if (auto text = read(path.substr(0, path.find_last_of('.')) + ".import.toml")) {
        if (auto parsed = gltf::parse_import_settings(
                std::string_view(reinterpret_cast<const char*>(text->data()), text->size())))
            settings = *parsed;
    }
    const auto dir = path.substr(0, path.find_last_of("/\\") + 1);
    auto imported =
        gltf::read_gltf(*source, settings, [&](const std::string& name) { return read(dir + name); });
    return imported ? std::move(imported->mesh.nodes) : std::vector<model::MeshNode>{};
}

struct MountedParts {
    std::vector<model::MountedLightGroup> groups;
    std::vector<model::MeshChild> mounts;
};

void mesh_children(const FileReader& read, const model::PropertyNode& proto, ChildCache& cache,
                   std::vector<std::string>& visiting, const Mat4& world, int& budget,
                   std::vector<model::MeshChild>& out, MountedParts& mounted,
                   const std::string& parent_prefix) {
    if (proto.get_int("isparticle").value_or(0))
        return;
    const auto file = proto.get_string("ModelName").value_or("");
    const auto key = lower(file);
    model::MeshChildNames names(proto);
    if (key.ends_with(".glb") || key.ends_with(".gltf") || key.ends_with(".oemesh")) {
        std::shared_ptr<const std::vector<model::MeshNode>> nodes;
        {
            const std::scoped_lock lock(cache.mutex);
            if (const auto it = cache.nodes.find(key); it != cache.nodes.end())
                nodes = it->second;
        }
        if (!nodes) {
            nodes = std::make_shared<const std::vector<model::MeshNode>>(read_nodes(read, file));
            const std::scoped_lock lock(cache.mutex);
            cache.nodes.try_emplace(key, nodes);
        }
        for (const auto& node : *nodes) {
            out.push_back(names.add(node.name, mul_point(world, node.origin)));
        }
    }
    if (visiting.size() >= 5)
        return;
    std::size_t ordinal = 0;
    for (const auto& group : proto.children) {
        for (const auto& c : group.children) {
            const auto path = c.name == "Child" ? c.get_string("Filename").value_or("") : "";
            if (path.empty())
                continue;
            const auto index = ordinal++;
            if (--budget < 0 || out.size() >= model::kMaxMeshChildren)
                return;
            const auto child_key = lower(path);
            if (std::ranges::find(visiting, child_key) != visiting.end())
                continue;
            const auto* parsed = child_prototype(read, path, child_key, cache);
            const auto* child = parsed ? parsed->doc.root.child("Prototype") : nullptr;
            if (!child)
                continue;
            const auto prefix = model::MeshChildNames::prefix(c, index);
            const auto path_prefix = parent_prefix + prefix;
            if (!parsed->unit.light_groups.empty())
                model::add_mounted_groups(mounted.groups, path_prefix, parsed->unit.light_groups);
            std::vector<model::MeshChild> parts;
            visiting.push_back(child_key);
            const auto placement = mul_mat4(world, parse_child_transform(c));
            mesh_children(read, *child, cache, visiting, placement, budget, parts, mounted, path_prefix);
            visiting.pop_back();
            if (!parent_prefix.empty() && equal_ci(group.name, "Children") &&
                !c.get_string("Name").value_or("").empty()) {
                mounted.mounts.push_back({path_prefix.substr(0, path_prefix.size() - 1),
                                          mul_point(placement, {}), 0,
                                          c.get_int("Instantiate").value_or(1) != 0});
            }
            if (parts.empty())
                continue;
            for (const auto& part : parts) {
                if (out.size() >= model::kMaxMeshChildren)
                    return;
                out.push_back(names.add(prefix + part.name, part.origin, part.enabled));
            }
        }
    }
    if (parent_prefix.empty()) {
        for (auto& mount : mounted.mounts) {
            if (out.size() >= model::kMaxMeshChildren)
                break;
            out.push_back(names.add(std::move(mount.name), mount.origin, mount.enabled));
        }
    }
}

void merge_child_unit_prototypes(const FileReader& read, const model::PropertyDocument& doc, const std::string& path,
                                 model::UnitPrototype& out, ChildCache& cache) {
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto) {
        return;
    }
    if (out.flying()) read_rotor_times(read, *proto, out, cache);
    std::vector<std::string> visiting{lower(path)};
    int budget = kMaxAttached;
    merge_children_recursive(read, *proto, Mat4::identity(), 0, {}, nullptr, true, out, visiting, cache, budget, {});
    // Append only after the functional pass, which holds pointers into out.children.
    std::vector<model::MeshChild> meshes;
    budget = kMaxAttached;
    MountedParts mounted;
    mesh_children(read, *proto, cache, visiting, Mat4::identity(), budget, meshes, mounted, {});
    const auto& groups = mounted.groups;
    if ((!out.person && (out.wheels > 0 || out.flying())) || !groups.empty())
        read_light_groups(read, path, out);
    // Reserve every shared switch first, even on an optional, initially hidden part.
    for (const auto& entry : groups)
        add_light_group(out.light_groups, entry.group);
    for (const auto& entry : groups) {
        if (out.light_groups.size() >= model::kMaxSetupGroups)
            break;
        add_light_group(out.light_groups, entry.path);
    }
    for (const auto& part : meshes) {
        auto& child = out.children.emplace_back();
        child.mesh = true;
        child.name = part.name;
        child.id = part.id;
        child.position = part.origin;
        child.instantiate = part.enabled;
    }
}

} // namespace

model::PrototypeData prototype_data(const FileReader& read, const std::string& path,
                                    const std::unordered_map<std::string, std::pair<int, int>>& seats,
                                    const model::RotorAnimations& rotor) {
    model::PrototypeData out;
    const auto doc = read_prototype_tree(read, path);
    if (!doc) {
        return out;
    }
    out.unit = unit_prototype(*doc);
    ChildCache children(rotor);
    // Reuse the parsed prototype and the same model read for size and rotor timing.
    if (const auto* proto = doc->root.child("Prototype")) {
        const auto model = proto->get_string("ModelName");
        if (model && !model->empty()) {
            ChildCache::Timing timing;
            if (const auto bytes = read(*model)) {
                if (const auto mesh = read_v3o_summary(*bytes, out.unit->flying())) {
                    const auto& b = mesh->bounds;
                    if (b.max.x >= b.min.x) out.size = std::pair{b.max.x - b.min.x, b.max.y - b.min.y};
                    if (out.unit->flying()) timing = rotor_times(*mesh, rotor);
                }
            }
            if (out.unit->flying()) children.rotors.emplace(lower(*model), timing);
        }
    }
    merge_child_unit_prototypes(read, *doc, path, *out.unit, children);
    if (out.unit->flying()) out.airframe = collision_shapes(*doc);
    apply_seats(*out.unit, seats, lower(path));
    out.fire = fire_prototype(*doc);
    return out;
}

std::unordered_map<std::string, model::UnitPrototype>
unit_prototypes(const FileReader& read, const model::Map& map,
                const std::unordered_map<std::string, std::pair<int, int>>& seats,
                const std::vector<std::string>& more, const model::RotorAnimations& rotor) {
    std::unordered_map<std::string, model::UnitPrototype> out;
    std::unordered_map<std::string, bool> tried;
    ChildCache children(rotor);
    struct Wanted {
        std::string key;
        const std::string* path;
        bool only_if_relevant;
        std::optional<model::UnitPrototype> unit;
    };
    std::vector<Wanted> wanted; // each once, in the order asked for
    const auto add = [&](const std::string& path, bool only_if_relevant = false) {
        if (path.empty()) {
            return;
        }
        std::string key = lower(path);
        if (tried.emplace(key, true).second) {
            wanted.push_back({std::move(key), &path, only_if_relevant, {}});
        }
    };
    const auto make = [&](Wanted& w) {
        const auto doc = read_prototype_tree(read, *w.path);
        if (!doc) {
            return;
        }
        model::UnitPrototype u = unit_prototype(*doc);
        merge_child_unit_prototypes(read, *doc, *w.path, u, children);
        if (w.only_if_relevant && u.object_flags == 0 && !u.hydrant && !u.jumppad && u.connectors.empty() &&
            u.doors.empty() && u.animations.empty() && u.surface_terrain.empty() && u.light_groups.empty() &&
            (u.children.empty() || !u.children.back().mesh)) {
            return; // plain scenery: nothing a unit uses
        }
        apply_seats(u, seats, w.key);
        w.unit = std::move(u);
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
    parallel_for(wanted.size(), [&](std::size_t i) { make(wanted[i]); }, 8);
    for (Wanted& w : wanted) {
        if (w.unit) {
            out.emplace(std::move(w.key), std::move(*w.unit));
        }
    }
    return out;
}

void place_house_controls(const FileReader& read, model::Map& map) {
    std::uint32_t last = 0;
    for (const auto& obj : map.objects) last = std::max(last, obj.id);
    for (const auto& entity : map.entities) last = std::max(last, entity.id);

    ChildCache cache;
    std::vector<model::MapObject> controls;
    for (auto& obj : map.objects) {
        if (obj.kind != model::MapObjectKind::OpenHouse || obj.prototype.empty()) continue;
        const auto* house = child_prototype(read, obj.prototype, lower(obj.prototype), cache);
        const auto* proto = house ? house->doc.root.child("Prototype") : nullptr;
        const auto* list = proto ? find_child_ci(*proto, "Children") : nullptr;
        if (!list) continue;
        Mat4 parent;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) parent.m[i][j] = obj.rotation.m[i][j];
        }
        parent.m[0][3] = obj.position.x;
        parent.m[1][3] = obj.position.y;
        parent.m[2][3] = obj.position.z;
        for (const auto& child : list->children) {
            if (!equal_ci(child.name, "Child")) continue;
            const auto name = child.get_string("Name");
            const auto file = child.get_string("Filename");
            const int id = child.get_int("ID").value_or(-1);
            if (!name || name->empty() || equal_ci(*name, "Unnamed") || !file || file->empty() || id < 0 ||
                !model::child_on_at_start(obj, static_cast<std::uint32_t>(id),
                                          child.get_int("Instantiate").value_or(1) != 0)) continue;
            // Other named attachments (fire effects, wheels, glass) must remain
            // under the house's control when scripts toggle their visibility.
            const auto* part = child_prototype(read, *file, lower(*file), cache);
            constexpr std::uint32_t kUsable = 1u << 2;
            if (!part || !(part->unit.object_flags & kUsable)) continue;
            if (last == UINT32_MAX || controls.size() >= 65536) break;
            auto& marker = obj.extra.children.emplace_back();
            marker.name = "oe_separate_control";
            marker.set("id", id);
            auto& target = controls.emplace_back();
            target.id = ++last;
            target.name = *name;
            target.prototype = *file;
            const Mat4 world = mul_mat4(parent, parse_child_transform(child));
            target.position = mul_point(world, {});
            target.bounds = {target.position, target.position};
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) target.rotation.m[i][j] = world.m[i][j];
            }
        }
    }
    for (auto& target : controls) map.objects.push_back(std::move(target));
}

std::vector<InteriorMesh> open_house_meshes(const FileReader& read, const model::PropertyDocument& doc) {
    std::vector<InteriorMesh> out;
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto) {
        return out;
    }
    auto load_v3o = [&](const std::string& model_path) -> std::optional<model::Mesh> {
        if (model_path.empty()) {
            return std::nullopt;
        }
        const auto data = read(model_path);
        if (!data) {
            return std::nullopt;
        }
        auto mesh = read_v3o(*data);
        if (!mesh.ok() || mesh->vertices.empty() || mesh->triangles.empty()) {
            return std::nullopt;
        }
        return std::move(*mesh);
    };
    if (const auto model_name = proto->get_string("ModelName")) {
        if (auto mesh = load_v3o(*model_name)) {
            out.push_back({std::move(*mesh), true});
        }
    }
    const auto add_part = [&](const model::PropertyNode& child, const std::string& file, bool walkable) {
        const auto cdoc = read_prototype_tree(read, file);
        const auto* cproto = cdoc ? cdoc->root.child("Prototype") : nullptr;
        if (!cproto) return;
        const auto model_name = cproto->get_string("ModelName");
        if (!model_name) return;
        auto mesh = load_v3o(*model_name);
        if (!mesh) return;
        const Mat4 tx = parse_child_transform(child);
        for (auto& v : mesh->vertices) {
            v.position = mul_point(tx, v.position);
        }
        out.push_back({std::move(*mesh), walkable});
    };
    // Walls are structural attachments, not optional Children. As in the viewer, their
    // filenames and Instantiate do not select them. Leave Doors and Ceiling out of the bake.
    if (const auto* walls = find_child_ci(*proto, "Walls")) {
        for (const auto& child : walls->children) {
            if (!equal_ci(child.name, "Child")) continue;
            const int mask = child.get_int("BurnStatus").value_or(7) & 7;
            if (mask && !(mask & 1)) continue; // only visible after burning; zero means all states
            const auto file = child.get_string("Filename");
            if (file && !file->empty()) add_part(child, *file, false);
        }
    }
    const model::PropertyNode* list = find_child_ci(*proto, "Children");
    if (!list) {
        return out;
    }
    for (const auto& child : list->children) {
        if (!equal_ci(child.name, "Child") || child.get_int("Instantiate").value_or(1) != 0) {
            continue;
        }
        const auto file = child.get_string("Filename");
        if (!file || file->empty()) {
            continue;
        }
        const std::string f = lower(*file);
        if (f.find("ceiling") != std::string::npos || f.find("roof") != std::string::npos ||
            f.find("door") != std::string::npos || f.find("window") != std::string::npos) {
            continue;
        }
        const bool is_wall = f.find("wall") != std::string::npos;
        const bool is_floor = f.find("floor") != std::string::npos || f.find("stair") != std::string::npos;
        if (!is_wall && !is_floor) {
            continue;
        }
        add_part(child, *file, is_floor);
    }
    return out;
}

bool is_open_house_floor(std::string_view model_path) {
    std::string path = lower(std::string(model_path));
    std::replace(path.begin(), path.end(), '\\', '/');
    const auto slash = path.rfind('/');
    return slash != std::string::npos && path.find("openhouses/") < slash &&
           path.find("floor", slash) != std::string::npos;
}

} // namespace oe::codec::legacy

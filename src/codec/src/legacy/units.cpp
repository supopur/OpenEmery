#include "oe/codec/legacy/units.hpp"

#include "oe/codec/legacy/e4p.hpp"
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

// Person data of a prototype: <Prototype Role SquadType Gender AnimalRole>,
// <Resistance><Type index value/></Resistance> and the animations that mark the
// paramedic team and the rescue dog (docs/formats/e4p.md, "Person data").
model::PersonPrototype person_prototype(const model::PropertyNode& proto) {
    model::PersonPrototype p;
    p.role = proto.get_int("Role").value_or(1);
    p.squad_type = proto.get_int("SquadType").value_or(0);
    p.gender = proto.get_int("Gender").value_or(0);
    p.animal_role = proto.get_int("AnimalRole").value_or(0);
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

model::UnitPrototype unit_prototype(const model::PropertyDocument& doc) {
    model::UnitPrototype out;
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto) {
        return out;
    }
    // TaskType holds the VehicleType number of vehicles (TLF 8, RTW 24, ITW 20,
    // taxi 25, civil cars 0) and, likely, the PersonType of persons.
    out.type = std::max(0, proto->get_int("TaskType").value_or(0));
    const int terrain = proto->get_int("TerrainClass").value_or(0);
    if (terrain >= 0 && terrain < static_cast<int>(model::kMoverClassCount)) {
        out.mover_class = static_cast<model::MoverClass>(terrain);
    }
    if (const int n = proto->get_int("NumPassengers").value_or(0); n > 0) {
        out.passengers = n;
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
    if (proto->find("Role") || find_child_ci(*proto, "Resistance")) {
        out.person = person_prototype(*proto);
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

std::unordered_map<std::string, model::UnitPrototype>
unit_prototypes(const FileReader& read, const model::Map& map,
                const std::unordered_map<std::string, std::pair<int, int>>& seats) {
    std::unordered_map<std::string, model::UnitPrototype> out;
    std::unordered_map<std::string, bool> tried;
    const auto add = [&](const std::string& path) {
        if (path.empty()) {
            return;
        }
        std::string key = lower(path);
        if (!tried.emplace(key, true).second) {
            return;
        }
        const auto data = read(path);
        if (!data) {
            return;
        }
        const auto doc = read_e4p(*data);
        if (!doc) {
            return;
        }
        model::UnitPrototype u = unit_prototype(*doc);
        if (const auto it = seats.find(key); it != seats.end()) {
            if (u.passengers < 0) {
                u.passengers = it->second.first;
            }
            if (u.transports < 0) {
                u.transports = it->second.second;
            }
        }
        out.emplace(std::move(key), std::move(u));
    };
    for (const auto& o : map.objects) {
        if (o.kind == model::MapObjectKind::Vehicle || o.kind == model::MapObjectKind::Person ||
            o.kind == model::MapObjectKind::OpenHouse) {
            add(o.prototype);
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
    return out;
}

} // namespace oe::codec::legacy

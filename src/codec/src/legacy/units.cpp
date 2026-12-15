#include "oe/codec/legacy/units.hpp"

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/xml.hpp"

#include <algorithm>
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
        const auto data = read(path);
        if (!data) {
            return;
        }
        const auto doc = read_e4p(*data);
        if (!doc) {
            return;
        }
        model::UnitPrototype u = unit_prototype(*doc);
        if (only_if_relevant && u.object_flags == 0 && !u.hydrant && u.connectors.empty() && u.doors.empty()) {
            return; // plain scenery: nothing a unit uses
        }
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

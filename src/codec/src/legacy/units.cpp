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

} // namespace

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
    for (const auto& path : more) {
        add(path);
    }
    return out;
}

} // namespace oe::codec::legacy

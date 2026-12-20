#include "oe/codec/native/markers.hpp"
#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <cmath>
#include <set>

namespace oe::codec::native {

std::string marker_path(std::string asset) {
    std::replace(asset.begin(), asset.end(), '\\', '/');
    if (asset.ends_with("/map.toml")) asset.resize(asset.size() - 9);
    const auto dot = asset.find_last_of('.');
    if (dot != std::string::npos && asset.find('/', dot) == std::string::npos) asset.resize(dot);
    return asset + ".oemarkers.toml";
}

Result<Markers> read_markers(std::string_view text) {
    if (text.size() > 1024 * 1024) return make_error("Marker file exceeds 1 MiB");
    auto root = parse_toml(text);
    if (!root) return root.error();
    const auto* list = root->find("marker");
    const auto* array = list ? std::get_if<Array>(&list->data) : nullptr;
    if (root->get_int("schema") != 1 || !array) return make_error("Expected schema 1 and marker array");
    Markers result;
    std::set<std::string> names, inventory;
    for (const auto& entry : *array) {
        const auto* row = std::get_if<Table>(&entry.data);
        if (!row) return make_error("Expected a marker table");
        PositionMarker m;
        m.name = row->get_string("name");
        m.door = row->get_string("door");
        if (m.name.empty() || !names.insert(m.name).second || m.name.find('\0') != std::string::npos)
            return make_error("Missing or duplicate marker name: " + m.name);
        auto number = [&](const char* key, float& out) {
            const auto* v = row->find(key);
            if (!v) return false;
            if (const auto* d = std::get_if<double>(&v->data)) out = static_cast<float>(*d);
            else if (const auto* i = std::get_if<std::int64_t>(&v->data)) out = static_cast<float>(*i);
            else return false;
            return std::isfinite(out);
        };
        if (!number("x", m.position.x) || !number("y", m.position.y) || !number("z", m.position.z) ||
            !number("yaw", m.yaw)) return make_error("Invalid coordinates or yaw on " + m.name);
        const auto optional = [&](const char* key, float& field) {
            return !row->find(key) || number(key, field);
        };
        if (!optional("roll", m.roll) || !optional("tilt", m.tilt) ||
            !optional("scale_x", m.scale.x) || !optional("scale_y", m.scale.y) ||
            !optional("scale_z", m.scale.z) || m.scale.x <= 0 || m.scale.y <= 0 || m.scale.z <= 0)
            return make_error("Invalid rotation or scale on " + m.name);
        const auto flag = [&](const char* key, bool& value) {
            const auto* field = row->find(key);
            if (!field) return true;
            const auto* boolean = std::get_if<bool>(&field->data);
            if (boolean) value = *boolean;
            return boolean != nullptr;
        };
        if (!flag("hidden", m.hidden) || !flag("locked", m.locked))
            return make_error("Invalid editor flags on " + m.name);
        if (const auto* contents = row->find("equipment")) {
            const auto* items = std::get_if<Table>(&contents->data);
            if (!items) return make_error("Expected an equipment table on " + m.name);
            for (const auto& [key, val] : items->entries) {
                const auto* count = std::get_if<std::int64_t>(&val.data);
                if (key.empty() || !count || *count < 1 || *count > 65535)
                    return make_error("Invalid item or capacity on " + m.name);
                if (key.size() > 72 || key.find('\0') != std::string::npos || !inventory.insert(key).second)
                    return make_error("Invalid or duplicate equipment key: " + key);
                m.equipment.emplace(key, static_cast<int>(*count));
            }
        }
        result.push_back(std::move(m));
    }
    return result;
}

std::string write_markers(const Markers& markers) {
    Table root;
    root.set("schema", 1);
    Array list;
    for (const auto& m : markers) {
        Table row;
        row.set("name", m.name);
        row.set("x", double(m.position.x));
        row.set("y", double(m.position.y));
        row.set("z", double(m.position.z));
        row.set("yaw", double(m.yaw));
        if (m.roll != 0) row.set("roll", double(m.roll));
        if (m.tilt != 0) row.set("tilt", double(m.tilt));
        if (m.scale.x != 1) row.set("scale_x", double(m.scale.x));
        if (m.scale.y != 1) row.set("scale_y", double(m.scale.y));
        if (m.scale.z != 1) row.set("scale_z", double(m.scale.z));
        if (m.hidden) row.set("hidden", true);
        if (m.locked) row.set("locked", true);
        if (!m.door.empty()) row.set("door", m.door);
        Table items;
        for (const auto& [key, count] : m.equipment) items.set(key, count);
        if (!m.equipment.empty()) row.set("equipment", std::move(items));
        list.emplace_back(std::move(row));
    }
    root.set("marker", std::move(list));
    return write_toml(root);
}

} // namespace oe::codec::native

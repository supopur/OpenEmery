#include "oe/codec/legacy/vehicle_sizes.hpp"

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/v3o.hpp"

#include <algorithm>

namespace oe::codec::legacy {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return s;
}

} // namespace

std::optional<Aabb> prototype_model_bounds(const FileReader& read, const std::string& prototype_path) {
    const auto data = read(prototype_path);
    if (!data) {
        return std::nullopt;
    }
    const auto doc = read_e4p(*data);
    if (!doc) {
        return std::nullopt;
    }
    const model::PropertyNode* proto = doc->root.child("Prototype");
    if (!proto) {
        return std::nullopt;
    }
    const auto model_name = proto->get_string("ModelName");
    if (!model_name || model_name->empty()) {
        return std::nullopt;
    }
    const auto model_data = read(*model_name);
    if (!model_data) {
        return std::nullopt;
    }
    const auto mesh = read_v3o(*model_data);
    if (!mesh || mesh->bounds.max.x < mesh->bounds.min.x) {
        return std::nullopt;
    }
    return mesh->bounds;
}

std::unordered_map<std::string, std::pair<float, float>> vehicle_sizes(const FileReader& read,
                                                                        const model::Map& map) {
    std::unordered_map<std::string, std::pair<float, float>> out;
    std::unordered_map<std::string, bool> tried;
    const auto add = [&](const std::string& path) {
        std::string key = lower(path);
        if (tried.emplace(key, true).second) {
            if (const auto b = prototype_model_bounds(read, path)) {
                out.emplace(std::move(key), std::pair{b->max.x - b->min.x, b->max.y - b->min.y});
            }
        }
    };
    for (const auto& o : map.objects) {
        if (o.kind == model::MapObjectKind::Vehicle) {
            add(o.prototype);
        }
    }
    for (const auto& e : map.entities) {
        if (e.kind == model::MapEntityKind::SpawnPoint && e.spawn.kind == 1) {
            for (const auto& c : e.spawns) {
                add(c.prototype);
            }
        }
    }
    return out;
}

} // namespace oe::codec::legacy

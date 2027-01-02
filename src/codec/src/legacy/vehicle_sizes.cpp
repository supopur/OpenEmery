#include "oe/codec/legacy/vehicle_sizes.hpp"

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/core/parallel.hpp"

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
    const auto doc = read_prototype_tree(read, prototype_path);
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
    const auto mesh = read_v3o_summary(*model_data, false);
    if (!mesh || mesh->bounds.max.x < mesh->bounds.min.x) {
        return std::nullopt;
    }
    return mesh->bounds;
}

VehicleFootprints vehicle_footprints(const FileReader& read, const model::Map& map) {
    VehicleFootprints out;
    std::unordered_map<std::string, bool> tried;
    struct Wanted {
        std::string key;
        const std::string* path;
        std::optional<Aabb> bounds;
    };
    std::vector<Wanted> wanted; // each once, in map order
    const auto add = [&](const std::string& path) {
        std::string key = lower(path);
        if (tried.emplace(key, true).second) {
            wanted.push_back({std::move(key), &path, {}});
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
    parallel_for(
        wanted.size(), [&](std::size_t i) { wanted[i].bounds = prototype_model_bounds(read, *wanted[i].path); },
        4);
    for (Wanted& w : wanted) {
        if (const auto& b = w.bounds) {
            out.sizes.emplace(w.key, std::pair{b->max.x - b->min.x, b->max.y - b->min.y});
            out.centers.emplace(std::move(w.key),
                                std::pair{(b->min.x + b->max.x) * 0.5f, (b->min.y + b->max.y) * 0.5f});
        }
    }
    return out;
}

std::unordered_map<std::string, std::pair<float, float>> vehicle_sizes(const FileReader& read,
                                                                        const model::Map& map) {
    return vehicle_footprints(read, map).sizes;
}

} // namespace oe::codec::legacy

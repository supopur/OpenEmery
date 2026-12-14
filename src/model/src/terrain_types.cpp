#include "oe/model/terrain_types.hpp"

namespace oe::model {

const TerrainType* TerrainTypes::find(std::string_view name) const {
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    for (const auto& t : types) {
        if (t.name.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (std::size_t i = 0; i < name.size() && same; ++i) {
            same = lower(t.name[i]) == lower(name[i]);
        }
        if (same) {
            return &t;
        }
    }
    return nullptr;
}

} // namespace oe::model

#include "oe/model/fire_data.hpp"

namespace oe::model {

const FireMaterial* FireMaterials::find(std::string_view name) const {
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    for (auto it = materials.rbegin(); it != materials.rend(); ++it) {
        if (it->name.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (std::size_t i = 0; i < name.size() && same; ++i) {
            same = lower(it->name[i]) == lower(name[i]);
        }
        if (same) {
            return &*it;
        }
    }
    return nullptr;
}

std::string_view fire_class_name(FireClass c) {
    switch (c) {
    case FireClass::Solid: return "solid";
    case FireClass::Liquid: return "liquid";
    case FireClass::Gas: return "gas";
    case FireClass::Metal: return "metal";
    case FireClass::Electrical: return "electrical";
    case FireClass::CookingOil: return "cooking_oil";
    case FireClass::Count: break;
    }
    return "unknown";
}

} // namespace oe::model

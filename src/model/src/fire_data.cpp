#include "oe/model/fire_data.hpp"

#include <algorithm>

namespace oe::model {
namespace {

char lower_char(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), lower_char);
    return out;
}

bool has(const std::string& haystack, std::string_view needle) {
    return haystack.find(needle) != std::string::npos;
}

} // namespace

const FireMaterial* FireMaterials::find(std::string_view name) const {
    for (auto it = materials.rbegin(); it != materials.rend(); ++it) {
        if (it->name.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (std::size_t i = 0; i < name.size() && same; ++i) {
            same = lower_char(it->name[i]) == lower_char(name[i]);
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

std::optional<FireClass> parse_fire_class(std::string_view name) {
    while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) {
        name.remove_prefix(1);
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
        name.remove_suffix(1);
    }
    const std::string n = lower_ascii(name);
    if (n == "solid" || n == "a" || n == "class_a" || n == "ordinary") {
        return FireClass::Solid;
    }
    if (n == "liquid" || n == "b" || n == "class_b") {
        return FireClass::Liquid;
    }
    if (n == "gas" || n == "c" || n == "class_c") {
        return FireClass::Gas;
    }
    if (n == "metal" || n == "d" || n == "class_d") {
        return FireClass::Metal;
    }
    if (n == "electrical" || n == "e" || n == "class_e") {
        return FireClass::Electrical;
    }
    if (n == "cooking_oil" || n == "cookingoil" || n == "grease" || n == "fat" || n == "f" ||
        n == "class_f") {
        return FireClass::CookingOil;
    }
    return std::nullopt;
}

std::string_view fire_category_name(FireCategory c) {
    switch (c) {
    case FireCategory::Standard: return "standard";
    case FireCategory::Room: return "room";
    case FireCategory::Building: return "building";
    case FireCategory::Car: return "car";
    case FireCategory::Lorry: return "lorry";
    case FireCategory::Tree: return "tree";
    case FireCategory::Bush: return "bush";
    case FireCategory::Grass: return "grass";
    case FireCategory::Petrol: return "petrol";
    case FireCategory::Oil: return "oil";
    case FireCategory::Gas: return "gas";
    case FireCategory::Electrical: return "electrical";
    case FireCategory::Fryer: return "fryer";
    case FireCategory::Metal: return "metal";
    case FireCategory::Tyres: return "tyres";
    case FireCategory::Plastic: return "plastic";
    case FireCategory::Explosion: return "explosion";
    case FireCategory::Person: return "person";
    case FireCategory::Count: break;
    }
    return "unknown";
}

FireCategory classify_material_category(std::string_view material_name, bool inside) {
    const std::string n = lower_ascii(material_name);
    if (n.empty()) {
        return inside ? FireCategory::Room : FireCategory::Standard;
    }
    if (has(n, "person") || has(n, "persweak")) {
        return FireCategory::Person;
    }
    if (has(n, "explo") || has(n, "bomb") || has(n, "kazonka")) {
        return FireCategory::Explosion;
    }
    if (has(n, "cooking") || has(n, "fryer") || has(n, "kitchen")) {
        return FireCategory::Fryer;
    }
    if (has(n, "magnes") || has(n, "metal")) {
        return FireCategory::Metal;
    }
    if (has(n, "interior") || has(n, "room") || has(n, "indoor")) {
        return FireCategory::Room;
    }
    if (has(n, "transformer") || has(n, "electr") || has(n, "generator") || has(n, "ebox") || has(n, "lamp")) {
        return FireCategory::Electrical;
    }
    if (has(n, "gas")) {
        return FireCategory::Gas;
    }
    if (has(n, "petrol") || has(n, "gasoline") || has(n, "benz")) {
        return FireCategory::Petrol;
    }
    if (has(n, "oil") || has(n, "fuel") || has(n, "pipeline") || has(n, "diesel")) {
        return FireCategory::Oil;
    }
    if (inside) {
        return FireCategory::Room;
    }
    if (has(n, "tree") || has(n, "forest")) {
        return FireCategory::Tree;
    }
    if (has(n, "bush") || has(n, "hedge")) {
        return FireCategory::Bush;
    }
    if (has(n, "grass") || has(n, "meadow") || has(n, "lawn")) {
        return FireCategory::Grass;
    }
    if (has(n, "truck") || has(n, "bus") || has(n, "convoy") || has(n, "lorry") || has(n, "lkw")) {
        return FireCategory::Lorry;
    }
    if (has(n, "car") || has(n, "vehicle")) {
        return FireCategory::Car;
    }
    if (has(n, "house") || has(n, "office") || has(n, "apartm") || has(n, "bank") || has(n, "shop") ||
        has(n, "facility") || has(n, "factory") || has(n, "depot") || has(n, "hall") || has(n, "building") ||
        has(n, "quarter") || has(n, "refinery") || has(n, "tower") || has(n, "restaurant") || has(n, "mall") ||
        has(n, "centre") || has(n, "center") || has(n, "ruin") || has(n, "stable") || has(n, "tunnel")) {
        return FireCategory::Building;
    }
    if (has(n, "tire") || has(n, "tyre")) {
        return FireCategory::Tyres;
    }
    if (has(n, "plastic")) {
        return FireCategory::Plastic;
    }
    return FireCategory::Standard;
}

FireClass category_fire_class(FireCategory c) {
    switch (c) {
    case FireCategory::Petrol:
    case FireCategory::Oil:
        return FireClass::Liquid;
    case FireCategory::Gas:
        return FireClass::Gas;
    case FireCategory::Electrical:
        return FireClass::Electrical;
    case FireCategory::Fryer:
        return FireClass::CookingOil;
    case FireCategory::Metal:
        return FireClass::Metal;
    default:
        return FireClass::Solid;
    }
}

} // namespace oe::model

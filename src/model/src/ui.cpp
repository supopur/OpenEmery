#include "oe/model/ui.hpp"

#include <algorithm>

namespace oe::model {
namespace {

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

} // namespace

const std::string* UiElement::attribute(std::string_view key) const {
    for (const auto& [k, v] : extra) {
        if (equal_ci(k, key)) {
            return &v;
        }
    }
    return nullptr;
}

const UiElement* UiElement::child(std::string_view child_id) const {
    for (const auto& c : children) {
        if (equal_ci(c.id, child_id)) {
            return &c;
        }
    }
    return nullptr;
}

const UiElement* UiElement::find(std::string_view path) const {
    const UiElement* at = this;
    while (at && !path.empty()) {
        const std::size_t slash = path.find('/');
        at = at->child(path.substr(0, slash));
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
    }
    return at;
}

std::string unit_prototype_key(std::string_view prototype) {
    if (const std::size_t colon = prototype.find(':'); colon != std::string_view::npos && colon < 6) {
        prototype.remove_prefix(colon + 1);
    }
    while (!prototype.empty() && (prototype.front() == '/' || prototype.front() == '\\')) {
        prototype.remove_prefix(1);
    }
    std::string key(prototype);
    for (char& c : key) {
        c = c == '\\' ? '/' : lower(c);
    }
    return key;
}

const UnitEntry* UnitCatalog::find(std::string_view id) const {
    for (const auto& u : units) {
        if (u.id.size() == id.size() &&
            std::equal(u.id.begin(), u.id.end(), id.begin(), [](char a, char b) {
                auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
                return low(a) == low(b);
            })) {
            return &u;
        }
    }
    return nullptr;
}

const UnitEntry* UnitCatalog::for_prototype(std::string_view prototype, std::string* variant) const {
    const std::string key = unit_prototype_key(prototype);
    if (const UnitPortrait* portrait = portrait_of(prototype)) {
        for (const auto& u : units) {
            if (equal_ci(u.id, portrait->unit)) {
                if (variant) {
                    *variant = portrait->variant;
                }
                return &u;
            }
        }
    }
    for (const auto& u : units) { // free play prototype of a unit
        if (!u.prototype.empty() && unit_prototype_key(u.prototype) == key) {
            if (variant) {
                variant->clear();
            }
            return &u;
        }
    }
    return nullptr;
}

std::string portrait_name(const StringTable& strings, const UnitPortrait& portrait) {
    const auto shown = [&](const std::string& id) -> const std::string* {
        const std::string* t = strings.find(id);
        return t && !t->empty() ? t : nullptr;
    };
    if (!portrait.text.empty()) {
        if (const auto* t = shown(portrait.text)) return *t;
        if (const auto* t = shown("ID_PORTRAIT_" + portrait.text)) return *t;
    }
    if (!portrait.unit.empty()) {
        if (const auto* t = shown("ID_NAME_" + portrait.unit)) return *t;
    }
    return portrait.text;
}

const UnitPortrait* UnitCatalog::portrait_of(std::string_view prototype) const {
    std::string key = unit_prototype_key(prototype);
    if (const auto it = portraits.find(key); it != portraits.end()) {
        return &it->second;
    }
    for (const std::string_view suffix : {"_tut", "_single"}) {
        if (const std::size_t at = key.rfind(suffix); at != std::string::npos) {
            key.erase(at, suffix.size());
        }
    }
    const auto it = portraits.find(key);
    return it != portraits.end() ? &it->second : nullptr;
}

std::string UnitCatalog::portrait_image(std::string_view prototype) const {
    std::string variant;
    const UnitEntry* u = for_prototype(prototype, &variant);
    if (!u) {
        return {};
    }
    if (u->vehicle || u->portraits.empty()) {
        return u->portrait;
    }
    for (const auto& [v, path] : u->portraits) {
        if (equal_ci(v, variant)) {
            return path;
        }
    }
    return u->portraits.front().second;
}

std::array<std::string, 3> UnitCatalog::seat_images(std::string_view prototype) const {
    std::string variant;
    const UnitEntry* u = for_prototype(prototype, &variant);
    if (!u) {
        return {};
    }
    if (u->seat_images.empty()) {
        return u->icon_images;
    }
    for (const auto& [v, images] : u->seat_images) {
        if (equal_ci(v, variant)) {
            return images;
        }
    }
    return u->seat_images.front().second;
}

const EquipmentEntry* UnitCatalog::find_equipment(std::string_view id) const {
    for (const auto& e : equipment) {
        if (equal_ci(e.id, id)) {
            return &e;
        }
    }
    return nullptr;
}

std::vector<const UnitEntry*> UnitCatalog::personnel_of(const UnitEntry& vehicle) const {
    std::vector<const UnitEntry*> out;
    auto add = [&](std::string_view id) {
        const UnitEntry* p = find(id);
        if (p && !p->vehicle && std::find(out.begin(), out.end(), p) == out.end()) {
            out.push_back(p);
        }
    };
    for (const auto& c : vehicle.crew) {
        add(c.unit);
    }
    for (const auto& id : vehicle.optional_crew) {
        add(id);
    }
    return out;
}

std::vector<std::string> UnitCatalog::default_crew(const UnitEntry& vehicle) const {
    std::vector<std::string> out;
    const std::size_t seats = vehicle.space > 0 ? static_cast<std::size_t>(vehicle.space) : 64;
    for (const auto& c : vehicle.crew) {
        const UnitEntry* p = find(c.unit);
        for (int n = 0; p && !p->vehicle && n < c.count && out.size() < seats; ++n) {
            out.push_back(p->id);
        }
    }
    return out;
}

bool UnitCatalog::crew_fits(const UnitEntry& vehicle, const std::vector<std::string>& crew) const {
    if (vehicle.space > 0 && crew.size() > static_cast<std::size_t>(vehicle.space)) {
        return false;
    }
    const std::vector<const UnitEntry*> types = personnel_of(vehicle);
    for (const std::string& id : crew) {
        if (std::none_of(types.begin(), types.end(), [&](const UnitEntry* t) { return equal_ci(t->id, id); })) {
            return false;
        }
    }
    return true;
}

std::int64_t UnitCatalog::deployment_cost(const UnitEntry& vehicle, const std::vector<std::string>& crew) const {
    std::int64_t cost = vehicle.price;
    for (const std::string& id : crew) {
        if (const UnitEntry* p = find(id)) {
            cost += p->price;
        }
    }
    return cost;
}

} // namespace oe::model

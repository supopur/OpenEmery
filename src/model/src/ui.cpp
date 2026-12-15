#include "oe/model/ui.hpp"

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
    if (const auto it = portraits.find(key); it != portraits.end()) {
        for (const auto& u : units) {
            if (equal_ci(u.id, it->second.unit)) {
                if (variant) {
                    *variant = it->second.variant;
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

} // namespace oe::model

#include "oe/model/property_tree.hpp"

#include <charconv>
#include <cmath>
#include <system_error>

namespace oe::model {
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

template <class T> std::optional<T> parse_number(std::string_view s) {
    s = trim(s);
    if (!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
    }
    T value{};
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value);
    if (ec != std::errc() || ptr != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return value;
}

} // namespace

const Property* PropertyNode::find(std::string_view key) const noexcept {
    for (const auto& p : properties) {
        if (p.key == key) {
            return &p;
        }
    }
    return nullptr;
}

const PropertyNode* PropertyNode::child(std::string_view child_name) const noexcept {
    for (const auto& c : children) {
        if (c.name == child_name) {
            return &c;
        }
    }
    return nullptr;
}

std::optional<std::int32_t> PropertyNode::get_int(std::string_view key) const {
    const Property* p = find(key);
    if (!p) {
        return std::nullopt;
    }
    if (const auto* i = std::get_if<std::int32_t>(&p->value)) {
        return *i;
    }
    if (const auto* f = std::get_if<float>(&p->value)) {
        if (std::isfinite(*f) && *f == std::trunc(*f) && *f >= -2147483648.0f && *f < 2147483648.0f) {
            return static_cast<std::int32_t>(*f);
        }
        return std::nullopt;
    }
    return parse_number<std::int32_t>(std::get<std::string>(p->value));
}

std::optional<float> PropertyNode::get_float(std::string_view key) const {
    const Property* p = find(key);
    if (!p) {
        return std::nullopt;
    }
    if (const auto* f = std::get_if<float>(&p->value)) {
        return *f;
    }
    if (const auto* i = std::get_if<std::int32_t>(&p->value)) {
        return static_cast<float>(*i);
    }
    return parse_number<float>(std::get<std::string>(p->value));
}

std::optional<std::string> PropertyNode::get_string(std::string_view key) const {
    const Property* p = find(key);
    if (!p) {
        return std::nullopt;
    }
    return to_string(p->value);
}

void PropertyNode::set(std::string key, PropertyValue value) {
    for (auto& p : properties) {
        if (p.key == key) {
            p.value = std::move(value);
            return;
        }
    }
    properties.push_back(Property{std::move(key), std::move(value)});
}

std::string to_string(const PropertyValue& value) {
    if (const auto* s = std::get_if<std::string>(&value)) {
        return *s;
    }
    char buf[64];
    std::to_chars_result r{};
    if (const auto* i = std::get_if<std::int32_t>(&value)) {
        r = std::to_chars(buf, buf + sizeof buf, *i);
    } else {
        r = std::to_chars(buf, buf + sizeof buf, std::get<float>(value));
    }
    return std::string(buf, r.ptr);
}

} // namespace oe::model

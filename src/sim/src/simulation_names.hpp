#pragma once

#include <algorithm>
#include <string>

namespace oe::sim::detail {

inline bool equal_ci(const std::string& a, const std::string& b) {
    auto l = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&](char x, char y) { return l(x) == l(y); });
}

// A script finds a placed object by its name; the editor writes "Unnamed" for none.
inline bool script_can_find(const std::string& name) {
    return !name.empty() && !equal_ci(name, "Unnamed");
}

inline void fold_ascii(std::string& text) {
    for (char& c : text) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
}

inline std::string lower_ascii(std::string s) {
    fold_ascii(s);
    return s;
}

} // namespace oe::sim::detail

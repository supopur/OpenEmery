#pragma once
// Mesh children are derived from the model at load time. The server, viewer and
// prototype editor must assign the same names, defaults and IDs in file order.
#include "oe/core/math.hpp"
#include "oe/model/property_tree.hpp"

#include <unordered_map>
#include <unordered_set>

namespace oe::model {

inline constexpr std::size_t kMaxMeshChildren = 4096;

struct MeshChild {
    std::string name;
    Vec3 origin{};
    std::int32_t id = 0; // zero for an ordinary attachment
    bool enabled = true;
};

class MeshChildNames {
  public:
    explicit MeshChildNames(const PropertyNode& prototype) {
        for (const auto& group : prototype.children) {
            for (const auto& c : group.children) {
                if (c.name == "Child") {
                    used_.insert(fold(c.get_string("Name").value_or("")));
                    if (const auto id = c.get_int("ID"); id && *id < 0)
                        reserved_.insert(*id);
                } else if (group.name == "MeshChildren" && c.name == "MeshChild") {
                    defaults_[fold(c.get_string("Name").value_or(""))] =
                        c.get_int("Instantiate").value_or(1) != 0;
                }
            }
        }
    }

    // Attachments have their own namespace. Repeating an attachment or node keeps every
    // occurrence addressable, including when a hand-authored child already owns the name.
    static std::string prefix(const PropertyNode& child, std::size_t ordinal) {
        auto name = child.get_string("Name").value_or("");
        if (name.empty())
            name = "c" + std::to_string(ordinal);
        return name + "/";
    }

    MeshChild add(std::string name, Vec3 origin, bool enabled = true) {
        auto key = fold(name);
        if (!used_.insert(key).second) {
            auto& suffix = next_[key];
            std::string unique;
            do {
                unique = name + "#" + std::to_string(++suffix + 1);
            } while (!used_.insert(fold(unique)).second);
            name = std::move(unique);
            key = fold(name);
        }
        if (const auto it = defaults_.find(key); it != defaults_.end())
            enabled = it->second;
        while (reserved_.contains(id_))
            --id_;
        return {std::move(name), origin, id_--, enabled};
    }

  private:
    static std::string fold(std::string s) {
        for (char& c : s) {
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        }
        return s;
    }

    std::int32_t id_ = -2; // -1 already means no attachment
    std::unordered_set<std::int32_t> reserved_;
    std::unordered_set<std::string> used_;
    std::unordered_map<std::string, std::size_t> next_;
    std::unordered_map<std::string, bool> defaults_;
};

} // namespace oe::model

#include "oe/editor/vehicle_edit.hpp"

#include <unordered_set>

namespace oe::editor {
using model::PropertyNode;

PropertyNode& VehicleEdit::append(PropertyNode& parent, std::string name) {
    if (!parent.child_groups.empty()) {
        parent.child_groups.push_back(1);
    }
    auto& node = parent.children.emplace_back();
    node.name = std::move(name);
    return node;
}

void VehicleEdit::erase(PropertyNode& parent, std::size_t index) {
    if (index >= parent.children.size()) {
        return;
    }
    parent.children.erase(parent.children.begin() + static_cast<std::ptrdiff_t>(index));
    auto& sizes = parent.child_groups;
    for (auto it = sizes.begin(); it != sizes.end(); ++it) {
        if (index < *it) {
            if (--*it == 0) {
                sizes.erase(it);
            }
            break;
        }
        index -= *it;
    }
}

PropertyNode* VehicleEdit::root() {
    for (auto& node : tree_.root.children) {
        if (node.name == "Prototype") {
            return &node;
        }
    }
    return nullptr;
}

PropertyNode* VehicleEdit::list(std::string_view group, bool create) {
    if (auto* prototype = root()) {
        for (auto& node : prototype->children) {
            if (node.name == group) {
                return &node;
            }
        }
        if (create) {
            return &append(*prototype, std::string(group));
        }
    }
    return nullptr;
}

PropertyNode* VehicleEdit::part(std::string_view group, std::size_t index) {
    auto* nodes = list(group);
    if (!nodes || index >= nodes->children.size() || nodes->children[index].name != "Child") {
        return nullptr;
    }
    return &nodes->children[index];
}

std::optional<std::size_t> VehicleEdit::add(std::string_view group, std::string file,
                                            const PropertyNode* copy) {
    const int type = group == "Children" ? 0 : group == "Wheels" ? 2 : group == "Doors" ? 3 :
                     group == "Superstructures" ? 4 : -1;
    if (!root() || type < 0 || (!copy && file.empty())) {
        return {};
    }
    std::unordered_set<int> used;
    for (const auto& nodes : root()->children) {
        for (const auto& node : nodes.children) {
            used.insert(node.get_int("ID").value_or(-1));
        }
    }
    int id = 1;
    while (used.contains(id)) {
        ++id;
    }
    PropertyNode child;
    if (copy) {
        child = *copy;
    } else {
        child.name = "Child";
        child.set("Filename", std::move(file));
        child.set("Name", std::string{});
        child.set("Type", type);
        child.set("Instantiate", 1);
        child.set("BurnStatus", 0);
        for (const auto* key : {"PosX", "PosY", "PosZ"}) {
            child.set(key, 0.0f);
        }
        child.set("Rotation", std::string("1 0 0 0 1 0 0 0 1"));
        if (type == 3) {
            auto& door = append(child, "Door");
            door.set("ActionType", 2);
            door.set("Entrance", 0);
        } else if (type == 2) {
            append(child, "VehicleWheel").set("Steering", 0);
        } else if (type == 4) {
            append(child, "VehicleSuperstructure");
        }
    }
    child.set("ID", id);
    auto& nodes = *list(group, true);
    append(nodes, "Child") = std::move(child);
    return nodes.children.size() - 1;
}

bool VehicleEdit::remove(std::string_view group, std::size_t index) {
    if (!part(group, index)) {
        return false;
    }
    erase(*list(group), index);
    return true;
}

bool VehicleEdit::commit(const PrototypeDocument& doc, CommandStack& history, std::string label,
                         std::uint64_t gesture) {
    const auto& original = doc.definition().tree;
    if (tree_ == original) {
        return false;
    }
    std::vector<LightChange> changes;
    changes.push_back({TreeItem{original}, TreeItem{std::move(tree_)}, 0});
    history.push(light_command(std::move(changes), std::move(label), gesture));
    return true;
}

} // namespace oe::editor

#include "oe/editor/vehicle_edit.hpp"

#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace oe::editor {
using model::PropertyNode;

PrototypeKind prototype_kind(const PropertyNode& root, std::string_view path) {
    const auto folder = "/" + vfs::fold_case(vfs::normalize(std::string(path.substr(path.find(':') + 1))));
    if (root.get_int("isparticle").value_or(0)) {
        return PrototypeKind::Particle;
    }
    if (root.find("Role") || root.child("Resistance") || folder.find("/persons/") != std::string::npos) {
        return PrototypeKind::Person;
    }
    if (root.child("Walls") || root.child("Ceiling") || folder.find("/openhouses/") != std::string::npos) {
        return PrototypeKind::OpenHouse;
    }
    if (folder.find("/houses/") != std::string::npos) {
        return PrototypeKind::House;
    }
    if (root.find("NumPassengers") || root.child("Wheels") || root.child("Superstructures") ||
        folder.find("/vehicles/") != std::string::npos) {
        return PrototypeKind::Vehicle;
    }
    return PrototypeKind::Object;
}

const char* prototype_label(PrototypeKind kind) {
    switch (kind) {
    case PrototypeKind::Vehicle:
        return "Vehicle";
    case PrototypeKind::Person:
        return "Person";
    case PrototypeKind::House:
        return "House";
    case PrototypeKind::OpenHouse:
        return "Open house";
    case PrototypeKind::Particle:
        return "Particle";
    case PrototypeKind::Object:
        return "Object";
    }
    return "Prototype";
}

void VehicleEdit::resistance(int reason, float value) {
    if (!root() || reason < 0 || reason >= 8) {
        return;
    }
    auto& entries = *list("Resistance", true);
    for (auto& entry : entries.children) {
        if (entry.name == "Type" && entry.get_int("index") == reason) {
            entry.set("value", std::max(0.0f, value));
            return;
        }
    }
    auto& entry = append(entries, "Type");
    entry.set("index", reason);
    entry.set("value", std::max(0.0f, value));
}

PropertyNode& VehicleEdit::add_body() {
    auto& physics = *list("PhysicsObject", true);
    if (!physics.find("version")) {
        physics.set("version", std::string("0.1"));
    }
    if (!physics.find("Enabled")) {
        physics.set("Enabled", 1);
    }
    auto& body = append(physics, "RigidBody");
    body.set("collMode", 4);
    body.set("rollfrict", 0.25f);
    for (int i = 0; i < 9; ++i) {
        body.set("R" + std::to_string(i), i % 4 == 0 ? 1.0f : 0.0f);
    }
    add_shape(body);
    return body;
}

PropertyNode& VehicleEdit::add_shape(PropertyNode& body) {
    auto& shape = append(body, "Geom");
    shape.set("class", 1);
    shape.set("mass", 10.0f);
    shape.set("density", 1.0f);
    shape.set("friction", 30.0f);
    shape.set("bounce", 0.2f);
    shape.set("bounceVel", 0.1f);
    for (const auto* key : {"width", "height", "length"}) {
        shape.set(key, model::kUnitsPerMetre);
    }
    shape.set("radius", 0.5f * model::kUnitsPerMetre);
    return shape;
}

bool VehicleEdit::remove_physics(int body, int shape) {
    auto* physics = list("PhysicsObject");
    if (!physics || body < 0 || shape < -1) {
        return false;
    }
    const auto index_of = [](const PropertyNode& parent, std::string_view name, int index) {
        std::size_t i = 0;
        for (const auto& child : parent.children) {
            if (child.name == name && index-- == 0) {
                break;
            }
            ++i;
        }
        return i;
    };
    const auto b = index_of(*physics, "RigidBody", body);
    if (b == physics->children.size()) {
        return false;
    }
    auto& part = physics->children[b];
    if (shape >= 0) {
        const auto g = index_of(part, "Geom", shape);
        if (g == part.children.size()) {
            return false;
        }
        erase(part, g);
    } else {
        for (const auto& child : physics->children) {
            if (child.name == "Joint" || child.child("Joint")) {
                return false;
            }
        }
        erase(*physics, b);
        const int ref = physics->get_int("refBody").value_or(0);
        if (ref >= body && ref > 0) {
            physics->set("refBody", ref == body ? 0 : ref - 1);
        }
    }
    if (auto* routes = list("RouterCollisions")) {
        for (auto i = routes->children.size(); i-- > 0;) {
            auto& route = routes->children[i];
            if (route.name != "Collision" || (shape >= 0 && route.get_int("body") != body)) {
                continue;
            }
            const auto* key = shape < 0 ? "body" : "geom";
            const int removed = shape < 0 ? body : shape;
            const int index = route.get_int(key).value_or(-1);
            if (index == removed) {
                erase(*routes, i);
            } else if (index > removed) {
                route.set(key, index - 1);
            }
        }
    }
    return true;
}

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

namespace {
// Fire sources and attachments share the same local ID space, across groups.
int unused_child_id(const PropertyNode& root) {
    std::unordered_set<int> used;
    for (const auto& nodes : root.children) {
        used.insert(nodes.get_int("ID").value_or(-1));
        for (const auto& node : nodes.children) {
            used.insert(node.get_int("ID").value_or(-1));
        }
    }
    int id = 1;
    while (used.contains(id)) {
        ++id;
    }
    return id;
}
} // namespace

bool FirePlacement::apply(const PrototypeDocument& doc, CommandStack& history, Vec3 position) const {
    if (revision != doc.revision() || !std::isfinite(position.x) || !std::isfinite(position.y) ||
        !std::isfinite(position.z)) {
        return false;
    }
    VehicleEdit edit(doc);
    PropertyNode* fire = nullptr;
    const char* label = "Place fire source";
    if (mode == Mode::Add) {
        if (!edit.add_fire_source()) return false;
        fire = &edit.list("Children")->children.back();
    } else {
        auto* parent = under_root ? edit.root() : edit.list("Children");
        if (!parent || index >= parent->children.size() || parent->children[index].name != "FireChild") {
            return false;
        }
        fire = &parent->children[index];
        label = "Move fire source";
        if (mode == Mode::Duplicate) {
            // Copy before appending, which can reallocate the parent's children.
            PropertyNode copy = *fire;
            copy.set("ID", unused_child_id(*edit.root()));
            fire = &VehicleEdit::append(*parent, "FireChild");
            *fire = std::move(copy);
            label = "Duplicate fire source";
        }
    }
    fire->set("PosX", position.x);
    fire->set("PosY", position.y);
    fire->set("PosZ", position.z);
    return edit.commit(doc, history, label);
}

bool VehicleEdit::add_fire_source() {
    if (!root()) {
        return false;
    }
    const int id = unused_child_id(*root());
    auto& fire = append(*list("Children", true), "FireChild");
    fire.set("ID", id);
    fire.set("Name", std::string("FireObject"));
    fire.set("InnerRadius", model::kUnitsPerMetre);
    fire.set("OuterRadius", model::kUnitsPerMetre * 2);
    return true;
}

std::optional<std::size_t> VehicleEdit::add(std::string_view group, std::string file,
                                            const PropertyNode* copy) {
    const int type = (group == "Children" || group == "Walls" || group == "Ceiling") ? 0
                     : group == "Wheels"                                             ? 2
                     : group == "Doors"                                              ? 3
                     : group == "Superstructures"                                    ? 4
                                                                                     : -1;
    if (!root() || type < 0 || (!copy && file.empty())) {
        return {};
    }
    const int id = unused_child_id(*root());
    PropertyNode child;
    if (copy) {
        child = *copy;
    } else {
        child.name = "Child";
        child.set("Filename", std::move(file));
        child.set("Name", std::string{});
        child.set("Type", type);
        child.set("Instantiate", 1);
        child.set("BurnStatus", 7); // intact, half and fully burnt
        for (const auto* key : {"PosX", "PosY", "PosZ"}) {
            child.set(key, 0.0f);
        }
        child.set("Rotation", std::string("1 0 0 0 1 0 0 0 1"));
        if (type == 3) {
            auto& door = append(child, "Door");
            door.set("ActionType", 2);
            door.set("Entrance", 0);
            door.set("Type", 0);
            door.set("AxisX", 0.0f);
            door.set("AxisY", 0.0f);
            door.set("AxisZ", 1.0f);
            door.set("OpenAngle", 90.0f);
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

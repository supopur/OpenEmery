#pragma once
// PropertyTree: a lossless tree of named nodes with typed properties.
//
// This is the generic data model behind prototypes and other definition files.
// Codecs read and write it; typed views (such as a future `Prototype`) read from it.
// All strings are UTF-8.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace oe::model {

// A property value. Text sources (XML) produce strings; the typed accessors
// convert strings on demand, so callers do not care where a value came from.
using PropertyValue = std::variant<std::int32_t, float, std::string>;

struct Property {
    std::string key;
    PropertyValue value;

    bool operator==(const Property&) const = default;
};

struct PropertyNode {
    std::string name;
    std::vector<Property> properties; // in file order; keys may repeat
    std::vector<PropertyNode> children;

    // How children were grouped in the source file, as group sizes summing to
    // children.size(). Empty means "one group per child", the common case. Kept
    // only so that writers can reproduce a file byte for byte.
    std::vector<std::uint32_t> child_groups;

    bool operator==(const PropertyNode&) const = default;

    // First property with this key (exact match), or nullptr.
    const Property* find(std::string_view key) const noexcept;
    // First child with this name (exact match), or nullptr.
    const PropertyNode* child(std::string_view name) const noexcept;

    // Typed access. Strings are parsed (C locale); returns nullopt if the key is
    // missing or the value cannot be converted.
    std::optional<std::int32_t> get_int(std::string_view key) const;
    std::optional<float> get_float(std::string_view key) const;
    std::optional<std::string> get_string(std::string_view key) const;

    void set(std::string key, PropertyValue value);
};

struct PropertyDocument {
    // Path the document names for itself, if the format stores one (e.g. "mod:Prototypes/x.e4p").
    std::string path;
    // Unnamed root without properties; its children are the top-level nodes.
    PropertyNode root;

    bool operator==(const PropertyDocument&) const = default;
};

// Text form of a value: integers in decimal, floats with the shortest
// representation that reads back to the same float.
std::string to_string(const PropertyValue& value);

} // namespace oe::model

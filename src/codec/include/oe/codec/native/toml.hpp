#pragma once
// TOML as OpenEmery reads and writes it (docs/editor-plan.md 3.3): an ordered tree of values,
// parsed with toml++ and written by our own canonical writer, so that the same data always gives
// the same bytes and a diff shows only what changed. Comments are not kept.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace oe::codec::native {

struct Value;
using Array = std::vector<Value>;

// Keys in the order they are written: the schema's order when we build it, the file's when read.
struct Table {
    std::vector<std::pair<std::string, Value>> entries;

    const Value* find(std::string_view key) const;
    // Replaces the value of `key`, or appends it.
    void set(std::string key, Value value);
    // Typed reads; the fallback if the key is missing or of another type.
    std::string get_string(std::string_view key, std::string_view fallback = {}) const;
    std::int64_t get_int(std::string_view key, std::int64_t fallback = 0) const;

    bool operator==(const Table&) const;
};

struct Value {
    std::variant<bool, std::int64_t, double, std::string, Array, Table> data;

    Value() : data(std::int64_t{0}) {}
    Value(bool v) : data(v) {}
    Value(int v) : data(std::int64_t{v}) {}
    Value(std::int64_t v) : data(v) {}
    Value(double v) : data(v) {}
    Value(const char* v) : data(std::string(v)) {}
    Value(std::string v) : data(std::move(v)) {}
    Value(Array v) : data(std::move(v)) {}
    Value(Table v) : data(std::move(v)) {}

    bool operator==(const Value&) const = default;
};

inline bool Table::operator==(const Table& other) const {
    return entries == other.entries;
}

// Fails on bad TOML (with the line) and on dates and times, which no file of ours uses.
Result<Table> parse_toml(std::string_view text);

// Canonical form: values first, then tables as [a.b] and lists of tables as [[a.b]]; '\n' line
// ends; floats as the shortest text that reads back the same.
std::string write_toml(const Table& root);
// The same, with a list of lists on one line per inner list (the points of a line, a mesh), so
// that a diff shows which of them changed.
std::string write_toml_rows(const Table& root);

// The same tree as compact binary data, for baked files: reading it takes a small part of the time
// that parsing the text does. Exact: the tree read back equals the one written.
Bytes write_table_binary(const Table& root);
bool is_table_binary(ByteView data) noexcept;
Result<Table> read_table_binary(ByteView data);
// A file that may be either: the binary form, or TOML text.
Result<Table> read_table(ByteView data);

} // namespace oe::codec::native

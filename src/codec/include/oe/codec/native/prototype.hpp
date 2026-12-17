#pragma once
// Native prototypes: `<name>.oeproto.toml` (docs/formats/native-prototype.md), kind "prototype".
//
// A file is a TOML table. Its *resolved* form is complete (what the engine reads). A file with
// `extends` holds only what differs from its base; `resolve_prototype` makes the complete form and
// `diff_prototype` the other way. Both work on tables, so lamps, lights and the property tree share
// one set of rules (docs/editor-plan.md 3.3): scalars replace, tables merge key by key, lists of
// tables with an `id` (or `name`) merge by it, `remove` takes inherited items out.

#include "oe/codec/native/toml.hpp"
#include "oe/core/result.hpp"
#include "oe/model/prototype.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::int64_t kPrototypeSchema = 1;
inline constexpr const char* kPrototypeExtension = ".oeproto.toml";

// The complete table of a prototype, in the order it is written.
Table prototype_table(const model::PrototypeDefinition& prototype);

// A prototype from a complete table (no override markers). Bad values are left out or clamped, with
// a line in `warnings`; fails only on a wrong kind or a newer schema.
Result<model::PrototypeDefinition> prototype_from_table(const Table& table,
                                                        std::vector<std::string>* warnings = nullptr);

// Parses the text, checks kind and schema; the table is as written (an override if it extends).
Result<Table> parse_prototype(std::string_view text);
// The `extends` of a table, or "".
std::string prototype_extends(const Table& table);

// The canonical text of a table (complete or override).
std::string write_prototype_table(const Table& table);
// The canonical text of a complete prototype.
std::string write_prototype(const model::PrototypeDefinition& prototype);
// A file without `extends`; with one the base is needed (`resolve_prototype`).
Result<model::PrototypeDefinition> read_prototype(std::string_view text,
                                                  std::vector<std::string>* warnings = nullptr);

// The complete table of a variant: `base` (complete) with `own` (an override) applied. Fails on a
// malformed override.
Result<Table> resolve_prototype(const Table& base, const Table& own);
// The override that gives `resolved` over `base` (both complete). `extends` and `origin` are
// taken from `resolved`. resolve_prototype(base, diff_prototype(base, x)) == x.
Table diff_prototype(const Table& base, const Table& resolved);

// Where a resolved value comes from, for the inspector's source labels: for every property of the
// tree (path "Prototype/Doors/Child#2/PosX") whether `resolved` differs from `base`.
std::vector<std::string> own_property_paths(const Table& base, const Table& resolved);

// The keys the variant rules give the children of `parent` ("Child#2", "Doors@0"): what a path of
// own_property_paths is made of. `top`: the children of the tree's root, told apart by place.
std::vector<std::string> child_keys(const model::PropertyNode& parent, bool top);
// The value of the property at `path` ("Prototype@0/Doors@0/Child#1/PosX") in a complete table.
std::optional<model::PropertyValue> property_at(const Table& table, std::string_view path);

// "a/b.e4p" or "a/b.oeproto.toml" -> "a/b.oeproto.toml".
std::string native_prototype_path(std::string_view prototype_path);

} // namespace oe::codec::native

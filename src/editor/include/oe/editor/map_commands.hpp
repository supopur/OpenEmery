#pragma once
// The editor commands of a map (MapDocument). Each holds the old and new values of what it
// changes, and can be written to bytes (undo steps moved to disk, and the journal once maps have
// files).
//
// `gesture`: commands of one gesture (a drag, a run of a slider) about the same objects become one
// undo step; 0 is never merged.

#include "oe/editor/map_document.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::editor {

// Adds objects (place, paste, duplicate) and selects them.
std::unique_ptr<Command> add_objects(std::vector<ObjectState> objects, std::string label);
// Removes objects and deselects them.
std::unique_ptr<Command> remove_objects(std::vector<ElementId> ids, std::string label);

struct PlacementChange {
    ElementId id;
    Placement before, after;
};
std::unique_ptr<Command> set_placements(std::vector<PlacementChange> changes, std::string label,
                                        std::uint64_t gesture = 0);

// Hidden and locked.
struct FlagChange {
    ElementId id;
    bool hidden_before = false, locked_before = false, hidden = false, locked = false;
};
std::unique_ptr<Command> set_flags(std::vector<FlagChange> changes, std::string label);

struct GroupChange {
    ElementId id;
    std::uint64_t before = 0, after = 0;
};
std::unique_ptr<Command> set_groups(std::vector<GroupChange> changes, std::string label);

// Per-instance values (name, commands, path and so on): the whole record, before and after.
struct ObjectChange {
    ElementId id;
    model::MapObject before, after;
};
std::unique_ptr<Command> set_objects(std::vector<ObjectChange> changes, std::string label,
                                     std::uint64_t gesture = 0);

// Adds entities (areas, lines, points) and selects them. Removing them is remove_objects().
std::unique_ptr<Command> add_entities(std::vector<EntityState> entities, std::string label);
// Whole records of entities, before and after (fields, points, name).
struct EntityChange {
    ElementId id;
    model::MapEntity before, after;
};
std::unique_ptr<Command> set_entities(std::vector<EntityChange> changes, std::string label,
                                      std::uint64_t gesture = 0);

// The header's lists (entry points, exits, cameras), before and after.
struct HeaderChange {
    ElementId id; // always the same: the header is one thing
    HeaderState before, after;
};
std::unique_ptr<Command> set_header(HeaderState before, HeaderState after, std::string label,
                                    std::uint64_t gesture = 0);

// The map's properties (weather, boundaries, scoring, conditions), before and after.
struct RoadsChange {
    ElementId id; // always 1: a map has one network
    model::RoadNetwork before, after;
};
std::unique_ptr<Command> set_roads(model::RoadNetwork before, model::RoadNetwork after, std::string label,
                                   std::uint64_t gesture = 0);
struct SettingsChange {
    ElementId id; // always the same
    MapSettings before, after;
};
std::unique_ptr<Command> set_settings(MapSettings before, MapSettings after, std::string label,
                                      std::uint64_t gesture = 0);

// The map picture (a PNG, or empty for none), before and after.
std::unique_ptr<Command> set_picture(Bytes before, Bytes after, std::string label);

// A list of material slots beside a model (`<model>.materials.toml`, a file of the mod): its text before
// and after; none: there is no file. `model` is the model's path as the loader knows it.
std::unique_ptr<Command> set_material_slots(std::filesystem::path file, std::string model,
                                            std::optional<std::string> before, std::optional<std::string> after,
                                            std::string label);
// Writes the text, or removes the file.
Result<void> write_slot_file(const std::filesystem::path& file, const std::optional<std::string>& text);

// The loaders of the commands above.
const CommandRegistry& map_commands();

// The binary form of an object, for commands and the clipboard. read_object_state() gives none for
// bytes that are not a whole, sane record.
void write_object_state(ByteWriter& out, const ObjectState& state);
std::optional<ObjectState> read_object_state(ByteReader& in);
void write_entity_state(ByteWriter& out, const EntityState& state);
std::optional<EntityState> read_entity_state(ByteReader& in);

} // namespace oe::editor

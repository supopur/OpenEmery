#pragma once
// The map's properties dialog without the interface (editor manual, "Map properties" and "Mission
// conditions"; docs/editor-plan.md phase 4): the counters a mission condition can compare, the
// comparisons, boundaries made from the terrain, and what is wrong with a set of properties.

#include "oe/editor/map_document.hpp"

#include <string>
#include <vector>

namespace oe::editor {

// A number the mission counts and a condition compares. The names are ours (docs/formats/native-map.md,
// "Conditions"): the manual lists what is counted, not what the original calls it.
struct ConditionCounter {
    const char* id;
    const char* label;
    const char* group; // what the editor sorts them under
};
const std::vector<ConditionCounter>& condition_counters();
const ConditionCounter* find_counter(const std::string& id);

// "==", "!=", "<", "<=", ">", ">=".
const std::vector<const char*>& comparisons();
bool compare(const std::string& comparison, float counted, float value);

// The outer boundary: the terrain's edge, as a rectangle at height 0, counter-clockwise from the
// minimum corner.
model::MapPolygon terrain_boundary(const model::Heightfield& terrain);
// A polygon pulled in by `distance` along every side (mitred corners; a polygon that does not
// survive it, or one of fewer than three points, gives none). The orientation does not matter.
std::optional<model::MapPolygon> inset_polygon(const model::MapPolygon& polygon, float distance);

// What is wrong with the properties, one text per problem: an unknown counter or comparison, a
// boundary of fewer than three points, an inner boundary not inside the outer one, a negative budget.
std::vector<std::string> settings_problems(const MapSettings& settings);

// Seconds after midnight as "HH:MM", and back (false for text that is no time of day).
std::string time_text(double seconds);
bool parse_time(const std::string& text, double& seconds);

} // namespace oe::editor

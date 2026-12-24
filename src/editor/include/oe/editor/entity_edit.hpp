#pragma once
// Editing the map's other elements (docs/editor-plan.md, phase 4): triggers, virtual objects,
// liquids, ambient sound areas, detail polygons, decals, paths, streets, points and so on.
//
// Three parts, none of them knowing about windows or the GPU:
//  - what each kind of element is (EntityKindInfo) and how a new one starts (new_entity);
//  - the fields the inspector shows for a kind (entity_fields), driven by one table so that every kind
//    is edited the same way and the tests can walk the table;
//  - finish_entity(), which brings what the game reads (boxes, meshes, the bytes of a burning object)
//    into line with what the user edited, and the operations on a polygon's or line's points
//    (insert_point, remove_points, move_points, snap_to_terrain, ...).
//
// A new element is written the way the game reads it: the same typed fields and the same extra
// values (docs/formats/e4m.md) as an imported legacy one, so the simulation and the viewer need no
// special case for what was made in the editor.

#include "oe/core/math.hpp"
#include "oe/model/map.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

enum class MapLayer : std::uint8_t; // map_document.hpp

// How the user draws a kind of element.
enum class EntityShape : std::uint8_t {
    Polygon, // a closed outline: click corners, Enter or a click on the first one closes it
    Line,    // an open line: click points, Enter ends it
    Point,   // one click
};

struct EntityKindInfo {
    model::MapEntityKind kind;
    const char* name;       // "Trigger"
    const char* plural;     // "Triggers"
    EntityShape shape;
    const char* key;        // the original editor's key for the mode ("F3"), "" if it has none
    const char* tip;        // what it is, one sentence for a tooltip
    std::size_t min_points; // corners or points a finished one needs
    std::size_t max_points = 0; // finished when it has this many; 0: no limit
};

std::span<const EntityKindInfo> entity_kinds();
const EntityKindInfo* entity_info(model::MapEntityKind kind);
// The kind of the elements of an outliner layer, if they are entities of the map.
const EntityKindInfo* entity_info(MapLayer layer);

// Where an entity's points are: the polygon's corners, or the line's points (a point's place is
// points[0]). For a kind with an area that has none yet, the area is made.
std::vector<Vec3>& entity_points(model::MapEntity& e);
// The same, read only; empty for what has none.
const std::vector<Vec3>& entity_points(const model::MapEntity& e);
// Whether the kind is stored as a polygon (`area`).
bool has_area(model::MapEntityKind kind);
// Where a kind with one place keeps it: a waiting point's centre, else points[0].
Vec3 entity_place(const model::MapEntity& e);
void set_entity_place(model::MapEntity& e, Vec3 at);
// Moves everything of it by `by`: its points, and a waiting point's centre.
void translate_entity(model::MapEntity& e, Vec3 by);

// A new element of `kind` through `points`, with the defaults of its kind (docs/editor.md "Map
// areas"). `map_id` is the number the game's records and scripts use for it. Points are put on the
// terrain by the caller (snap_to_terrain) if they should be.
model::MapEntity new_entity(model::MapEntityKind kind, std::vector<Vec3> points, std::uint32_t map_id,
                            const model::Heightfield& terrain);

// Brings what is derived into line with the edited fields: the box, a street's widths, a detail
// polygon's triangles, a decal's quad and placement, a burning object's record. Idempotent: calling
// it twice changes nothing more. Called by every edit.
// `before` is the record as it was, if there is one: a detail polygon's triangles are made again only
// when its outline changed from it (or it has none), so that renaming a polygon of the original
// does not replace its triangles.
void finish_entity(model::MapEntity& e, const model::Heightfield& terrain, const model::MapEntity* before = nullptr);

// What is wrong with an element that a save or the game would trip over; "" if nothing. A short
// sentence for the inspector and the log.
std::string entity_problem(const model::MapEntity& e);

// --- Fields -----------------------------------------------------------------------------------

enum class FieldType : std::uint8_t {
    Text,   // a string
    Number, // a float, between min and max
    Count,  // a whole number, between min and max
    Flag,   // yes or no
    Choice, // one of `choices`; the value is its index
};

struct EntityField {
    const char* id;    // stable, for scripts and tests: "height"
    const char* label; // one to three words
    const char* tip;   // what it means, with what is only likely or only ours said so
    FieldType type = FieldType::Text;
    double min = 0, max = 0; // Number and Count
    std::vector<std::string> choices;
    // The text of a Text field.
    std::function<std::string(const model::MapEntity&)> text;
    std::function<void(model::MapEntity&, const std::string&)> set_text;
    // The value of Number, Count, Flag and Choice.
    std::function<double(const model::MapEntity&)> number;
    std::function<void(model::MapEntity&, double)> set_number;
};

// The fields of one kind, in the order they are shown. The same list every call.
const std::vector<EntityField>& entity_fields(model::MapEntityKind kind);
const EntityField* find_field(model::MapEntityKind kind, std::string_view id);
// Sets a field from text typed or chosen: numbers are parsed and clamped to the field's range.
// False if the text is not a number for a numeric field.
bool set_field(model::MapEntity& e, const EntityField& field, const std::string& value);

// --- Points -----------------------------------------------------------------------------------

// The terrain's height at each point, plus `above`. A point off the terrain keeps its height.
void snap_to_terrain(std::vector<Vec3>& points, const model::Heightfield& terrain, float above = 0);
// The ground's height under a point, or `fallback` if the point is off the terrain.
float ground_z(const model::Heightfield& terrain, float x, float y, float fallback);

// Inserts a point at `index` (0..size). False if out of range.
bool insert_point(model::MapEntity& e, std::size_t index, Vec3 at);
// The edge nearest to a point, in the plane.
struct EdgeHit {
    std::size_t after = 0; // the new point's index is after + 1
    Vec3 point;            // the nearest place on the edge
    float distance = 0;
};
// `closed`: the edge from the last point to the first counts. None for fewer than two points.
std::optional<EdgeHit> nearest_edge(const std::vector<Vec3>& points, bool closed, Vec3 at);
// Removes the points at these indexes (any order, repeats ignored) while the element keeps at least
// its kind's minimum; returns how many it removed. Street widths follow.
std::size_t remove_points(model::MapEntity& e, std::vector<std::size_t> indexes);
// Moves the points at these indexes by `by`.
void move_points(model::MapEntity& e, std::span<const std::size_t> indexes, Vec3 by);
// Turns the order of the points round.
void reverse_points(model::MapEntity& e);
// Whether a polygon crosses itself (an edge cuts another that is not next to it): the game's areas
// work, but a crossed outline fills in a way nobody meant.
bool self_intersects(const std::vector<Vec3>& corners);
// Whether the point is inside the outline, on the ground plane.
bool inside_polygon(const std::vector<Vec3>& corners, float x, float y);
// The box round the points.
Aabb box_of(const std::vector<Vec3>& points);
// A detail polygon's triangles: the outline cut up (ear clipping), with extra vertices on a grid of
// `cell` units so that the surface follows the terrain; empty for fewer than three corners.
// Texture coordinates are x and y over 2048 times `repeat` (1 gives the original's; its own scale
// is kept apart, in the polygon's extra values). Vertices on the outline have alpha 0 and the rest
// 255, so that the texture fades out at the edge as the original's do (**likely**).
// One material, without a texture: the caller names it.
model::Mesh polygon_surface(const std::vector<Vec3>& corners, const model::Heightfield& terrain, float cell,
                            float repeat);

} // namespace oe::editor

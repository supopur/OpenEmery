#pragma once
// A map open in the editor: what is placed on it, as elements with ids that the outliner, the
// viewport and the inspector share.
//
// A legacy map is imported into memory; it is saved as a native map (a folder of text files,
// oe/codec/native/map.hpp). Placed objects and the map's other entities (areas, points, lines) can
// be edited, through the commands of map_commands.hpp only; entry points and regions are read only
// until their step of phase 4.
//
// An element keeps its place in elements() (its slot) for as long as the document lives: what is
// removed is only marked, so that undo brings back the very same element.

#include "oe/codec/native/map.hpp"
#include "oe/editor/document.hpp"
#include "oe/model/map.hpp"
#include "oe/model/script_view.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::editor {

// What kind of thing an element is: the outliner's groups and the viewport's layers.
enum class MapLayer : std::uint8_t {
    // Placed instances of prototypes (model::MapObject).
    Objects,
    Houses,
    OpenHouses,
    Vehicles,
    Persons,
    // Everything else (model::MapEntity).
    Streets,
    Paths,
    Triggers,
    VirtualObjects,
    SpawnPoints,
    WaitingPoints,
    StoppingPoints,
    FireObjects,
    Sounds,
    Liquids,
    Volumes,
    DetailPolygons,
    Decals,
    // Parts of the map's header.
    EntryPoints,
    Regions,
    Cameras,
    Count
};
inline constexpr std::size_t kMapLayers = static_cast<std::size_t>(MapLayer::Count);

const char* layer_name(MapLayer layer); // "Vehicles"
// Whether its elements are placed prototypes (model::Map::objects).
inline bool is_object_layer(MapLayer layer) {
    return layer <= MapLayer::Persons;
}

// Where a placed object is: what gizmos, snapping, alignment and the numeric fields change.
struct Placement {
    Vec3 position;
    Mat3 rotation;       // as the map stores it, row by row
    Vec3 scale{1, 1, 1}; // along the object's own axes
    Aabb bounds;         // around it in the world

    bool operator==(const Placement&) const = default;
};

// Everything of one placed object: what is added, copied and pasted.
struct ObjectState {
    ElementId id;
    model::MapObject object; // position, rotation and bounds included
    Vec3 scale{1, 1, 1};
    std::uint64_t group = 0; // 0: in none
    bool hidden = false, locked = false;

    bool operator==(const ObjectState&) const = default;
};

// The ids of the header's elements (entry points, cameras, regions) are far above any other and
// follow from the element's place in its list.
inline constexpr std::uint64_t kHeaderIds = std::uint64_t{1} << 62;
inline ElementId header_element(MapLayer layer, std::size_t index) {
    return ElementId{kHeaderIds + (static_cast<std::uint64_t>(layer) << 24) + index + 1};
}

// The parts of a map's header that are edited: where units enter and leave and the saved cameras.
// A header's elements have no ids of their own in the files: theirs follow from their place in
// these lists, so taking one out renumbers those after it.
struct HeaderState {
    std::vector<model::MapEntryPoint> entry_points; // with a distance an entry, without an exit
    std::vector<model::MapCameraView> cameras;      // named, for scripted cut-scenes
    std::optional<model::MapCameraView> start;      // where the camera starts; the name is empty
    bool operator==(const HeaderState&) const = default;
};

// The map's properties dialog (editor manual, "Map properties"): the light texture and time, the
// weather, the boundaries, the scoring table and the mission conditions. One value, one history
// step per change.
struct MapSettings {
    std::string time_gradient;
    std::optional<double> start_time; // seconds after midnight
    model::MapEnvironment environment;
    std::vector<model::MapPolygon> boundaries; // outer, then inner
    model::MapScoring scoring;
    std::vector<model::MapCondition> conditions;
    bool operator==(const MapSettings&) const = default;
};

// Everything of one entity (a trigger, a street, a decal...): what is added, copied and pasted.
struct EntityState {
    ElementId id;
    model::MapEntity entity;
    bool operator==(const EntityState&) const = default;
};

struct MapElement {
    ElementId id;
    MapLayer layer = MapLayer::Objects;
    std::uint32_t index = 0; // into the map's objects, entities, entry points or regions
    std::uint32_t legacy_id = 0;
    std::string label;  // for lists: the name, or the prototype's name and the legacy id
    std::string source; // the prototype, or what an entity refers to
    Vec3 position;      // where it is (the middle of an area or line)
    std::optional<Aabb> bounds;
    // Of placed objects only.
    Vec3 scale{1, 1, 1};
    std::uint64_t group = 0; // 0: in none
    bool hidden = false, locked = false;
    bool removed = false;
};

struct MapProperty {
    std::string name, value;
};

class MapDocument final : public Document {
  public:
    std::string_view kind() const override { return "map"; }
    // The native map's files in one block (oe/editor/map_files.hpp); empty if it cannot be saved,
    // and write_problem() says why.
    Bytes write() const override;
    std::function<Bytes()> snapshot() const override;
    // Such a block, or a legacy map (the whole file, out of its container).
    Result<void> read(ByteView data) override;
    const CommandRegistry& commands() const override;

    // As read(), from a map already decoded. The ids are 1, 2, 3 and on, the same each time.
    void set_map(model::Map map);
    void set_native(codec::native::NativeMap native);
    // What a save writes: the map without what has been removed, its lists in the order of the ids.
    codec::native::NativeMap native() const;
    const model::Map& map() const { return map_; }
    // The floor tiles, for a map that carries its own (an imported one, once set).
    const std::optional<model::TerrainTexture>& floor() const { return floor_; }
    void set_floor(std::optional<model::TerrainTexture> floor) { floor_ = std::move(floor); }
    // The map picture, a PNG at its saved resolution, or empty.
    const Bytes& picture() const { return picture_; }
    void set_picture(Bytes png) {
        picture_ = std::move(png);
        ++revision_;
    }
    // For a new object: after every id there is.
    ElementId new_element_id();

    // Every slot, the removed ones too. The order is that of the import, then of adding.
    const std::vector<MapElement>& elements() const { return elements_; }
    // Null if there is none, or it has been removed.
    const MapElement* find(ElementId id) const;
    // The slot of an element, of a removed one too.
    std::optional<std::uint32_t> slot(ElementId id) const;
    // The element of the map's object number `index`, or null.
    const MapElement* object(std::size_t index) const;
    std::size_t count(MapLayer layer) const { return counts_[static_cast<std::size_t>(layer)]; }
    std::size_t live_count() const;

    // Slots whose label, prototype, name or legacy id contain every word of `query` (any case);
    // all of them for an empty query. Grouped by layer in the order of MapLayer, sorted by label
    // within one. Removed elements are left out.
    void search(std::string_view query, std::vector<std::uint32_t>& out) const;
    // What the inspector shows, read only.
    std::vector<MapProperty> properties(ElementId id) const;

    // A placed object that is there; none for anything else.
    std::optional<ObjectState> state(ElementId id) const;
    std::optional<Placement> placement(ElementId id) const;
    // The object's record, or null.
    const model::MapObject* map_object(ElementId id) const;
    // An entity that is there (an area, line or point); none for anything else.
    std::optional<EntityState> entity_state(ElementId id) const;
    const model::MapEntity* map_entity(ElementId id) const;
    // The header's lists; an entry point or camera element's `index` is a place in them (a map's
    // start camera comes after the named ones).
    const HeaderState& header() const { return header_; }
    // Terrain command samples awaiting viewport refresh.
    void set_height(std::uint32_t index, float value) {
        if (index < map_.terrain.heights.size()) {
            map_.terrain.heights[index] = value;
            changed_heights_.push_back(index);
            ++revision_;
        }
    }
    std::vector<std::uint32_t> take_heights() { return std::exchange(changed_heights_, {}); }

    // Ground painted with materials. A change gives the list of layers, and tiles by layer (empty: none there).
    const model::GroundPaint& paint() const { return map_.paint; }
    void set_paint_layers(const std::vector<std::pair<std::uint32_t, std::string>>& layers);
    void set_paint_tile(std::uint32_t layer, model::PaintChunk chunk, const model::PaintTile& tile);
    // The chunks whose tiles have changed since the last call, for the view.
    std::vector<model::PaintChunk> take_paint() { return std::exchange(changed_paint_, {}); }

    // Sets the header and brings its elements up to date. The old ones that are gone are removed,
    // so that undo finds them where they were.
    void set_header(const HeaderState& header);
    // The roads drawn with the road tools (oe::roads). Changes with every edit of them.
    const model::RoadNetwork& roads() const { return map_.roads; }
    std::uint64_t roads_revision() const { return roads_revision_; }
    void set_roads(const model::RoadNetwork& roads) {
        map_.roads = roads;
        ++roads_revision_;
        ++revision_;
    }
    MapSettings settings() const;
    void set_settings(const MapSettings& settings);

    // Changes, for the commands of map_commands.hpp: anything else edits through a CommandStack.
    // put() adds an object, or sets everything of the one that has its id. The selection is the
    // caller's: a command deselects what it removes.
    void put(const ObjectState& state);
    // Adds an entity, or sets everything of the one that has its id (its kind stays).
    void put_entity(const EntityState& state);
    // Marks an object or entity removed, or brings it back.
    void set_removed(ElementId id, bool removed);
    void set_placement(ElementId id, const Placement& placement);
    void set_flags(ElementId id, bool hidden, bool locked);
    void set_group(ElementId id, std::uint64_t group);
    void set_object(ElementId id, const model::MapObject& object);

    // Which models got another list of material slots (a file beside the document, changed by a command):
    // the view loads them again.
    void touch_material_slots(std::string model) { touched_slots_.push_back(std::move(model)); }
    std::vector<std::string> take_material_slot_changes() { return std::exchange(touched_slots_, {}); }

    // The slots changed since the last call (each once), for the view. Selecting changes nothing.
    void take_changes(std::vector<std::uint32_t>& out);
    // Counts every change.
    std::uint64_t revision() const { return revision_; }
    // Counts what changes the lists: objects added, removed or renamed.
    std::uint64_t list_revision() const { return list_revision_; }
    // How many placed objects are named so, in any case; 0 for no name. Kept up with every change,
    // so that pasting need not look through the map.
    int name_count(std::string_view name) const;
    // A map id that nothing on the map has had.
    std::uint32_t new_map_id() { return next_map_id_++; }

  private:
    void count_name(const std::string& name, int by);
    // Adds the element, or sets everything of the one with its id (and brings it back if removed).
    void place_element(const MapElement& element);
    void sync_header_elements();
    void index_element(std::uint32_t slot); // the label and what search() looks in
    void insert_in_order(std::uint32_t slot);
    bool ordered_before(std::uint32_t a, std::uint32_t b) const;
    MapElement* placed(ElementId id); // a live placed object
    void touch(std::uint32_t slot);

    std::vector<std::uint32_t> changed_heights_;
    std::vector<model::PaintChunk> changed_paint_;
    model::Map map_;
    HeaderState header_;
    bool header_edited_ = false; // only then are entry points and cameras written anew
    std::vector<MapElement> elements_;
    std::vector<std::string> haystack_; // lower case, one per element
    std::vector<std::string> folded_;   // the label, lower case: the order
    std::vector<std::uint32_t> order_;  // every slot, by layer and label
    std::unordered_map<std::uint64_t, std::uint32_t> by_id_;
    std::vector<std::uint32_t> by_object_; // map object index -> element index
    std::array<std::size_t, kMapLayers> counts_{};
    std::vector<std::uint32_t> changed_;
    std::vector<std::uint8_t> is_changed_;
    std::uint64_t revision_ = 0, list_revision_ = 0, roads_revision_ = 0;
    std::uint32_t next_map_id_ = 1;
    std::unordered_map<std::string, int> names_; // folded name -> placed objects of it
    std::uint64_t last_id_ = 0;                  // the highest of an object or entity
    std::optional<model::TerrainTexture> floor_;
    Bytes picture_;
    std::map<std::uint64_t, codec::native::Table> unknown_;
    std::map<std::string, codec::native::Table> unknown_of_file_;
    void build(const std::vector<codec::native::NativeObject>& objects,
               const std::vector<std::uint64_t>& entities);
    std::vector<std::string> touched_slots_;
};

} // namespace oe::editor

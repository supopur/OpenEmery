#pragma once
// A map open in the editor: what is placed on it, as elements with ids that the outliner, the
// viewport and the inspector share.
//
// Phase 0d imports a legacy map into memory to look at it: the document has no file of its own and
// no commands. The native map format and editing come with phases 1 and 2 (docs/editor-plan.md).

#include "oe/editor/document.hpp"
#include "oe/model/map.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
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
    Count
};
inline constexpr std::size_t kMapLayers = static_cast<std::size_t>(MapLayer::Count);

const char* layer_name(MapLayer layer); // "Vehicles"
// Whether its elements are placed prototypes (model::Map::objects).
inline bool is_object_layer(MapLayer layer) {
    return layer <= MapLayer::Persons;
}

struct MapElement {
    ElementId id;
    MapLayer layer = MapLayer::Objects;
    std::uint32_t index = 0; // into the map's objects, entities, entry points or regions
    std::uint32_t legacy_id = 0;
    std::string label;  // for lists: the name, or the prototype's name and the legacy id
    std::string source; // the prototype, or what an entity refers to
    Vec3 position;      // where it is (the middle of an area or line)
    std::optional<Aabb> bounds;
};

struct MapProperty {
    std::string name, value;
};

class MapDocument final : public Document {
  public:
    std::string_view kind() const override { return "map"; }
    // A legacy map is only looked at: there is nothing to write yet.
    Bytes write() const override { return {}; }
    // Imports a legacy map (the whole file, out of its container).
    Result<void> read(ByteView data) override;
    const CommandRegistry& commands() const override;

    // As read(), from a map already decoded.
    void set_map(model::Map map);
    const model::Map& map() const { return map_; }

    // Grouped by layer in the order of MapLayer, sorted by label within one.
    const std::vector<MapElement>& elements() const { return elements_; }
    const MapElement* find(ElementId id) const;
    // The element of the map's object number `index`, or null.
    const MapElement* object(std::size_t index) const;
    std::size_t count(MapLayer layer) const { return counts_[static_cast<std::size_t>(layer)]; }

    // Indices into elements() whose label, prototype, name or legacy id contain every word of
    // `query` (any case); all of them for an empty query.
    void search(std::string_view query, std::vector<std::uint32_t>& out) const;
    // What the inspector shows, read only.
    std::vector<MapProperty> properties(ElementId id) const;

  private:
    model::Map map_;
    std::vector<model::MapEntryPoint> entry_points_;
    std::vector<MapElement> elements_;
    std::vector<std::string> haystack_; // lower case, one per element
    std::unordered_map<std::uint64_t, std::uint32_t> by_id_;
    std::vector<std::uint32_t> by_object_; // map object index -> element index
    std::array<std::size_t, kMapLayers> counts_{};
};

} // namespace oe::editor

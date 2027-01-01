#pragma once
// What the viewport shows, read from the open mod's files: nothing, one model, or a map with the
// document that lists what is placed on it and the history of its edits. It loads in the background
// a little every frame, and follows the document's changes (sync()).
//
// Replaced as a whole when another model, map or mod is opened: destroy it, then call
// Renderer::release_scene().

#include "log.hpp"
#include "scene.hpp"
#include "map_surfaces.hpp"
#include "paint_surfaces.hpp"
#include "road_surfaces.hpp"
#include "view_lights.hpp"

#include "oe/editor/map_edit.hpp"
#include "oe/editor/open_document.hpp"
#include "oe/editor/pick.hpp"
#include "oe/editor/transform.hpp"
#include "oe/render/graphics_settings.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ImDrawList;

namespace oe::editor_app {

// What check() found wrong with the open map.
struct MapCheck {
    std::size_t elements = 0, objects = 0;
    std::vector<std::string> failures; // elements that cannot be picked
};

// How the map is shown: the time of day, the weather and the lights. A preview, never saved.
struct Environment {
    std::optional<double> time_of_day; // seconds after midnight; else the map's
    float rain = 0;                    // wet ground, 0..1
    float fog = 0;                     // light scattered in the air, 0..2
    float sun_azimuth = 37, sun_elevation = 45;
    bool headlights = false, blue_lights = false; // of the vehicles
    bool lights = true;                           // the maps' own lamps, coronas and windows
};

// What a material dragged over the picture would be put on.
struct MaterialTarget {
    editor::ElementId element; // of the map; {} for a shown model
    bool polygon = false;      // a detail polygon, else a surface of a model
    std::string model;         // the model's path, as the loader knows it
    std::string name;          // of the model's surface
    std::size_t index = 0;     // and its number
    std::vector<Vec3> outline; // of the polygon
    std::vector<std::array<Vec3, 3>> triangles; // of the surface, in the world
};

// Which objects a query of the surface leaves out.
using Excluded = std::unordered_set<std::uint64_t>;

class MapView {
  public:
    // `files` must outlive the view. `spill`: where undo steps go when memory is full.
    // `graphics`: the user's saved settings (render/graphics_settings.hpp) for shadows, water, bloom,
    // fog light and wet roads in the viewport.
    MapView(drivers::Renderer& renderer, const vfs::Vfs& files, std::filesystem::path spill = {},
            const render::GraphicsSettings& graphics = {});

    void preview_model(const viewer::Prototype& model, bool visible = true);
    // After preview_model(): shows part `part`, a door with a morph clip, this far open.
    void pose_preview_door(const viewer::Prototype& model, std::size_t part, float openness, bool opening);
    Result<void> show_model(const std::string& path);
    Result<void> open_map(const std::string& path);
    // A native map in the folder `folder` of the mod. With `options` it is opened as a document
    // that can be saved and recovered; without, it is only looked at and edited in memory. With
    // unsaved changes of an earlier run it waits: nothing is shown until resume().
    Result<void> open_native(const std::string& path, const std::filesystem::path& folder,
                             std::optional<editor::OpenDocument::Options> options);
    // A native map waits for an answer about the unsaved changes of an earlier run.
    bool waiting() const { return file_ && !document_; }
    // The open native map's file, else null.
    editor::OpenDocument* file() { return file_.get(); }
    const editor::OpenDocument* file() const { return file_.get(); }
    // After the unsaved changes have been recovered or discarded: shows the map.
    Result<void> resume();
    // Saves a map that has no file yet (an imported one) as a native map in `folder`. From then on
    // it is that file's, with its history.
    Result<void> save_as(const std::string& path, const std::filesystem::path& folder,
                         editor::OpenDocument::Options options);
    // Places what has loaded, for at most `budget_ms`, and follows the document's changes.
    void pump(double budget_ms, Log& log);
    // Whether everything asked for is in the scene. Editing waits for it.
    bool loaded() const { return !stream_ || complete_; }

    std::span<const render::InstanceSet::Id> model_slots() const { return model_slots_; }
    viewer::Scene& scene() { return scene_; }
    const std::string& path() const { return path_; }
    // The open map and its history, else null.
    editor::MapDocument* document() { return document_; }
    const editor::MapDocument* document() const { return document_; }
    editor::CommandStack* history() { return history_; }
    const editor::CommandStack* history() const { return history_; }

    // Brings instances, pick shapes and outlines up to date with the document. pump() does it;
    // call it to see an edit in the same frame.
    void sync();
    // The roads as laid out now, for the road tools. Up to date after sync().
    const roads::Layout& roads() const { return road_layout_; }
    std::uint64_t roads_revision() const { return roads_shown_; }
    // The ground under the roads.
    roads::Ground road_ground() const;
    void refresh_ground(std::span<const std::uint32_t> samples, bool committed);
    // Shows these chunks of `paint`, which a running stroke has not put into the document yet.
    void show_paint(const model::GroundPaint& paint, std::span<const model::PaintChunk> chunks);

    // Layers: what is drawn over or in the picture and can be picked in it.
    bool shown(editor::MapLayer layer) const { return shown_[static_cast<std::size_t>(layer)]; }
    void set_shown(editor::MapLayer layer, bool shown);

    editor::PickView view(Vec2 size) const;
    assets::AssetLoader& loader() { return loader_; }
    // Where the pointer meets the shown model (not a map): for placing lights on it.
    std::optional<Vec3> model_hit(Vec2 at, Vec2 size) const;
    // The elements at a place of the viewport (from its top left, in the interface's units).
    std::vector<editor::PickShapes::Hit> pick(Vec2 at, Vec2 size) const;
    // Moves the camera so that the elements, or the whole scene, are in view; it looks the same way.
    void frame_elements(std::span<const editor::ElementId> ids);
    void frame_element(editor::ElementId id) { frame_elements({&id, 1}); }
    void frame_all();
    // The camera stands at `position` and looks the way a map's camera does (degrees, as the file has them).
    void look_from(Vec3 position, float yaw, float pitch);
    void frame_box(const Aabb& box);
    // Lines and markers of the shown layers and the selection, over the picture.
    void draw_overlay(ImDrawList& draw, Vec2 from, Vec2 size) const;

    // The box of an element's model in its own space, if its model is in.
    std::optional<Aabb> local_box(editor::ElementId id) const;
    // The box of an element in the world, for framing and rulers.
    std::optional<Aabb> world_box(editor::ElementId id) const;
    // Where the pointer meets the terrain, whatever stands on it: for drawing areas on the ground.
    std::optional<Vec3> terrain_at(Vec2 at, Vec2 size) const;
    // Where a look from a point above the terrain meets it; none from below.
    std::optional<Vec3> ground_along(Vec3 eye, Vec3 direction) const;
    // What the pointer is on: the terrain or the nearest surface of a shown object.
    std::optional<Vec3> surface_at(Vec2 at, Vec2 size, const Excluded& excluded) const;
    // The height of what is under a point (from a little above it): terrain or an object.
    std::optional<float> ground_height(Vec3 from, const Excluded& excluded) const;
    std::optional<float> terrain_height(float x, float y) const;

    // While these are dragged they are drawn as moving things, so that the cached shadows are not
    // redone every frame; their pick shapes follow at the end.
    void begin_drag(std::span<const editor::ElementId> ids);
    void end_drag();

    // A stand-in of what is about to be placed (it casts no shadow and is not picked).
    // "" hides it. False if the prototype has nothing to draw.
    bool show_ghost(const std::string& prototype);
    void move_ghost(const Mat4& world);
    // The prototype if it has loaded; else the workers are asked for it and it is null for now.
    std::shared_ptr<const viewer::Prototype> prototype_ready(const std::string& path);
    // Another object in the scene that is not of the map; the caller moves and hides its parts.
    void place_extra(const viewer::Prototype& prototype, std::vector<viewer::Scene::Part>& parts);
    const vfs::Vfs& files() const { return files_; }
    // The prototype, loaded now if it was not.
    std::shared_ptr<const viewer::Prototype> prototype(const std::string& path);
    // The commands of the prototype's file (what a new object starts with).
    std::vector<std::string> prototype_commands(const std::string& path) const;
    // The entries of a prototype's Children list that a map switches on (Instantiate 0).
    struct OptionalPart {
        std::uint32_t id = 0;
        std::string name; // the entry's, else its file's
    };
    // Empty where the map's list means nothing: persons other than squad members.
    std::vector<OptionalPart> optional_parts(const std::string& path);

    // The frame's parameters for the preview: daylight, lamps, lit lights and weather.
    render::FrameParams frame_params(const Environment& environment, float aspect, std::uint32_t height,
                                     double time, double dt, bool all);

    // The map from straight above, north up, as the map picture's source: noon, no lamps, rain or
    // fog, about `longest` pixels on its longer side. The camera is put back afterwards.
    Result<model::Image> render_overview(std::uint32_t longest);

    // The detail polygon or model surface at a place of the viewport; none for anything else.
    std::optional<MaterialTarget> material_target(Vec2 at, Vec2 size);
    std::optional<MaterialTarget> ground_target(Vec2 at, Vec2 size) const;
    // Loads a model again, and what holds it, after its material slots changed. A shown model (not a
    // map) is to be opened again instead.
    void reload_models(const std::string& model);
    // A model of what is shown without a map, to load it again with; "" for none.
    std::string shown_model();
    // Draws the map's surfaces and the models that wear them again after materials were written.
    void refresh_materials(const std::vector<std::string>& materials);

    // Once loaded: points at every element (a ray at its shape; for lines and areas the pointer, with
    // the camera turned to it) and reports those that are not found.
    MapCheck check();
    std::size_t visible_surface_count() const; // UI test: actual surface draws, excluding outlines

  private:
    struct Shape {
        std::vector<Vec3> line; // an outline or line, or one point
        std::vector<Vec3> top;  // the same points raised by the height of a trigger or virtual object
        bool closed = false;
        std::array<Vec3, 8> box{}; // the corners of what a placed object fills
        bool has_box = false;
        bool outline = false; // fallback for an incomplete or broken surface
    };
    // What is drawn of one element (by its slot).
    struct Visual {
        std::vector<viewer::Scene::Part> parts;
        std::shared_ptr<const viewer::Prototype> prototype; // null: not loaded, or no model
        std::string path;                                   // the prototype's, "" : not asked for
        std::string source;                                 // and as the map names it
        std::vector<std::uint32_t> children;                // the map's list the parts were set from
        Aabb local{};
        bool has_local = false, mover = false, dragged = false, lit = false;
        Mat4 world;
    };
    Visual& visual(std::size_t slot);
    void add_entity_shapes();
    void add_entity_shape(std::size_t slot);
    void refresh_entity(std::size_t slot);
    void refresh_surface(std::size_t slot);
    void set_all_visible(bool all);
    void add_placed();
    void finish(Log& log);
    void take_loaded();
    void request(std::size_t slot, const std::string& path);
    void build(std::size_t slot, std::shared_ptr<const viewer::Prototype> prototype);
    void refresh(std::size_t slot);
    void set_local_box(std::size_t slot);
    void add_shapes(std::size_t slot);
    void add_pick_shapes(std::size_t slot) const;
    // Makes pick shapes that were put off, for up to so many milliseconds (all of them by default).
    void flush_shapes(double budget_ms = 1e9) const;
    bool visible(const editor::MapElement& e) const;
    bool static_instance(const Visual& v, const viewer::Scene::Part& part) const;
    static bool part_drawn(const Visual& v, std::size_t part);
    // Shows or hides an object; children the map leaves off stay hidden.
    void show_parts(const Visual& v, bool visible);

    drivers::Renderer& renderer_;
    const vfs::Vfs& files_;
    std::unordered_set<std::string> asked_; // by prototype_ready()
    // Loaded before their materials changed: kept, so that no new model takes one's address on the GPU.
    std::vector<std::shared_ptr<const viewer::Prototype>> retired_;
    // Loads again the models `which` picks, with the prototypes holding them and what shows those.
    void reload_where(const std::function<bool(const assets::CpuModel&)>& which);
    assets::AssetLoader loader_;
    assets::GpuAssets assets_;
    render::GraphicsSettings graphics_;
    viewer::Scene scene_;
    viewer::ViewLights lights_;
    std::unique_ptr<viewer::MapStream> stream_;
    // The map's document and history: its own for an imported map, the file's for a native one.
    Result<void> show_map(const std::string& path);
    std::unique_ptr<editor::Document> own_document_;
    std::unique_ptr<editor::CommandStack> own_history_;
    std::unique_ptr<editor::OpenDocument> file_;
    editor::MapDocument* document_ = nullptr;
    editor::CommandStack* history_ = nullptr;
    std::filesystem::path spill_;
    std::string path_;
    std::vector<render::InstanceSet::Id> model_slots_;
    editor::PickShapes model_shapes_; // of a shown model
    bool complete_ = false;
    std::size_t placed_seen_ = 0; // of stream_->placed_objects()
    std::size_t warnings_logged_ = 0;
    // After a large move the pick shapes are made over a few frames, or at once by what picks.
    mutable editor::PickShapes shapes_;
    mutable std::vector<std::uint32_t> stale_shapes_; // slots
    mutable std::vector<std::uint8_t> stale_;         // by slot
    bool defer_shapes_ = false;
    bool heights_stale_ = false; // the water's height texture is older than the ground
    bool shapes_wait_ = false;                      // not in the frame of the move itself
    std::vector<Shape> overlay_;                    // one per element of the document
    std::vector<Visual> visuals_;                   // one per element of the document
    std::unordered_map<std::size_t, render::RenderMesh> surface_meshes_; // stable addresses for picking
    std::unordered_map<std::size_t, viewer::EditableSurface> surfaces_;
    void refresh_roads(bool ground);
    std::optional<viewer::RoadSurfaces> road_surfaces_;
    std::optional<viewer::PaintSurfaces> paint_surfaces_;
    void refresh_paint(bool all);
    roads::Layout road_layout_;
    std::uint64_t roads_shown_ = ~std::uint64_t{0};
    std::array<bool, editor::kMapLayers> shown_{};
    std::vector<std::uint32_t> changes_;
    std::vector<std::uint32_t> dragged_;
    bool dragging_ = false;
    std::unordered_map<std::string, std::vector<std::uint32_t>> waiting_; // prototype key -> slots
    std::unordered_map<std::string, std::shared_ptr<const viewer::Prototype>> loaded_prototypes_;
    std::vector<std::shared_ptr<const viewer::Prototype>> finished_;
    double map_day_seconds_ = 12 * 3600.0; // the map's own start
    std::vector<std::uint32_t> lit_;       // slots whose prototype has lights
    std::vector<viewer::MapStream::LitObject> lamp_objects_;
    std::uint64_t lamp_revision_ = 1, lamp_collected_ = 0;
    // The ghost: instances per prototype, made once, shown one at a time.
    std::unordered_map<std::string, std::vector<viewer::Scene::Part>> ghosts_;
    std::string ghost_;
    float aspect_ = 16.0f / 9; // of the picture last drawn
};

} // namespace oe::editor_app

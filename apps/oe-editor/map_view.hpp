#pragma once
// What the viewport shows, read from the open mod's files: nothing, one model, or a map with the
// document that lists what is placed on it. It loads in the background a little every frame.
//
// Replaced as a whole when another model, map or mod is opened: destroy it, then call
// Renderer::release_scene().

#include "log.hpp"
#include "scene.hpp"

#include "oe/editor/map_document.hpp"
#include "oe/editor/pick.hpp"

#include <array>
#include <deque>
#include <memory>
#include <string>
#include <vector>

struct ImDrawList;

namespace oe::editor_app {

// What check() found wrong with the open map.
struct MapCheck {
    std::size_t elements = 0, objects = 0;
    std::vector<std::string> failures; // elements that cannot be picked
};

class MapView {
  public:
    // `files` must outlive the view.
    MapView(drivers::Renderer& renderer, const vfs::Vfs& files);

    Result<void> show_model(const std::string& path);
    Result<void> open_map(const std::string& path);
    // Places what has loaded, for at most `budget_ms`.
    void pump(double budget_ms, Log& log);
    // Whether everything asked for is in the scene.
    bool loaded() const { return !stream_ || complete_; }

    viewer::Scene& scene() { return scene_; }
    const std::string& path() const { return path_; }
    // The open map, else null.
    editor::MapDocument* document() { return document_.get(); }
    const editor::MapDocument* document() const { return document_.get(); }

    // Layers: what is drawn over or in the picture and can be picked in it.
    bool shown(editor::MapLayer layer) const { return shown_[static_cast<std::size_t>(layer)]; }
    void set_shown(editor::MapLayer layer, bool shown);

    // The elements at a place of the viewport (from its top left, in the interface's units).
    std::vector<editor::PickShapes::Hit> pick(Vec2 at, Vec2 size) const;
    // Turns the camera's target to an element, or to the whole scene.
    void frame_element(editor::ElementId id);
    void frame_all();
    // Lines and markers of the shown layers and the selection, over the picture.
    void draw_overlay(ImDrawList& draw, Vec2 from, Vec2 size) const;

    // Once loaded: points at every element (a ray at its shape; for lines and areas the pointer, with
    // the camera turned to it) and reports those that are not found.
    MapCheck check();

  private:
    struct Shape {
        std::vector<Vec3> line; // an outline or line, or one point
        bool closed = false;
        std::array<Vec3, 8> box{}; // the corners of what a placed object fills
        bool has_box = false;
    };
    editor::PickView view(Vec2 size) const;
    void add_entity_shapes();
    void add_placed();
    void finish(Log& log);

    drivers::Renderer& renderer_;
    assets::AssetLoader loader_;
    assets::GpuAssets assets_;
    viewer::Scene scene_;
    std::unique_ptr<viewer::MapStream> stream_;
    std::unique_ptr<editor::MapDocument> document_;
    std::string path_;
    bool complete_ = false;
    std::size_t placed_seen_ = 0; // of stream_->placed_objects()
    std::size_t warnings_logged_ = 0;
    editor::PickShapes shapes_;
    std::vector<Shape> overlay_;                    // one per element of the document
    std::deque<render::RenderMesh> surface_meshes_; // decals and detail polygons, to pick them
    std::array<bool, editor::kMapLayers> shown_{};
};

} // namespace oe::editor_app

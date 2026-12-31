#pragma once
// The tools on an open map: selecting, the gizmos, placing from the asset browser, the ruler, the
// grid, and what the keyboard does to the selection. Every change goes through editor::MapEdit, so
// each is a step of the map's history.

#include "area_tool.hpp"
#include "keymap.hpp"
#include "log.hpp"
#include "map_view.hpp"
#include "modal_input.hpp"
#include "road_tools.hpp"

#include "oe/editor/gizmo.hpp"
#include "oe/editor/ground_paint.hpp"
#include "oe/editor/landscape.hpp"
#include "oe/editor/asset_index.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

struct ImDrawList;

namespace oe::editor_app {

// How the tools are set; kept when another map is opened.
struct ToolSettings {
    editor::Tool tool = editor::Tool::Move;
    bool local = false; // gizmo axes: the object's own instead of the world's
    bool snap = false;  // to the grid and angle steps (Ctrl while dragging turns it round)
    bool follow = true; // moved objects keep their height above the terrain
    bool grid = false;  // drawn on the ground
    bool measuring = false;
    RoadSettings roads;
    float grid_m = 1, angle_degrees = 15, scale_step = 0.1f;
};

// The name of the drag and drop payload that carries a prototype's vfs path.
inline constexpr const char* kPrototypePayload = "oe.prototype";

class Thumbnails;

class MapTools {
  public:
    // `view` must hold an open map and outlive this, as must the others.
    MapTools(MapView& view, ToolSettings& settings, Log& log);

    editor::MapEdit& edit() { return edit_; }
    // The tiles of the paint brush's picker; may be null.
    Thumbnails* thumbnails = nullptr;
    // A prototype the map's menu asked to open on its own, once; else "".
    std::string take_edit() { return std::exchange(edit_prototype_, {}); }

    // --- The viewport ------------------------------------------------------------------------
    // The column of tools over the picture, with buttons of `size`, and the settings above it.
    void shelf(const std::function<void()>& add_marker, float size);
    void header();
    bool terrain_active() const { return sculpting_; }
    bool painting_ground() const {
        return sculpting_ && (painting_ == Painting::Paint || painting_ == Painting::Erase);
    }
    // Starts the material brush with this material.
    void paint_with(const std::string& material);
    RoadTools& roads() { return road_; }
    const RoadTools& roads() const { return road_; }
    bool terrain_panel(const editor::AssetIndex* assets);
    bool road_panel(editor::ElementId id, const editor::AssetIndex* assets);
    // Mouse input of the viewport item just submitted, at `from` on the screen.
    void viewport(Vec2 from, Vec2 size);
    // The left button is busy with a tool: the camera leaves it alone.
    bool boxing() const { return box_.has_value(); }
    bool owns_left() const { return owns_left_; }
    // A G, R or S transform is running: the keys and buttons are its own.
    bool modal() const { return modal_.has_value() || area_.grabbing() || stroke_.has_value() || ground_stroke_.has_value(); }
    // The tool that draws areas, lines and points, and edits their points.
    AreaTool& areas() { return area_; }
    // Gizmo, grid, ruler and marks, over the picture.
    void draw(ImDrawList& draw, Vec2 from, Vec2 size);
    // What the tools are waiting for, for the viewport's corner; "" when nothing.
    std::string hint() const;

    // --- Commands ----------------------------------------------------------------------------
    // True if the action is one of the map's and was done (or there was nothing to do).
    bool run(Action action);
    void show_layer_of(model::MapEntityKind kind); // shows the outliner layer of what is drawn
    // The keys that repeat or are held: arrows, brackets, Enter, Escape.
    void keys(float dt);
    // Starts placing a prototype: a ghost follows the pointer.
    void place(const std::string& prototype);
    bool placing() const { return !placing_.empty(); }
    void cancel();

    // As a click on the element: with its group unless `single`; `toggle` adds or takes it out.
    void select(editor::ElementId id, bool toggle, bool single);

  private:
    std::optional<editor::Gizmo> gizmo(const editor::PickView& view) const;
    editor::Snapping snapping(bool invert) const;
    float grid_units() const { return settings_.grid_m * editor::kUnitsPerMetre; }
    void click(Vec2 at, Vec2 size);
    void context_menu();
    void select_box(Vec2 a, Vec2 b, Vec2 size, bool add);
    void select_all();
    void step_selection(int by);
    void begin_handle(editor::Handle handle, const editor::PickView& view, Vec2 mouse);
    void end_handle(bool keep);
    // G, R or S; with `duplicate`, on fresh copies (Shift+D), in one step with them.
    void start_modal(editor::ModalKind kind, bool duplicate);
    void end_modal(bool keep);
    // The point to place or paste at: the surface there, on the grid if snapping.
    std::optional<Vec3> target_point(Vec2 at, bool invert_snap) const;
    std::optional<Vec3> target_or_front() const; // under the pointer, else in the middle of the view
    void update_ghost(Vec2 at, bool invert_snap);
    void commit_place(bool keep);
    editor::ObjectState new_object(const std::string& prototype, Vec3 at, float heading);
    void paste();
    void nudge(Vec3 by, bool fresh);
    void draw_grid(ImDrawList& draw, Vec2 from, const editor::PickView& view) const;
    void draw_ruler(ImDrawList& draw, Vec2 from, const editor::PickView& view) const;
    void draw_gizmo(ImDrawList& draw, Vec2 from, const editor::PickView& view) const;

    void terrain_input(bool pressed, bool stop);
    void finish_stroke(bool keep);
    void landscape_overlay(ImDrawList& draw, Vec2 from, const editor::PickView& view);
    void texture_picker(const editor::AssetIndex* assets);
    void add_surface(std::vector<Vec3> outline);
    // What the terrain brush does: heights, or materials on the ground (Polygon: a detail polygon a stroke).
    enum class Painting { None, Paint, Erase, Polygon };
    void start_terrain(Painting mode);
    void set_painting(Painting mode);
    void paint_palette(const editor::AssetIndex* assets);
    std::pair<float, float> brush_range() const; // of the radius, in world units
    bool sculpting_ = false;
    Painting painting_ = Painting::None;
    std::optional<editor::PaintStroke> ground_stroke_;
    std::string ground_material_; // of the material brush
    editor::Brush brush_;
    std::optional<editor::Stroke> stroke_;
    std::optional<Vec3> brush_at_, previous_;
    editor::PaintPath paint_;
    std::uint64_t stroke_revision_ = 0;
    float spacing_ = 4, shoulder_ = 0.5f, feather_ = 2, join_ = 3, clearance_ = 1;
    float low_ = -5, high_ = 15, repeat_ = 8, lane_width_ = 3.5f, verge_ = 1.5f;
    int lanes_ = 1, junction_ = 1, group_ = 1, green_ = 15, spaces_ = 4;
    float station_ = 0.5f, bay_width_ = 2.5f, bay_length_ = 5, interval_ = 30;
    bool left_side_ = false, section_preview_ = false;
    std::string mast_, traffic_;
    char mast_filter_[96]{}, traffic_filter_[96]{};
    bool roadside_panel(editor::ElementId id, const editor::AssetIndex* assets, float length);
    bool reverse_lanes_ = true, flip_ = true;
    std::string texture_, png_, feedback_;
    float material_scale_ = 1; // a painted material's "Scale"
    char png_filter_[96]{};

    MapView& view_;
    ToolSettings& settings_;
    Log& log_;
    editor::MapEdit edit_;
    AreaTool area_;
    RoadTools road_;

    Vec2 size_{1280, 800}, mouse_{}; // of the last viewport(), from its top left
    bool hovered_ = false;
    bool owns_left_ = false;
    editor::Handle hover_ = editor::Handle::None;
    std::optional<editor::GizmoDrag> drag_;
    std::optional<editor::ModalTransform> modal_;
    bool duplicating_ = false; // the transform's step also made its objects
    editor::Motion motion_;    // of the drag or transform, for the readout
    std::optional<Vec2> box_;  // where a box selection started
    Vec2 last_pick_{-1, -1};   // clicks at one place go through what lies under it
    std::string placing_;      // the prototype's vfs path
    std::string edit_prototype_;
    bool dropping_ = false; // a ghost of a drag from the asset browser
    float heading_ = 0;     // of the ghost, radians
    std::optional<Vec3> ghost_at_;
    bool ghost_drawn_ = false; // it has a model
    std::vector<Vec3> ruler_;
    std::optional<Vec3> cursor_; // the ruler's loose end
    std::uint64_t nudge_gesture_ = 0;
};

} // namespace oe::editor_app

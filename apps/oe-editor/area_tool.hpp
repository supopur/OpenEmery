#pragma once
// Drawing and editing the map's areas, lines and points (docs/editor.md "Map areas"), the
// Blender way: a click adds a point, Enter or a click on the first point closes the shape, G moves
// the selected points (or the whole element), X and Backspace delete points, and points are laid
// on the terrain. No extrude. Every change is a step of the map's history (editor::MapEdit).

#include "map_view.hpp"

#include "oe/editor/entity_edit.hpp"
#include "oe/editor/map_edit.hpp"

#include <optional>
#include <string>
#include <vector>

struct ImDrawList;

namespace oe::editor_app {

struct ToolSettings;

class AreaTool {
  public:
    // The references must outlive this.
    AreaTool(MapView& view, editor::MapEdit& edit, const ToolSettings& settings);

    // --- Drawing a new one ---------------------------------------------------------------------
    // The next clicks make a new element of this kind.
    void begin_draw(model::MapEntityKind kind);
    // The next click places an entry, an exit or a camera (a part of the map's header, not an entity).
    enum class HeaderKind { Entry, Exit, Camera, Start };
    void begin_header(HeaderKind kind);
    bool drawing() const { return drawing_.has_value(); }
    // The kind being drawn; nothing for a part of the header.
    std::optional<model::MapEntityKind> drawn_kind() const {
        return drawing_ && !drawing_->header ? std::optional(drawing_->kind) : std::nullopt;
    }
    bool has_points() const { return drawing_ && !drawing_->points.empty(); }
    // One frame of the viewport while drawing: the pointer, whether it clicked or right-clicked.
    // `keep`: a point-like element stays in the tool for the next one (Shift).
    void draw_frame(Vec2 mouse, Vec2 size, bool hovered, bool clicked, bool right_clicked, bool invert_snap,
                    bool keep);
    // Enter: closes the shape (an area, or ends a line) if it has enough points.
    void finish_drawing();
    // Backspace: the last point back.
    void take_back();
    // Escape or a right click.
    void cancel();

    // --- Points of the selected element -----------------------------------------------------------
    // A click at `at`: on a point of the primary entity selects it (`toggle`: adds or removes it);
    // on an edge with `insert` adds a point there. False if it hit neither.
    bool pick_vertex(Vec2 at, Vec2 size, bool toggle, bool insert);
    bool has_vertices() const;
    void select_all_vertices();
    void clear_vertices() { vertices_.clear(); }
    // X, Delete or Backspace: the selected points. False if there were none.
    bool delete_vertices();
    // The selected points of the primary entity, for the inspector.
    const std::vector<std::size_t>& vertices() const { return vertices_; }
    // Reverses the order of the primary entity's points (a path's direction).
    bool reverse_primary();

    // --- G ------------------------------------------------------------------------------------
    // Whether G has something here to move: selected points, or entities and no placed objects.
    bool can_grab() const;
    void begin_grab(Vec2 mouse, Vec2 size);
    bool grabbing() const { return grab_.has_value(); }
    // One frame while grabbing: `confirm` is a click, `cancel` a right click.
    void grab_frame(Vec2 mouse, Vec2 size, bool confirm, bool cancel_click, bool invert_snap);
    void end_grab(bool keep);

    bool busy() const { return drawing() || grabbing(); }
    std::string hint() const;
    // The points of the selected element and a shape being drawn, over the picture.
    void draw(ImDrawList& draw, Vec2 from, Vec2 size) const;

  private:
    struct Drawing {
        model::MapEntityKind kind;
        std::vector<Vec3> points;
        std::optional<Vec3> cursor;
        std::optional<HeaderKind> header; // a header element instead: `kind` does not matter
    };
    struct Grab {
        std::vector<editor::ElementId> ids;
        std::vector<editor::ElementId> header_ids; // instead of `ids`: entry points and cameras
        editor::HeaderState header_original;
        std::vector<model::MapEntity> originals; // by ids
        std::vector<std::size_t> vertices;       // empty: the whole elements
        Vec3 start;
        std::uint64_t gesture = 0;
        bool pushed = false;
        Vec3 delta;
    };
    // Where the pointer meets the terrain, on the grid if snapping.
    std::optional<Vec3> ground_point(Vec2 at, Vec2 size, bool invert_snap) const;
    // The primary entity, if the selection's primary is one with points to edit.
    const model::MapEntity* primary() const;
    void sync_vertices();
    void place_header(HeaderKind kind, Vec3 at);

    MapView& view_;
    editor::MapEdit& edit_;
    const ToolSettings& settings_;
    std::optional<Drawing> drawing_;
    std::optional<Grab> grab_;
    std::vector<std::size_t> vertices_;
    editor::ElementId vertices_of_;
    Vec2 size_{1280, 800};
};

} // namespace oe::editor_app

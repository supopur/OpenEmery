#include "area_tool.hpp"

#include "map_tools.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace oe::editor_app {
namespace {

using editor::ElementId;
using model::MapEntity;

constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

// How close a click must be to a point or an edge to mean it, in pixels at a font size of 16.
float reach() {
    return 12 * ImGui::GetFontSize() / 16;
}

float segment_distance(Vec2 p, Vec2 a, Vec2 b) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float len2 = dx * dx + dy * dy;
    const float t = len2 > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0f, 1.0f) : 0.0f;
    return std::hypot(p.x - (a.x + dx * t), p.y - (a.y + dy * t));
}

const editor::EntityKindInfo* info_of(const MapEntity& e) {
    return editor::entity_info(e.kind);
}

} // namespace

AreaTool::AreaTool(MapView& view, editor::MapEdit& edit, const ToolSettings& settings)
    : view_(view), edit_(edit), settings_(settings) {}

std::optional<Vec3> AreaTool::ground_point(Vec2 at, Vec2 size, bool invert_snap) const {
    auto point = view_.terrain_at(at, size);
    if (!point) {
        return std::nullopt;
    }
    if (settings_.snap != invert_snap) {
        const float step = settings_.grid_m * editor::kUnitsPerMetre;
        point->x = editor::snap(point->x, step);
        point->y = editor::snap(point->y, step);
    }
    point->z = view_.terrain_height(point->x, point->y).value_or(point->z);
    return point;
}

const MapEntity* AreaTool::primary() const {
    const editor::MapDocument& d = *view_.document();
    return d.map_entity(d.selection().primary());
}

void AreaTool::sync_vertices() {
    const editor::MapDocument& d = *view_.document();
    const ElementId id = d.selection().primary();
    if (vertices_of_ != id) {
        vertices_.clear();
        vertices_of_ = id;
    }
    const MapEntity* e = d.map_entity(id);
    const std::size_t n = e ? editor::entity_points(*e).size() : 0;
    std::erase_if(vertices_, [&](std::size_t i) { return i >= n; });
}

// --- Drawing -----------------------------------------------------------------------------------

void AreaTool::begin_draw(model::MapEntityKind kind) {
    cancel();
    drawing_ = Drawing{kind, {}, std::nullopt, std::nullopt};
}

void AreaTool::begin_header(HeaderKind kind) {
    cancel();
    Drawing d{model::MapEntityKind::Trigger, {}, std::nullopt, kind};
    drawing_ = std::move(d);
}

void AreaTool::cancel() {
    if (grab_) {
        end_grab(false);
    }
    drawing_.reset();
}

void AreaTool::draw_frame(Vec2 mouse, Vec2 size, bool hovered, bool clicked, bool right_clicked,
                          bool invert_snap, bool keep) {
    if (!drawing_) {
        return;
    }
    size_ = size;
    Drawing& d = *drawing_;
    d.cursor = hovered ? ground_point(mouse, size, invert_snap) : std::nullopt;
    if (right_clicked) { // done: with too few points there is nothing to keep
        const editor::EntityKindInfo* shape = d.header ? nullptr : editor::entity_info(d.kind);
        if (shape && shape->shape != editor::EntityShape::Point && d.points.size() >= shape->min_points) {
            finish_drawing();
        } else {
            cancel();
        }
        return;
    }
    if (d.header) {
        if (!clicked || !d.cursor) {
            return;
        }
        place_header(*d.header, *d.cursor);
        if (!keep || *d.header == HeaderKind::Start) {
            drawing_.reset();
        }
        view_.sync();
        return;
    }
    const editor::EntityKindInfo* info = editor::entity_info(d.kind);
    if (!clicked || !d.cursor || !info) {
        return;
    }
    if (info->shape == editor::EntityShape::Point) {
        const model::MapEntityKind kind = d.kind;
        edit_.create_entity(kind, {*d.cursor}, false, std::string("Add ") + info->name);
        if (!keep) {
            drawing_.reset();
        }
        view_.sync();
        return;
    }
    // A click on the first point of an area closes it.
    if (info->shape == editor::EntityShape::Polygon && d.points.size() >= info->min_points) {
        if (const auto first = editor::project(view_.view(size), d.points[0]);
            first && std::hypot(first->x - mouse.x, first->y - mouse.y) < reach()) {
            finish_drawing();
            return;
        }
    }
    d.points.push_back(*d.cursor);
    if (info->max_points != 0 && d.points.size() >= info->max_points) {
        finish_drawing();
    }
}

// A new entry, exit or camera at `at`. Entries and exits face the middle of the map along the nearer
// axis, as the original's do (their direction is a unit vector along x or y); a camera is the
// viewport's camera put on the ground at the click, looking the same way.
void AreaTool::place_header(HeaderKind kind, Vec3 at) {
    const model::Heightfield& t = view_.document()->map().terrain;
    if (kind == HeaderKind::Camera || kind == HeaderKind::Start) {
        const render::Camera& camera = view_.scene().camera;
        const Vec3 forward = camera.forward();
        constexpr float kDegrees = 57.29577951f;
        model::MapCameraView c;
        c.position = at;
        c.position.z += 10 * editor::kUnitsPerMetre; // up in the air: it looks from there
        c.yaw = std::atan2(forward.y, forward.x) * kDegrees;
        c.pitch = std::asin(std::clamp(-forward.z, -1.0f, 1.0f)) * kDegrees;
        c.name = "cs" + std::to_string(view_.document()->header().cameras.size());
        edit_.add_camera(c, kind == HeaderKind::Start);
        return;
    }
    const float mx = t.origin.x + 0.5f * t.spacing * static_cast<float>(t.width);
    const float my = t.origin.y + 0.5f * t.spacing * static_cast<float>(t.height);
    const float dx = mx - at.x, dy = my - at.y;
    const Vec3 direction = std::abs(dx) > std::abs(dy) ? Vec3{dx > 0 ? 1.0f : -1.0f, 0, 0}
                                                       : Vec3{0, dy > 0 ? 1.0f : -1.0f, 0};
    edit_.add_entry_point(at, direction, kind == HeaderKind::Entry ? 130 * editor::kUnitsPerMetre : 0);
}

void AreaTool::finish_drawing() {
    if (!drawing_ || drawing_->header) {
        return;
    }
    const editor::EntityKindInfo* info = editor::entity_info(drawing_->kind);
    if (!info || drawing_->points.size() < info->min_points) {
        return; // too few: the shape stays open
    }
    edit_.create_entity(drawing_->kind, drawing_->points, false, std::string("Add ") + info->name);
    drawing_.reset();
    vertices_.clear();
    view_.sync();
}

void AreaTool::take_back() {
    if (drawing_ && !drawing_->points.empty()) {
        drawing_->points.pop_back();
    }
}

// --- Points ------------------------------------------------------------------------------------

bool AreaTool::has_vertices() const {
    const editor::MapDocument& d = *view_.document();
    return !vertices_.empty() && vertices_of_ == d.selection().primary() && d.map_entity(vertices_of_);
}

void AreaTool::select_all_vertices() {
    sync_vertices();
    if (const MapEntity* e = primary()) {
        vertices_.clear();
        for (std::size_t i = 0; i < editor::entity_points(*e).size(); ++i) {
            vertices_.push_back(i);
        }
    }
}

bool AreaTool::pick_vertex(Vec2 at, Vec2 size, bool toggle, bool insert) {
    const MapEntity* e = primary();
    const editor::EntityKindInfo* info = e ? info_of(*e) : nullptr;
    if (!e || !info || info->shape == editor::EntityShape::Point) {
        return false;
    }
    sync_vertices();
    const ElementId id = view_.document()->selection().primary();
    const editor::PickView camera = view_.view(size);
    const std::vector<Vec3>& points = editor::entity_points(*e);
    std::size_t best = kNone;
    float best_distance = reach();
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (const auto p = editor::project(camera, points[i])) {
            const float d = std::hypot(p->x - at.x, p->y - at.y);
            if (d < best_distance) {
                best = i;
                best_distance = d;
            }
        }
    }
    if (best != kNone) {
        const auto found = std::find(vertices_.begin(), vertices_.end(), best);
        if (toggle) {
            if (found != vertices_.end()) {
                vertices_.erase(found);
            } else {
                vertices_.push_back(best);
            }
        } else {
            vertices_ = {best};
        }
        return true;
    }
    if (!insert || points.size() < 2) {
        return false;
    }
    const bool closed = info->shape == editor::EntityShape::Polygon;
    std::size_t edge = kNone;
    best_distance = reach();
    for (std::size_t i = 0; i + (closed ? 0 : 1) < points.size(); ++i) {
        const auto a = editor::project(camera, points[i]);
        const auto b = editor::project(camera, points[(i + 1) % points.size()]);
        if (!a || !b) {
            continue;
        }
        const float d = segment_distance(at, *a, *b);
        if (d < best_distance) {
            edge = i;
            best_distance = d;
        }
    }
    const auto ground = edge == kNone ? std::nullopt : ground_point(at, size, false);
    if (!ground) {
        return false;
    }
    const std::size_t index = edge + 1;
    edit_.edit_entities({id}, [&](MapEntity& entity) { editor::insert_point(entity, index, *ground); },
                        "Add point");
    vertices_ = {index};
    view_.sync();
    return true;
}

bool AreaTool::delete_vertices() {
    sync_vertices();
    if (vertices_.empty()) {
        return false;
    }
    const std::vector<std::size_t> indexes = vertices_;
    const bool done = edit_.edit_entities(
        {vertices_of_}, [&](MapEntity& e) { editor::remove_points(e, indexes); },
        indexes.size() == 1 ? "Delete point" : "Delete points");
    vertices_.clear();
    view_.sync();
    return done; // false: it has no points to spare, so the whole element goes
}

bool AreaTool::reverse_primary() {
    const ElementId id = view_.document()->selection().primary();
    if (!primary()) {
        return false;
    }
    vertices_.clear();
    const bool done = edit_.edit_entities({id}, [](MapEntity& e) { editor::reverse_points(e); }, "Reverse");
    view_.sync();
    return done;
}

// --- G -----------------------------------------------------------------------------------------

bool AreaTool::can_grab() const {
    if (grab_ || drawing_) {
        return false;
    }
    return has_vertices() ||
           ((!edit_.selected_entities().empty() || !edit_.selected_header().empty()) && edit_.movable().empty());
}

void AreaTool::begin_grab(Vec2 mouse, Vec2 size) {
    if (!can_grab()) {
        return;
    }
    size_ = size;
    const auto start = view_.terrain_at(mouse, size);
    if (!start) {
        return;
    }
    const editor::MapDocument& d = *view_.document();
    Grab g;
    g.start = *start;
    g.gesture = edit_.new_gesture();
    if (has_vertices()) {
        g.ids = {vertices_of_};
        g.vertices = vertices_;
    } else {
        g.ids = edit_.selected_entities();
        if (g.ids.empty()) { // only the header's parts: entry points, exits, cameras
            g.header_ids = edit_.selected_header();
            g.header_original = d.header();
        }
    }
    for (const ElementId id : g.ids) {
        g.originals.push_back(*d.map_entity(id));
    }
    grab_ = std::move(g);
}

void AreaTool::grab_frame(Vec2 mouse, Vec2 size, bool confirm, bool cancel_click, bool invert_snap) {
    if (!grab_) {
        return;
    }
    size_ = size;
    if (cancel_click) {
        end_grab(false);
        return;
    }
    Grab& g = *grab_;
    if (const auto at = ground_point(mouse, size, invert_snap)) {
        g.delta = {at->x - g.start.x, at->y - g.start.y, 0};
        const bool follow = settings_.follow;
        // Water keeps its level: it does not follow the ground it lies over.
        const auto place = [&](Vec3& p, bool level = false) {
            const float below = view_.terrain_height(p.x, p.y).value_or(p.z);
            p.x += g.delta.x;
            p.y += g.delta.y;
            // On the ground it was above, or where it was.
            p.z = follow && !level ? view_.terrain_height(p.x, p.y).value_or(p.z) + (p.z - below) : p.z;
        };
        std::size_t k = 0;
        bool moved = false;
        if (!g.header_ids.empty()) {
            moved = edit_.edit_header(
                [&](editor::HeaderState& h) {
                    h = g.header_original;
                    for (const ElementId id : g.header_ids) {
                        const editor::MapElement* e = view_.document()->find(id);
                        if (!e) {
                            continue;
                        }
                        if (e->layer == editor::MapLayer::EntryPoints && e->index < h.entry_points.size()) {
                            place(h.entry_points[e->index].position);
                        } else if (e->layer == editor::MapLayer::Cameras) {
                            // A camera keeps its height above the sea, not the ground.
                            model::MapCameraView* c = e->index < h.cameras.size() ? &h.cameras[e->index]
                                                      : h.start                  ? &*h.start
                                                                                  : nullptr;
                            if (c) {
                                c->position.x += g.delta.x;
                                c->position.y += g.delta.y;
                            }
                        }
                    }
                },
                "Move", g.gesture);
        }
        moved = moved || edit_.edit_entities(
            g.ids,
            [&](MapEntity& e) {
                e = g.originals[k++];
                const bool level = e.kind == model::MapEntityKind::Liquid;
                if (g.vertices.empty()) {
                    for (Vec3& p : editor::entity_points(e)) {
                        place(p, level);
                    }
                    if (e.waiting) {
                        place(e.waiting->centre);
                    }
                } else {
                    std::vector<Vec3>& points = editor::entity_points(e);
                    for (const std::size_t i : g.vertices) {
                        if (i < points.size()) {
                            place(points[i], level);
                        }
                    }
                }
            },
            g.vertices.empty() ? "Move" : "Move points", g.gesture);
        g.pushed = g.pushed || moved;
        view_.sync();
    }
    if (confirm) {
        end_grab(true);
    }
}

void AreaTool::end_grab(bool keep) {
    if (!grab_) {
        return;
    }
    edit_.history().seal();
    if (!keep && grab_->pushed && edit_.history().undo()) {
        edit_.history().discard_redo();
    }
    grab_.reset();
    view_.sync();
}

// --- What is shown -----------------------------------------------------------------------------

std::string AreaTool::hint() const {
    if (drawing_ && drawing_->header) {
        return "Placing an entry, exit or camera · Click: place · Shift+click: the last one · Esc: stop";
    }
    if (drawing_) {
        const editor::EntityKindInfo* info = editor::entity_info(drawing_->kind);
        const std::string name = info ? info->name : "shape";
        if (info && info->shape == editor::EntityShape::Point) {
            return "Placing " + name + " · Click: place · Shift+click: the last one · Esc: stop";
        }
        const bool area = info && info->shape == editor::EntityShape::Polygon;
        return "Drawing " + name + " · click: add a point · Enter" +
               (area ? " or the first point: close" : ": finish") + " or right click · Backspace: take one back · Esc: cancel";
    }
    if (grab_) {
        return std::string(grab_->vertices.empty() ? "Moving" : "Moving points") +
               " · click or Enter: confirm · Esc: cancel · Ctrl: snap the other way";
    }
    return {};
}

void AreaTool::draw(ImDrawList& draw, Vec2 from, Vec2 size) const {
    const editor::PickView camera = view_.view(size);
    const auto screen = [&](Vec3 p) -> std::optional<ImVec2> {
        const auto s = editor::project(camera, p);
        return s ? std::optional<ImVec2>(ImVec2(from.x + s->x, from.y + s->y)) : std::nullopt;
    };
    const float half = 3.5f * ImGui::GetFontSize() / 16;
    const ImU32 line = IM_COL32(255, 255, 255, 230), shade = IM_COL32(0, 0, 0, 200),
                chosen = IM_COL32(255, 170, 40, 255);

    // The points of the selected element, to pick and move.
    if (!drawing_) {
        const editor::MapDocument& d = *view_.document();
        const ElementId id = d.selection().primary();
        const MapEntity* e = d.map_entity(id);
        const editor::EntityKindInfo* info = e ? info_of(*e) : nullptr;
        if (e && info && info->shape != editor::EntityShape::Point) {
            const std::vector<Vec3>& points = editor::entity_points(*e);
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto p = screen(points[i]);
                if (!p) {
                    continue;
                }
                const bool picked = id == vertices_of_ && std::find(vertices_.begin(), vertices_.end(), i) != vertices_.end();
                const float r = i == 0 ? half * 1.4f : half;
                draw.AddRectFilled(ImVec2(p->x - r - 1, p->y - r - 1), ImVec2(p->x + r + 1, p->y + r + 1), shade);
                draw.AddRectFilled(ImVec2(p->x - r, p->y - r), ImVec2(p->x + r, p->y + r), picked ? chosen : line);
            }
        }
        return;
    }

    // A shape being drawn: its points, the line to the pointer, and the first point to close on.
    const Drawing& g = *drawing_;
    std::vector<Vec3> through = g.points;
    if (g.cursor) {
        through.push_back(*g.cursor);
    }
    std::vector<std::pair<Vec2, Vec2>> segments;
    editor::screen_segments(camera, through, false, segments);
    for (const auto& [a, b] : segments) {
        draw.AddLine(ImVec2(from.x + a.x, from.y + a.y), ImVec2(from.x + b.x, from.y + b.y), chosen, 2);
    }
    const editor::EntityKindInfo* info = editor::entity_info(g.kind);
    if (info && info->shape == editor::EntityShape::Polygon && g.points.size() >= 2 && g.cursor) {
        // The side that closing would add, dimmer.
        const std::vector<Vec3> closing{*g.cursor, g.points[0]};
        editor::screen_segments(camera, closing, false, segments);
        for (const auto& [a, b] : segments) {
            draw.AddLine(ImVec2(from.x + a.x, from.y + a.y), ImVec2(from.x + b.x, from.y + b.y),
                         IM_COL32(255, 170, 40, 110), 1);
        }
    }
    for (std::size_t i = 0; i < g.points.size(); ++i) {
        if (const auto p = screen(g.points[i])) {
            const float r = i == 0 ? half * 1.6f : half;
            draw.AddRectFilled(ImVec2(p->x - r - 1, p->y - r - 1), ImVec2(p->x + r + 1, p->y + r + 1), shade);
            draw.AddRectFilled(ImVec2(p->x - r, p->y - r), ImVec2(p->x + r, p->y + r), i == 0 ? chosen : line);
        }
    }
    if (g.cursor) {
        if (const auto p = screen(*g.cursor)) {
            draw.AddCircle(*p, half * 1.5f, chosen, 16, 2);
        }
    }
}

} // namespace oe::editor_app

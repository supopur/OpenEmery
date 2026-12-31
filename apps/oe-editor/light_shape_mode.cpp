// Edit mode of the light editor (docs/editor.md "Edit mode"): the corners of a light's polygons and
// ground glow, picked, moved and extruded as in Blender. What the operations do to the corners is
// oe/editor/light_shapes.hpp.

#include "light_tools.hpp"

#include "light_widgets.hpp"
#include "ui_script.hpp"

#include "oe/render/math.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::editor_app {
namespace {

using editor::kGlowShape;
using render::operator+;
using render::operator-;
using render::operator*;

constexpr ImU32 kSelected = IM_COL32(255, 210, 40, 255);
constexpr float kDrag = 4; // pixels before a press is a drag

bool apart(Vec2 a, Vec2 b) {
    return std::abs(a.x - b.x) > kDrag || std::abs(a.y - b.y) > kDrag;
}

float scaled(float pixels) {
    return pixels * ImGui::GetFontSize() / 16;
}

// Where the ray meets the plane; none for one seen from its edge or behind the camera.
std::optional<Vec3> on_plane(const editor::Ray& ray, Vec3 point, Vec3 normal) {
    const float along = render::dot(ray.direction, normal);
    if (std::abs(along) < 0.05f) {
        return std::nullopt;
    }
    const float t = render::dot(point - ray.origin, normal) / along;
    return t > 0 ? std::optional(ray.origin + ray.direction * t) : std::nullopt;
}

} // namespace

// --- Whose shapes ------------------------------------------------------------------------------

LightTools::Pick LightTools::shape_owner() const {
    if (vehicle_ || selection_.size() != 1 || !(selection_.front() == picked_)) {
        return {};
    }
    const bool there = (picked_.kind == Kind::Light && light_index(picked_.name)) ||
                       (picked_.kind == Kind::Lamp && picked_.at < lamps().size() &&
                        lamps()[picked_.at].id == picked_.lamp);
    return there ? picked_ : Pick{};
}

editor::LightShapes LightTools::shapes_of(const Pick& owner) const {
    if (owner.kind == Kind::Light) {
        const auto i = light_index(owner.name);
        return i ? edit_->light_shapes(*i) : editor::LightShapes{};
    }
    if (owner.kind == Kind::Lamp && owner.at < lamps().size() && lamps()[owner.at].id == owner.lamp) {
        return edit_->lamp_shapes(owner.at);
    }
    return {};
}

bool LightTools::set_shapes(const editor::LightShapes& next, const char* label, std::uint64_t gesture) {
    if (editing_.kind == Kind::Light) {
        const auto i = light_index(editing_.name);
        return i && edit_->set_light_shapes(*i, next, label, gesture);
    }
    return editing_.kind == Kind::Lamp && edit_->set_lamp_shapes(editing_.at, next, label, gesture);
}

void LightTools::enter_shapes(const Pick& owner) {
    if (owner.kind == Kind::None || editing_ == owner) {
        return;
    }
    editing_ = owner;
    points_on_.clear();
    press_.reset();
    press_hit_.reset();
    shape_hover_.reset();
    own_color_ = false;
    placing_ = Placing::None;
}

void LightTools::leave_shapes() {
    editing_ = {};
    points_on_.clear();
    press_.reset();
    press_hit_.reset();
    shape_hover_.reset();
    own_color_ = false;
}

Mat3 LightTools::motion_axes() const {
    if (!editing() || !shape_local_ || points_on_.empty()) {
        return {};
    }
    return editor::shape_axes(shapes(), points_on_.front().shape);
}

// --- Operations --------------------------------------------------------------------------------

void LightTools::grab_made(const editor::LightShapes& next, const editor::ShapePoints& made, const char* label,
                           bool in_plane) {
    points_before_ = points_on_;
    history().seal();
    history().begin(label);
    set_shapes(next, label);
    points_on_ = made;
    const auto at = pivot();
    if (!at || !begin_motion()) {
        history().end();
        return;
    }
    if (in_plane) {
        axes_ = editor::shape_axes(next, made.front().shape);
    }
    duplicating_ = true;
    const bool hovered = mouse_.x >= 0 && mouse_.y >= 0 && mouse_.x < size_.x && mouse_.y < size_.y;
    modal_.emplace(editor::ModalKind::Grab, *at, axes_, hovered ? mouse_ : Vec2{size_.x / 2, size_.y / 2});
    modal_->set_units_per_metre(model::kUnitsPerMetre);
    if (in_plane) {
        modal_->constrain(2, true);
    }
    motion_ = {};
}

void LightTools::extrude_shapes() {
    editor::LightShapes next = shapes();
    const editor::ShapePoints made = editor::extrude(next, points_on_);
    if (made.empty()) {
        log_.add("extrude needs a corner or an edge of a polygon, not all of it");
        return;
    }
    grab_made(next, made, "Extrude", true);
}

void LightTools::duplicate_shapes(bool grab) {
    editor::LightShapes next = shapes();
    const auto copies = editor::copy_polygons(next, points_on_);
    if (copies.empty()) {
        log_.add("select three corners or more of a polygon to duplicate it");
        return;
    }
    const editor::ShapePoints made = editor::paste_polygons(next, copies);
    if (made.empty()) {
        log_.add("a light holds no more than 16 polygons");
    } else if (grab) {
        grab_made(next, made, "Duplicate polygons", false);
    } else {
        // Beside the old one, along the shape.
        const Vec3 aside = editor::object_axis(editor::shape_axes(next, made.front().shape), 0) * 10.0f;
        editor::move_points(next, made, [&](Vec3 p) { return p + aside; });
        if (set_shapes(next, "Duplicate polygons")) {
            points_on_ = made;
        }
    }
}

void LightTools::delete_shapes() {
    editor::LightShapes next = shapes();
    bool glow_kept = false;
    editor::delete_points(next, points_on_, &glow_kept);
    if (glow_kept) {
        log_.add("the ground glow always has four corners: select all of them to delete it");
    }
    if (set_shapes(next, "Delete corners")) {
        points_on_.clear();
    }
}

void LightTools::project_shapes() {
    const editor::PickView view = view_.view(size_);
    editor::LightShapes next = shapes();
    std::size_t missed = 0;
    editor::move_points(next, points_on_, [&](Vec3 p) {
        const auto at = editor::project(view, p);
        const auto hit = at ? view_.model_hit(*at, size_) : std::nullopt;
        if (!hit) {
            ++missed;
            return p;
        }
        return *hit - editor::view_ray(view, *at).direction; // a little out of the surface
    });
    set_shapes(next, "Drop to surface");
    if (missed != 0) {
        log_.add(std::to_string(missed) + " corners are not in front of the model as seen from here");
    }
}

bool LightTools::shape_action(Action action) {
    editor::LightShapes next;
    switch (action) {
    case Action::Undo:
    case Action::Redo:
    case Action::FrameSelection:
    case Action::ModalGrab:
    case Action::ModalRotate:
    case Action::ModalScale:
    case Action::ToolSelect:
    case Action::ToolMove:
    case Action::ToolScale:
        return false; // as outside edit mode, on the corners
    case Action::EditShapes:
        leave_shapes();
        return true;
    case Action::Deselect:
        if (points_on_.empty()) {
            leave_shapes();
        }
        points_on_.clear();
        return true;
    case Action::SelectAll:
        points_on_ = editor::all_points(shapes());
        return true;
    case Action::Lock: // Blender's L: the whole polygon under the pointer, added
        if (shape_hover_) {
            editor::add_points(points_on_, editor::points_of(shapes(), shape_hover_->shape));
        }
        return true;
    case Action::LocalSpace:
        shape_local_ = !shape_local_;
        return true;
    default:
        break;
    }
    if (action == Action::Paste) {
        next = shapes();
        const editor::ShapePoints made = editor::paste_polygons(next, clip_->polygons);
        if (made.empty()) {
            if (!clip_->polygons.empty()) {
                log_.add("a light holds no more than 16 polygons");
            }
        } else if (set_shapes(next, "Paste polygons")) {
            points_on_ = made;
        }
        return true;
    }
    if (points_on_.empty()) { // nothing below has anything to do; not the light's own either
        return true;
    }
    switch (action) {
    case Action::ToolRotate:
    case Action::Extrude:
        extrude_shapes();
        break;
    case Action::DuplicateGrab:
        duplicate_shapes(true);
        break;
    case Action::Duplicate:
        duplicate_shapes(false);
        break;
    case Action::Delete:
        delete_shapes();
        break;
    case Action::DropToSurface:
        project_shapes();
        break;
    case Action::Copy:
    case Action::Cut: {
        auto copied = editor::copy_polygons(shapes(), points_on_);
        if (copied.empty()) {
            log_.add("select three corners or more of a polygon to copy it");
            break;
        }
        clip_->polygons = std::move(copied);
        if (action == Action::Cut) {
            delete_shapes();
        }
        break;
    }
    case Action::Mirror: {
        next = shapes();
        const editor::ShapePoints made =
            editor::paste_polygons(next, editor::mirrored(editor::copy_polygons(next, points_on_)));
        if (made.empty()) {
            log_.add("select a polygon to mirror it");
        } else if (set_shapes(next, "Mirror polygons")) {
            points_on_ = made;
        }
        break;
    }
    case Action::Subdivide: {
        next = shapes();
        const editor::ShapePoints after = editor::subdivide(next, points_on_);
        if (set_shapes(next, "Subdivide")) {
            points_on_ = after;
        }
        break;
    }
    case Action::Flatten:
        next = shapes();
        editor::flatten(next, points_on_);
        set_shapes(next, "Flatten");
        break;
    default:
        break;
    }
    return true;
}

bool LightTools::can_shape(Action action) const {
    switch (action) {
    case Action::Paste:
        return !clip_->polygons.empty();
    case Action::Hide:
    case Action::UnhideAll:
        return false;
    case Action::ModalGrab:
    case Action::ModalRotate:
    case Action::ModalScale:
    case Action::Cut:
    case Action::Copy:
    case Action::Duplicate:
    case Action::DuplicateGrab:
    case Action::Mirror:
    case Action::Delete:
    case Action::Flatten:
    case Action::DropToSurface:
        return !points_on_.empty();
    case Action::Extrude:
    case Action::Subdivide: // the glow always has four corners
        return !points_on_.empty() && points_on_.back().shape != kGlowShape;
    default:
        return true;
    }
}

void LightTools::shape_menu() {
    if (!ImGui::BeginPopup("shape_menu")) {
        return;
    }
    const auto item = [&](const char* label, Action action, const char* mark, const char* key = nullptr) {
        const std::string text = key ? key : key_text(binding(action).chord);
        if (ImGui::MenuItem(label, text.c_str(), false, can(action))) {
            run(action);
        }
        ui_mark(mark);
    };
    item("Extrude", Action::Extrude, "shape_menu.extrude", "E");
    item("Subdivide", Action::Subdivide, "shape_menu.subdivide");
    item("Flatten", Action::Flatten, "shape_menu.flatten");
    item("Drop to surface", Action::DropToSurface, "shape_menu.project");
    ImGui::Separator();
    item("Duplicate", Action::DuplicateGrab, "shape_menu.duplicate");
    item("Mirror", Action::Mirror, "shape_menu.mirror");
    item("Copy", Action::Copy, "shape_menu.copy");
    item("Paste", Action::Paste, "shape_menu.paste");
    ImGui::Separator();
    item("Delete", Action::Delete, "shape_menu.delete");
    item("Done", Action::EditShapes, "shape_menu.done");
    ImGui::EndPopup();
}

// --- The pointer -------------------------------------------------------------------------------

void LightTools::shape_viewport(const editor::PickView& view, bool hovered, bool pressed, bool right_clicked) {
    const ImGuiIO& io = ImGui::GetIO();
    const editor::LightShapes all = shapes();
    const float reach = scaled(9);
    const bool down = io.MouseDown[ImGuiMouseButton_Left];
    const auto under = [&] { return editor::pick_shape(view, all, mouse_, reach); };
    shape_hover_ = hovered && !down && handles_ ? under() : std::nullopt;

    if (right_clicked) {
        if (const auto hit = under()) {
            const editor::ShapePoints on = hit->points(all);
            if (!std::all_of(on.begin(), on.end(), [&](auto p) { return editor::has_point(points_on_, p); })) {
                points_on_ = on;
            }
        }
        ImGui::OpenPopup("shape_menu");
        return;
    }
    if (pressed) {
        owns_left_ = true;
        press_ = mouse_;
        press_hit_ = under();
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && press_hit_) {
            const editor::ShapeHit hit = *press_hit_;
            if (hit.kind == editor::ShapeHit::Kind::Edge && hit.shape != kGlowShape) { // a corner there
                editor::LightShapes next = all;
                const auto made = editor::insert_point(next, {hit.shape, hit.point}, hit.place);
                if (made && set_shapes(next, "Add corner")) {
                    points_on_ = {*made};
                }
                press_.reset();
            } else if (hit.kind == editor::ShapeHit::Kind::Face) {
                points_on_ = editor::points_of(all, hit.shape);
                press_.reset();
            }
        }
        return;
    }
    if (!press_) {
        return;
    }
    const Vec2 began = *press_;
    if (down) {
        if (box_ || !apart(began, mouse_)) {
            return;
        }
        const editor::ShapePoints on = press_hit_ ? press_hit_->points(all) : editor::ShapePoints{};
        const bool held =
            !on.empty() && std::all_of(on.begin(), on.end(), [&](auto p) { return editor::has_point(points_on_, p); });
        if (on.empty() || (press_hit_->kind == editor::ShapeHit::Kind::Face && !held)) {
            box_ = began;
            return;
        }
        // Dragged: it moves at once, on its polygon's plane, or across the screen if that is seen
        // from its edge.
        if (!held && !io.KeyShift) {
            points_on_.clear();
        }
        editor::add_points(points_on_, on);
        const int shape = press_hit_->shape;
        press_.reset();
        const auto at = pivot();
        if (!at || !begin_motion()) {
            return;
        }
        const auto normal = editor::shape_normal(all, shape);
        const bool flat =
            normal && std::abs(render::dot(*normal, editor::view_ray(view, began).direction)) > 0.25f;
        if (flat) {
            axes_ = editor::shape_axes(all, shape);
        }
        duplicating_ = false;
        release_confirms_ = true;
        motion_ = {};
        modal_.emplace(editor::ModalKind::Grab, *at, axes_, began);
        modal_->set_units_per_metre(model::kUnitsPerMetre);
        if (flat) {
            modal_->constrain(2, true);
        }
        return;
    }
    // Released.
    press_.reset();
    own_color_ = false;
    if (box_) {
        box_.reset();
        const editor::ShapePoints in = editor::points_in_box(view, all, began, mouse_);
        if (io.KeyCtrl) {
            editor::remove_points(points_on_, in);
        } else {
            if (!io.KeyShift) {
                points_on_.clear();
            }
            editor::add_points(points_on_, in);
        }
        return;
    }
    if (!press_hit_) {
        if (!io.KeyShift && !io.KeyCtrl) {
            points_on_.clear();
        }
        return;
    }
    const editor::ShapePoints on = press_hit_->points(all);
    if (!io.KeyShift && !io.KeyCtrl) {
        points_on_ = on;
    } else if (std::all_of(on.begin(), on.end(), [&](auto p) { return editor::has_point(points_on_, p); })) {
        editor::remove_points(points_on_, on);
    } else {
        editor::add_points(points_on_, on);
    }
}

void LightTools::start_polygon(const Pick& owner) {
    if (owner.kind == Kind::None) {
        return;
    }
    placing_ = Placing::Polygon;
    points_.clear();
    rect_from_.reset();
    points_owner_ = owner;
}

void LightTools::place_polygon(const editor::PickView& view, bool pressed, bool clicked) {
    const ImGuiIO& io = ImGui::GetIO();
    // A little out of the surface, towards the camera.
    const auto surface = [&](Vec2 at) {
        const auto hit = view_.model_hit(at, size_);
        return hit ? std::optional(*hit - editor::view_ray(view, at).direction) : std::nullopt;
    };
    if (pressed) {
        owns_left_ = true;
        rect_from_ = points_.empty() ? surface(mouse_) : std::nullopt;
        if (rect_from_) {
            // The way the surface faces there: of the four corners around the pointer the flattest,
            // which does not reach over an edge of the model.
            const Vec3 toward = editor::view_ray(view, mouse_).direction;
            rect_normal_ = toward * -1.0f;
            float best = 1e30f;
            for (const float x : {-3.0f, 3.0f}) {
                for (const float y : {-3.0f, 3.0f}) {
                    const auto a = surface({mouse_.x + x, mouse_.y}), b = surface({mouse_.x, mouse_.y + y});
                    if (!a || !b) {
                        continue;
                    }
                    const Vec3 u = *a - *rect_from_, v = *b - *rect_from_;
                    const Vec3 n = render::cross(u, v);
                    const float size = render::length(u) + render::length(v);
                    if (size < best && render::length(n) > 1e-6f) {
                        best = size;
                        rect_normal_ = render::normalize(n);
                    }
                }
            }
            if (render::dot(rect_normal_, toward) > 0) {
                rect_normal_ = rect_normal_ * -1.0f;
            }
        }
        return;
    }
    if (io.MouseDown[ImGuiMouseButton_Left]) {
        return;
    }
    const auto from = std::exchange(rect_from_, std::nullopt);
    if (clicked) {
        if (points_.size() >= 3) {
            const auto first = editor::project(view, points_.front());
            if (first && std::hypot(first->x - mouse_.x, first->y - mouse_.y) < scaled(10)) {
                finish_polygon();
                return;
            }
        }
        if (const auto at = surface(mouse_)) {
            points_.push_back(*at);
            if (points_.size() >= model::kMaxPolygonPoints) {
                finish_polygon();
            }
        }
    } else if (from) {
        if (const auto to = on_plane(editor::view_ray(view, mouse_), *from, rect_normal_)) {
            points_ = editor::plane_rectangle(*from, *to, rect_normal_);
            if (!points_.empty()) {
                finish_polygon();
            }
        }
    }
}

// --- The picture -------------------------------------------------------------------------------

void LightTools::draw_shapes(ImDrawList& draw, Vec2 from, const editor::PickView& view) {
    const auto point = [&](Vec2 p) { return ImVec2(from.x + p.x, from.y + p.y); };
    std::vector<std::pair<Vec2, Vec2>> segments;
    const auto line = [&](std::vector<Vec3> points, bool closed, ImU32 color, float width) {
        editor::screen_segments(view, points, closed, segments);
        for (const auto& [a, b] : segments) {
            draw.AddLine(point(a), point(b), color, width);
        }
    };
    const auto corner = [&](Vec3 at, float half, ImU32 color) {
        const auto p = editor::project(view, at);
        if (p) {
            const ImVec2 c = point(*p);
            draw.AddRectFilled(ImVec2(c.x - half - 1, c.y - half - 1), ImVec2(c.x + half + 1, c.y + half + 1),
                               IM_COL32(20, 20, 20, 220));
            draw.AddRectFilled(ImVec2(c.x - half, c.y - half), ImVec2(c.x + half, c.y + half), color);
        }
        return p;
    };

    const Pick owner = editing() ? editing_ : shape_owner();
    if (owner.kind != Kind::None) {
        const editor::LightShapes all = shapes_of(owner);
        const std::vector<int> whole = editor::whole_shapes(all, points_on_);
        const auto shape = [&](int number, model::Color8 c) {
            const std::size_t count = editor::shape_size(all, number);
            std::vector<Vec3> points;
            for (std::size_t i = 0; i < count; ++i) {
                points.push_back(*editor::shape_point(all, {number, static_cast<int>(i)}));
            }
            if (!editing()) {
                line(points, true, IM_COL32(c.r, c.g, c.b, 150), 1.0f);
                return;
            }
            const bool on = std::find(whole.begin(), whole.end(), number) != whole.end();
            const bool over = shape_hover_ && shape_hover_->shape == number &&
                              shape_hover_->kind == editor::ShapeHit::Kind::Face;
            if (on || over) {
                std::vector<ImVec2> outline;
                for (const Vec3& p : points) {
                    if (const auto at = editor::project(view, p)) {
                        outline.push_back(point(*at));
                    }
                }
                if (outline.size() == points.size() && outline.size() >= 3) {
                    draw.AddConcavePolyFilled(outline.data(), static_cast<int>(outline.size()),
                                              on ? IM_COL32(255, 210, 40, 45) : IM_COL32(255, 255, 255, 28));
                }
            }
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t next = (i + 1) % count;
                const int a = static_cast<int>(i), b = static_cast<int>(next);
                const bool picked =
                    editor::has_point(points_on_, {number, a}) && editor::has_point(points_on_, {number, b});
                const bool hover = shape_hover_ && shape_hover_->shape == number && shape_hover_->point == a &&
                                   shape_hover_->kind == editor::ShapeHit::Kind::Edge;
                line({points[i], points[next]}, false,
                     picked  ? kSelected
                     : hover ? IM_COL32(255, 255, 255, 255)
                             : IM_COL32(225, 225, 225, 190),
                     picked || hover ? 2.5f : 1.5f);
            }
            for (std::size_t i = 0; i < count; ++i) {
                const editor::ShapePoint p{number, static_cast<int>(i)};
                const bool hover = shape_hover_ && shape_hover_->shape == number &&
                                   shape_hover_->point == p.point &&
                                   shape_hover_->kind == editor::ShapeHit::Kind::Point;
                const auto at = corner(points[i], scaled(hover ? 4.5f : 3.0f),
                                       editor::has_point(points_on_, p) ? kSelected : IM_COL32(245, 245, 245, 255));
                if (at) {
                    ui_mark_at("corner." + (number == kGlowShape ? "glow" : std::to_string(number)) + "." +
                                   std::to_string(i),
                               from.x + at->x, from.y + at->y);
                }
            }
        };
        if (all.glow) {
            shape(kGlowShape, all.glow->color);
        }
        for (std::size_t p = 0; p < all.polygons.size(); ++p) {
            shape(static_cast<int>(p), all.polygons[p].color);
        }
    }

    if (placing_ != Placing::Polygon) {
        return;
    }
    if (rect_from_) {
        if (apart({0, 0}, {std::sqrt(ImGui::GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Left]), 0})) {
            if (const auto to = on_plane(editor::view_ray(view, mouse_), *rect_from_, rect_normal_)) {
                line(editor::plane_rectangle(*rect_from_, *to, rect_normal_), true, kSelected, 2);
            }
        }
        return;
    }
    if (points_.empty()) {
        return;
    }
    line(points_, false, kSelected, 2);
    const auto first = editor::project(view, points_.front()), last = editor::project(view, points_.back());
    const bool closes = points_.size() >= 3 && first &&
                        std::hypot(first->x - mouse_.x, first->y - mouse_.y) < scaled(10);
    if (last) { // to where the next corner will be
        draw.AddLine(point(*last), closes ? point(*first) : point(mouse_), IM_COL32(255, 210, 40, 170), 1.5f);
    }
    for (std::size_t i = 0; i < points_.size(); ++i) {
        corner(points_[i], scaled(i == 0 && closes ? 5.0f : 3.0f), kSelected);
    }
}

// --- The inspector -----------------------------------------------------------------------------

void LightTools::shape_rows(const Pick& owner) {
    const editor::LightShapes all = shapes_of(owner);
    ImGui::PushID("shapes");
    ImGui::SeparatorText("Polygons");
    const std::vector<int> touched = editor::touched_shapes(points_on_);
    const auto row = [&](int number, const std::string& name, model::Color8 color, const std::string& mark) {
        ImGui::PushID(number);
        color_swatch(color);
        const bool on = editing() && std::find(touched.begin(), touched.end(), number) != touched.end();
        const float width = ImGui::GetContentRegionAvail().x - remove_button_width();
        const editor::ShapePoints points = editor::points_of(all, number);
        if (ImGui::Selectable(name.c_str(), on, ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(std::max(1.0f, width), 0))) {
            enter_shapes(owner);
            const ImGuiIO& io = ImGui::GetIO();
            const auto whole = editor::whole_shapes(all, points_on_);
            if (!io.KeyShift && !io.KeyCtrl) {
                points_on_ = points;
            } else if (std::find(whole.begin(), whole.end(), number) != whole.end()) {
                editor::remove_points(points_on_, points);
            } else {
                editor::add_points(points_on_, points);
            }
            own_color_ = false;
        }
        ui_mark(mark);
        const bool remove = remove_button("Delete");
        ui_mark("delete." + mark);
        ImGui::PopID();
        if (remove) {
            enter_shapes(owner);
            editor::LightShapes next = all;
            editor::delete_points(next, points);
            set_shapes(next, number == kGlowShape ? "Delete glow" : "Delete polygon");
            points_on_.clear();
        }
        return remove;
    };
    for (std::size_t p = 0; p < all.polygons.size(); ++p) {
        if (row(static_cast<int>(p),
                "Polygon " + std::to_string(p + 1) + "  (" + std::to_string(all.polygons[p].points.size()) + ")",
                all.polygons[p].color, "light.polygon." + std::to_string(p))) {
            ImGui::PopID();
            return;
        }
    }
    if (all.glow && row(kGlowShape, "Ground glow", all.glow->color, "light.quad")) {
        ImGui::PopID();
        return;
    }
    const bool any = !all.polygons.empty() || all.glow;
    if (any && !editing()) {
        if (wide_button("Edit shapes", nullptr, "light.edit_shapes")) {
            enter_shapes(owner);
        }
    }
    if (all.glow) {
        if (wide_button("Add polygon", nullptr, "light.add_polygon")) {
            start_polygon(owner);
        }
    } else {
        const int pressed = button_row(
            {{"Add polygon", nullptr, "light.add_polygon"}, {"Add glow", nullptr, "light.add_quad"}});
        if (pressed == 0) {
            start_polygon(owner);
        } else if (pressed == 1) {
            add_glow(owner);
        }
    }
    ImGui::PopID();
}

void LightTools::shape_fields() {
    const Pick owner = editing_;
    ImGui::TextUnformatted(owner.kind == Kind::Light ? owner.name.c_str()
                                                     : ("Lamp " + std::to_string(owner.lamp)).c_str());
    help("Edit mode, as in Blender. Click a corner, edge or face; Shift adds; drag from empty space for a "
         "box. Drag a corner or edge to move it. G, R, S: move, turn, scale. E: extrude. X: delete. A: all. "
         "L: the polygon under the pointer. Double click an edge: a new corner. Shift+S: onto the model. "
         "Tab: done.");
    if (wide_button("Done", nullptr, "shapes.done")) {
        leave_shapes();
        return;
    }
    shape_rows(owner);
    if (!editing() || points_on_.empty()) {
        return;
    }

    editor::LightShapes next = shapes();
    editor::prune_points(next, points_on_);
    const auto middle = editor::middle_of(next, points_on_);
    if (!middle) {
        return;
    }
    ImGui::SeparatorText((std::to_string(points_on_.size()) + " corners").c_str());
    Vec3 position = *middle;
    if (position_field(position)) {
        set_position(position, field_gesture());
        return;
    }
    ui_mark("shapes.position");
    const int pressed = button_row({{"Extrude", nullptr, "shapes.extrude", can(Action::Extrude)},
                                    {"Subdivide", nullptr, "shapes.subdivide", can(Action::Subdivide)},
                                    {"Flatten", nullptr, "shapes.flatten"},
                                    {"To surface", nullptr, "shapes.project"},
                                    {"Duplicate", nullptr, "shapes.duplicate"},
                                    {"Mirror", nullptr, "shapes.mirror"},
                                    {"Delete", nullptr, "shapes.delete", true, true}});
    if (pressed >= 0) {
        constexpr Action kActions[] = {Action::Extrude,       Action::Subdivide, Action::Flatten,
                                       Action::DropToSurface, Action::Duplicate, Action::Mirror,
                                       Action::Delete};
        placing_ = Placing::None;
        points_.clear();
        run(kActions[pressed]);
        return;
    }

    // How they look: of every polygon with a selected corner.
    const auto light = owner.kind == Kind::Light ? light_index(owner.name) : std::nullopt;
    const std::optional<model::Color8> base = light ? setup().lights[*light].color : std::nullopt;
    const auto with_rgb = [](model::Color8 c, model::Color8 rgb) { return model::Color8{rgb.r, rgb.g, rgb.b, c.a}; };
    bool changed = false;
    // One colour for the light and its shapes, unless one is given its own.
    const auto colour = [&](const std::vector<model::Color8*>& colors) {
        bool same = base.has_value();
        for (const model::Color8* c : colors) {
            same = same && editor::same_rgb(*c, *base);
        }
        if (base) {
            bool own = own_color_ || !same;
            if (ImGui::Checkbox(prop("Own colour"), &own)) {
                own_color_ = own;
                if (!own) {
                    for (model::Color8* c : colors) {
                        *c = with_rgb(*c, *base);
                    }
                    changed = true;
                }
            }
            ui_mark("shapes.own_color");
            if (!own) {
                return;
            }
        }
        model::Color8 c = *colors.front();
        if (color_field("Shape colour", c)) {
            for (model::Color8* each : colors) {
                *each = with_rgb(*each, c);
            }
            changed = true;
        }
    };
    std::vector<model::LitPolygon*> polygons;
    bool glow = false;
    for (const int shape : editor::touched_shapes(points_on_)) {
        if (shape == kGlowShape) {
            glow = next.glow.has_value();
        } else {
            polygons.push_back(&next.polygons[static_cast<std::size_t>(shape)]);
        }
    }
    if (!polygons.empty()) {
        ImGui::PushID("polygons");
        ImGui::SeparatorText(polygons.size() == 1 ? "Polygon" : (std::to_string(polygons.size()) + " polygons").c_str());
        std::vector<model::Color8*> colors;
        for (model::LitPolygon* p : polygons) {
            colors.push_back(&p->color);
        }
        colour(colors);
        const model::LitPolygon& first = *polygons.front();
        bool mixed = false;
        for (const model::LitPolygon* p : polygons) {
            mixed = mixed || p->color.a != first.color.a;
        }
        int alpha = first.color.a;
        if (ImGui::SliderInt(prop("Opacity"), &alpha, 0, 255, mixed ? "mixed" : "%d")) {
            for (model::LitPolygon* p : polygons) {
                p->color.a = static_cast<std::uint8_t>(std::clamp(alpha, 0, 255));
            }
            changed = true;
        }
        int blend = static_cast<int>(first.blend);
        if (ImGui::Combo(prop("Blend"), &blend, "Brighten\0Glow\0Darken\0")) {
            for (model::LitPolygon* p : polygons) {
                p->blend = static_cast<model::PolygonBlend>(blend);
            }
            changed = true;
        }
        std::string texture = first.texture;
        if (selector("Texture", texture, Choices::Lightmap)) {
            for (model::LitPolygon* p : polygons) {
                p->texture = texture;
            }
            changed = true;
        }
        ImGui::PopID();
    }
    if (glow) {
        ImGui::PushID("glow");
        ImGui::SeparatorText("Ground glow");
        colour({&next.glow->color});
        changed = selector("Texture", next.glow->texture, Choices::Lightmap) || changed;
        ImGui::PopID();
    }
    if (changed) {
        set_shapes(next, "Change polygons", field_gesture());
    }
}

} // namespace oe::editor_app

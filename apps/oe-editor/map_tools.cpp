#include "map_tools.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/viewport_controller.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace oe::editor_app {
namespace {

using editor::ElementId;
using editor::Handle;
using editor::Tool;
using render::operator+;
using render::operator-;
using render::operator*;

constexpr float kDegrees = std::numbers::pi_v<float> / 180;
constexpr int kGridLines = 20;      // each way from the middle

// "Prototypes/Objects/x.e4p" of any way of writing it, lower case.
std::string relative_key(std::string_view path) {
    if (path.starts_with("mod:")) {
        path.remove_prefix(4);
    } else if (path.starts_with("base:")) {
        path.remove_prefix(5);
    }
    return vfs::fold_case(path);
}

std::string stem(const std::string& path) {
    const auto slash = path.find_last_of('/');
    std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
    return name.substr(0, name.find_last_of('.'));
}

void text(ImDrawList& draw, ImVec2 at, const std::string& s) {
    draw.AddText(ImVec2(at.x + 1, at.y + 1), IM_COL32(0, 0, 0, 200), s.c_str());
    draw.AddText(at, IM_COL32(255, 255, 255, 255), s.c_str());
}

std::string metres(float units) {
    char out[32];
    std::snprintf(out, sizeof out, "%.2f m", units / editor::kUnitsPerMetre);
    return out;
}

// The actions that start drawing a kind of element. Kinds not listed in kDrawable are not offered
// yet: their step of phase 4 has not been built.
struct DrawAction {
    Action action;
    model::MapEntityKind kind;
};
constexpr DrawAction kDrawActions[] = {
    {Action::DrawTrigger, model::MapEntityKind::Trigger},
    {Action::DrawVirtualObject, model::MapEntityKind::VirtualObject},
    {Action::DrawLiquid, model::MapEntityKind::Liquid},
    {Action::DrawSound, model::MapEntityKind::Sound},
    {Action::DrawDetail, model::MapEntityKind::DetailPolygon},
    {Action::DrawStopping, model::MapEntityKind::StoppingPoint},
    {Action::DrawPath, model::MapEntityKind::Path},
    {Action::DrawStreet, model::MapEntityKind::Street},
    {Action::DrawSpawn, model::MapEntityKind::SpawnPoint},
    {Action::DrawWaiting, model::MapEntityKind::WaitingPoint},
    {Action::DrawFire, model::MapEntityKind::FireObject},
    {Action::DrawDecal, model::MapEntityKind::Decal},
    {Action::DrawBridge, model::MapEntityKind::Volume},
};

// Parts of the map's header, placed with one click each.
struct HeaderAction {
    Action action;
    AreaTool::HeaderKind kind;
    const char* name;
    const char* tip;
};
constexpr HeaderAction kHeaderActions[] = {
    {Action::DrawEntry, AreaTool::HeaderKind::Entry, "Entry",
     "Unit entry"},
    {Action::DrawExit, AreaTool::HeaderKind::Exit, "Exit", "Unit exit"},
    {Action::DrawCamera, AreaTool::HeaderKind::Camera,
     "Camera", "Saved camera"},
    {Action::DrawStartCamera, AreaTool::HeaderKind::Start, "Start camera", "Opening view"},
};

// The kinds the editor can draw so far (each step of phase 4 adds some).
bool drawable(model::MapEntityKind kind) {
    using K = model::MapEntityKind;
    switch (kind) {
    case K::Trigger:
    case K::VirtualObject:
    case K::Path:
    case K::Street:
    case K::SpawnPoint:
    case K::WaitingPoint:
    case K::StoppingPoint:
    case K::Volume:
    case K::Liquid:
    case K::Sound:
    case K::DetailPolygon:
    case K::FireObject:
    case K::Decal:
        return true;
    default:
        return false;
    }
}

} // namespace

MapTools::MapTools(MapView& view, ToolSettings& settings, Log& log)
    : view_(view), settings_(settings), log_(log),
      edit_(*view.document(), *view.history(), [&view](ElementId id) { return view.local_box(id); }),
      area_(view, edit_, settings), road_(view, edit_, settings.roads, log) {
    edit_.follow = [this](float x, float y) {
        return settings_.follow ? view_.terrain_height(x, y) : std::nullopt;
    };
}

editor::Snapping MapTools::snapping(bool invert) const {
    editor::Snapping s;
    if (settings_.snap != invert) {
        s = {grid_units(), settings_.angle_degrees * kDegrees, settings_.scale_step};
    }
    return s;
}

std::optional<editor::Gizmo> MapTools::gizmo(const editor::PickView& view) const {
    if (settings_.tool == Tool::Select || placing() || settings_.measuring) {
        return std::nullopt;
    }
    const auto pivot = edit_.pivot();
    if (!pivot) {
        return std::nullopt;
    }
    editor::Gizmo out;
    out.pivot = *pivot;
    // Scaling is along the object's own axes: the map stores no skew.
    if (settings_.local || settings_.tool == Tool::Scale) {
        const editor::MapDocument& d = *view_.document();
        if (const auto p = d.placement(d.selection().primary())) {
            out.axes = transform_axes(p->rotation);
        }
    }
    out.size = editor::gizmo_size(view, out.pivot, transform_pixels());
    return out;
}

// --- Selection ---------------------------------------------------------------------------------

void MapTools::select(ElementId id, bool toggle, bool single) {
    editor::Selection& selection = view_.document()->selection();
    const std::vector<ElementId> ids = single ? std::vector<ElementId>{id} : edit_.with_groups({id});
    if (!toggle) {
        selection.assign(ids, id);
    } else if (selection.contains(id)) {
        selection.remove_all(ids);
    } else {
        std::vector<ElementId> all(selection.ids().begin(), selection.ids().end());
        all.insert(all.end(), ids.begin(), ids.end());
        selection.assign(std::move(all), id);
    }
}

void MapTools::context_menu() {
    if (!ImGui::BeginPopup("map_menu")) {
        return;
    }
    static constexpr std::pair<Action, const char*> kItems[] = {
        {Action::ModalGrab, "menu.grab"},    {Action::ModalRotate, "menu.rotate"},
        {Action::ModalScale, "menu.scale"},  {Action::DuplicateGrab, "menu.duplicate"},
        {Action::Hide, "menu.hide_objects"}, {Action::Delete, "menu.delete"}};
    for (const auto& [action, mark] : kItems) {
        if (ImGui::MenuItem(binding(action).label, key_text(binding(action).chord).c_str())) {
            run(action);
        }
        ui_mark(mark);
    }
    const editor::MapDocument& d = *view_.document();
    if (const model::MapObject* object = d.map_object(d.selection().primary());
        object && !object->prototype.empty()) {
        ImGui::Separator();
        if (ImGui::MenuItem("Edit prototype")) {
            edit_prototype_ = object->prototype;
        }
        ui_mark("menu.edit_prototype");
    }
    ImGui::EndPopup();
}

void MapTools::click(Vec2 at, Vec2 size) {
    editor::Selection& selection = view_.document()->selection();
    const ImGuiIO& io = ImGui::GetIO();
    const bool toggle = io.KeyCtrl;
    // A point of the selected area or line, or (with Shift) a new one on its edge.
    if (area_.pick_vertex(at, size, toggle, io.KeyShift)) {
        return;
    }
    const auto hits = view_.pick(at, size);
    if (hits.empty()) {
        if (!toggle) {
            selection.clear();
        }
        last_pick_ = {-1, -1};
        return;
    }
    // Again at the same place: the next one under it.
    std::size_t next = 0;
    if (!toggle && std::abs(at.x - last_pick_.x) < 4 && std::abs(at.y - last_pick_.y) < 4) {
        for (std::size_t i = 0; i < hits.size(); ++i) {
            if (hits[i].id == selection.primary()) {
                next = (i + 1) % hits.size();
            }
        }
    }
    last_pick_ = at;
    select(hits[next].id, toggle, io.KeyAlt);
}

void MapTools::select_box(Vec2 a, Vec2 b, Vec2 size, bool add) {
    editor::MapDocument& d = *view_.document();
    const editor::PickView view = view_.view(size);
    const Vec2 low{std::min(a.x, b.x), std::min(a.y, b.y)}, high{std::max(a.x, b.x), std::max(a.y, b.y)};
    std::vector<ElementId> ids;
    if (add) {
        ids.assign(d.selection().ids().begin(), d.selection().ids().end());
    }
    for (const editor::MapElement& e : d.elements()) {
        if (e.removed || e.hidden || e.locked || !editor::is_object_layer(e.layer) || !view_.shown(e.layer)) {
            continue;
        }
        if (const auto p = editor::project(view, e.position);
            p && p->x >= low.x && p->y >= low.y && p->x <= high.x && p->y <= high.y) {
            ids.push_back(e.id);
        }
    }
    const ElementId primary = ids.empty() ? ElementId{} : ids.back();
    d.selection().assign(edit_.with_groups(std::move(ids)), primary);
}

void MapTools::select_all() {
    editor::MapDocument& d = *view_.document();
    std::vector<ElementId> ids;
    for (const editor::MapElement& e : d.elements()) {
        if (!e.removed && !e.hidden && !e.locked && editor::is_object_layer(e.layer) &&
            view_.shown(e.layer)) {
            ids.push_back(e.id);
        }
    }
    d.selection().assign(std::move(ids), d.selection().primary());
}

// The object before or after the selected one in the outliner's order.
void MapTools::step_selection(int by) {
    editor::MapDocument& d = *view_.document();
    std::vector<std::uint32_t> found;
    d.search("", found);
    std::erase_if(found, [&](std::uint32_t i) {
        const editor::MapElement& e = d.elements()[i];
        return !editor::is_object_layer(e.layer) || !view_.shown(e.layer);
    });
    if (found.empty()) {
        return;
    }
    const auto now = d.slot(d.selection().primary());
    const auto at = now ? std::find(found.begin(), found.end(), *now) : found.end();
    const auto n = static_cast<std::ptrdiff_t>(found.size());
    std::ptrdiff_t next = by > 0 ? 0 : n - 1;
    if (at != found.end()) {
        next = ((at - found.begin()) + by % n + n) % n;
    }
    d.selection().set(d.elements()[found[static_cast<std::size_t>(next)]].id);
}

// --- Gizmo drags -------------------------------------------------------------------------------

void MapTools::begin_handle(Handle handle, const editor::PickView& view, Vec2 mouse) {
    const auto g = gizmo(view);
    const char* what = settings_.tool == Tool::Move     ? "Move"
                       : settings_.tool == Tool::Rotate ? "Rotate"
                                                        : "Scale";
    const std::size_t n = edit_.movable().size();
    if (!g || !edit_.begin_gesture(std::string(what) +
                                   (n == 1 ? std::string() : " " + std::to_string(n) + " objects"))) {
        return;
    }
    std::vector<ElementId> ids;
    ids.reserve(edit_.gesture_objects().size());
    for (const editor::PlacementChange& c : edit_.gesture_objects()) {
        ids.push_back(c.id);
    }
    view_.begin_drag(ids);
    drag_.emplace(view, *g, settings_.tool, handle, mouse);
    motion_ = {};
}

void MapTools::end_handle(bool keep) {
    if (!drag_) {
        return;
    }
    if (keep) {
        edit_.end_gesture();
    } else {
        edit_.cancel_gesture();
    }
    view_.end_drag();
    drag_.reset();
}

void MapTools::start_modal(editor::ModalKind kind, bool duplicate) {
    if (modal_ || drag_ || placing() || settings_.measuring || box_) {
        return;
    }
    static constexpr const char* kLabels[] = {"Move", "Rotate", "Scale"};
    if (duplicate) {
        if (edit_.movable().empty()) {
            return;
        }
        // One step: the copies and where they end up. Cancelled, the copies stay in place, as in
        // Blender.
        edit_.history().seal();
        edit_.history().begin("Duplicate");
        if (!edit_.duplicate({})) {
            edit_.history().end();
            return;
        }
        view_.sync();
    }
    const auto pivot = edit_.pivot();
    const std::size_t n = edit_.movable().size();
    const std::string label =
        kLabels[static_cast<int>(kind)] + (n == 1 ? std::string() : " " + std::to_string(n) + " objects");
    if (!pivot || !edit_.begin_gesture(label)) {
        if (duplicate) {
            edit_.history().end();
        }
        return;
    }
    duplicating_ = duplicate;
    std::vector<ElementId> ids;
    ids.reserve(edit_.gesture_objects().size());
    for (const editor::PlacementChange& c : edit_.gesture_objects()) {
        ids.push_back(c.id);
    }
    view_.begin_drag(ids);
    Mat3 axes; // the world's
    const editor::MapDocument& d = *view_.document();
    if (const auto p = d.placement(d.selection().primary()); p && settings_.local) {
        axes = transform_axes(p->rotation);
    }
    modal_.emplace(kind, *pivot, axes, hovered_ ? mouse_ : Vec2{size_.x / 2, size_.y / 2});
    modal_->keep_on_ground(true);
    motion_ = {};
}

void MapTools::end_modal(bool keep) {
    if (!modal_) {
        return;
    }
    if (keep) {
        edit_.end_gesture();
    } else if (duplicating_) {
        edit_.apply_gesture({}); // the copies back where they were made
        edit_.end_gesture();
    } else {
        edit_.cancel_gesture();
    }
    if (duplicating_) {
        edit_.history().end();
        duplicating_ = false;
    }
    view_.end_drag();
    view_.sync();
    modal_.reset();
}

// --- Placing -----------------------------------------------------------------------------------

std::optional<Vec3> MapTools::target_point(Vec2 at, bool invert_snap) const {
    auto point = view_.surface_at(at, size_, {});
    if (point && settings_.snap != invert_snap) {
        const float x = editor::snap(point->x, grid_units()), y = editor::snap(point->y, grid_units());
        const float z = view_.ground_height({x, y, point->z}, {}).value_or(point->z);
        point = Vec3{x, y, z};
    }
    return point;
}

std::optional<Vec3> MapTools::target_or_front() const {
    return target_point(hovered_ ? mouse_ : Vec2{size_.x / 2, size_.y / 2}, false);
}

void MapTools::place(const std::string& prototype) {
    cancel();
    settings_.measuring = false;
    placing_ = prototype;
    heading_ = 0;
    update_ghost(hovered_ ? mouse_ : Vec2{size_.x / 2, size_.y / 2}, false);
}

void MapTools::update_ghost(Vec2 at, bool invert_snap) {
    ghost_at_ = target_point(at, invert_snap);
    ghost_drawn_ = view_.show_ghost(ghost_at_ ? placing_ : std::string());
    if (ghost_drawn_) {
        view_.move_ghost(render::affine(editor::rotation_about({0, 0, 1}, heading_), *ghost_at_));
    }
}

editor::ObjectState MapTools::new_object(const std::string& path, Vec3 at, float heading) {
    editor::ObjectState state;
    model::MapObject& o = state.object;
    const std::string key = relative_key(path);
    o.prototype = "mod:" + (path.starts_with("base:")  ? path.substr(5)
                            : path.starts_with("mod:") ? path.substr(4)
                                                       : path);
    // Maps and scripts name a prototype as ".e4p"; the engine reads the native file for it.
    if (o.prototype.ends_with(".oeproto.toml")) {
        o.prototype.replace(o.prototype.size() - 13, 13, ".e4p");
    }
    o.name = "Unnamed";
    o.position = at;
    o.rotation = editor::rotation_about({0, 0, 1}, heading);

    // Like the others of this prototype on the map; else by its folder.
    const editor::MapDocument& d = *view_.document();
    bool found = false;
    for (const editor::MapElement& e : d.elements()) {
        if (e.removed || !editor::is_object_layer(e.layer) || relative_key(e.source) != key) {
            continue;
        }
        const model::MapObject& other = d.map().objects[e.index];
        o.kind = other.kind;
        o.category = other.category;
        o.commands = other.commands;
        found = true;
        break;
    }
    if (!found) {
        using K = model::MapObjectKind;
        o.kind = key.starts_with("prototypes/vehicles/")     ? K::Vehicle
                 : key.starts_with("prototypes/persons/")    ? K::Person
                 : key.starts_with("prototypes/houses/")     ? K::House
                 : key.starts_with("prototypes/openhouses/") ? K::OpenHouse
                                                             : K::Object;
        // "Prototypes/<category>/..."
        const std::string relative = o.prototype.substr(4);
        const auto first = relative.find('/');
        const auto second = first == std::string::npos ? first : relative.find('/', first + 1);
        if (second != std::string::npos) {
            o.category = relative.substr(first + 1, second - first - 1);
        }
        o.commands = view_.prototype_commands(o.prototype);
    }

    Aabb local{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    if (const auto p = view_.prototype(path); p && p->status == assets::Prototype::Status::Ok) {
        for (const auto& part : p->parts) {
            const Aabb box = editor::moved_box(part.model->render.bounds, part.transform);
            local.min = {std::min(local.min.x, box.min.x), std::min(local.min.y, box.min.y),
                         std::min(local.min.z, box.min.z)};
            local.max = {std::max(local.max.x, box.max.x), std::max(local.max.y, box.max.y),
                         std::max(local.max.z, box.max.z)};
        }
    }
    if (local.min.x > local.max.x) {
        local = {{-30, -30, 0}, {30, 30, 60}};
    }
    o.bounds = editor::moved_box(local, render::affine(o.rotation, o.position));
    return state;
}

void MapTools::commit_place(bool keep) {
    if (placing_.empty() || !ghost_at_) {
        return;
    }
    edit_.place(new_object(placing_, *ghost_at_, heading_), "Place " + stem(placing_));
    view_.sync();
    if (!keep) {
        cancel();
    }
}

void MapTools::cancel() {
    finish_stroke(false);
    sculpting_ = false;
    if (road_.active()) road_.stop();
    end_modal(false);
    end_handle(false);
    placing_.clear();
    dropping_ = false;
    ghost_at_.reset();
    box_.reset();
    view_.show_ghost("");
}

void MapTools::paste() {
    const char* clipboard = ImGui::GetClipboardText();
    const auto at = target_or_front();
    if (auto r = edit_.paste(clipboard ? clipboard : "", at); !r) {
        log_.add("paste: " + r.error().message);
    }
}

// --- The viewport ------------------------------------------------------------------------------

void MapTools::viewport(Vec2 from, Vec2 size) {
    const ImGuiIO& io = ImGui::GetIO();
    size_ = size;
    mouse_ = {io.MousePos.x - from.x, io.MousePos.y - from.y};
    // Not where a button lies over the picture.
    const ImGuiID under = ImGui::GetHoveredID();
    hovered_ = ImGui::IsItemHovered() && (under == 0 || under == ImGui::GetItemID());
    const bool pressed = ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool released = ImGui::IsItemDeactivated() && io.MouseReleased[ImGuiMouseButton_Left];
    const bool clicked = released && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 16;
    const bool right_clicked = ImGui::IsItemDeactivated() && io.MouseReleased[ImGuiMouseButton_Right] &&
                               io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < 16;
    const bool owned = owns_left_;
    if (!io.MouseDown[ImGuiMouseButton_Left]) {
        owns_left_ = false;
    }

    if (modal_) {
        const ModalInput input = modal_input(*modal_);
        if (input == ModalInput::Cancel) {
            end_modal(false);
        } else {
            motion_ = modal_->motion(view_.view(size), mouse_, snapping(io.KeyCtrl));
            edit_.apply_gesture(motion_);
            view_.sync();
            if (input == ModalInput::Confirm) {
                end_modal(true);
            }
        }
        if (io.MouseDown[ImGuiMouseButton_Left]) {
            owns_left_ = true; // the confirming click selects nothing
        }
        return;
    }

    if (sculpting_) {
        terrain_input(pressed, right_clicked);
        return;
    }
    if (road_.active()) {
        owns_left_ = road_.viewport(mouse_, size, hovered_, pressed && !io.KeyAlt, right_clicked);
        return;
    }
    if (area_.drawing()) {
        area_.draw_frame(mouse_, size, hovered_, clicked, right_clicked, io.KeyCtrl, !io.KeyShift);
        if (io.MouseDown[ImGuiMouseButton_Left]) {
            owns_left_ = true; // the click that adds a point selects nothing
        }
        return;
    }
    if (area_.grabbing()) {
        area_.grab_frame(mouse_, size, clicked, right_clicked, io.KeyCtrl);
        if (io.MouseDown[ImGuiMouseButton_Left]) {
            owns_left_ = true;
        }
        return;
    }

    // A prototype dragged here from the asset browser.
    bool over = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
                kPrototypePayload,
                ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            over = true;
            const std::string path(static_cast<const char*>(payload->Data),
                                   static_cast<std::size_t>(payload->DataSize));
            if (!dropping_ || placing_ != path) {
                place(path);
                dropping_ = true;
            }
            update_ghost(mouse_, io.KeyCtrl);
            if (payload->IsDelivery()) {
                commit_place(false);
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (dropping_ && !over) { // it has left again, or was let go elsewhere
        cancel();
    }
    if (dropping_) {
        return;
    }

    if (placing()) {
        update_ghost(hovered_ ? mouse_ : Vec2{size.x / 2, size.y / 2}, io.KeyCtrl);
        if (clicked) {
            commit_place(!io.KeyShift); // one after another until Esc; with Shift only this one
        } else if (right_clicked) {
            cancel();
        }
        return;
    }
    if (settings_.measuring) {
        cursor_ = hovered_ ? view_.surface_at(mouse_, size, {}) : std::nullopt;
        if (clicked && cursor_) {
            ruler_.push_back(*cursor_);
        } else if (right_clicked) {
            settings_.measuring = false;
        }
        return;
    }
    if (drag_) {
        if (!io.MouseDown[ImGuiMouseButton_Left]) {
            end_handle(true);
        } else if (io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= 16) {
            // Not before: a light tap on a handle must not nudge anything.
            motion_ = drag_->motion(view_.view(size), mouse_, snapping(io.KeyCtrl));
            edit_.apply_gesture(motion_);
            view_.sync();
        }
        return;
    }
    if (box_) {
        if (!io.MouseDown[ImGuiMouseButton_Left]) {
            if (std::abs(mouse_.x - box_->x) > 4 || std::abs(mouse_.y - box_->y) > 4) {
                select_box(*box_, mouse_, size, io.KeyCtrl);
            } else {
                click(mouse_, size);
            }
            box_.reset();
        }
        return;
    }

    context_menu();
    // A two-finger click or Ctrl-click: what can be done with what is under it.
    if (right_clicked) {
        const editor::Selection& selection = view_.document()->selection();
        if (const auto hits = view_.pick(mouse_, size);
            !hits.empty() && !selection.contains(hits.front().id)) {
            select(hits.front().id, false, io.KeyAlt);
        }
        if (selection.size() != 0) {
            ImGui::OpenPopup("map_menu");
        }
    }

    const editor::PickView view = view_.view(size);
    hover_ = Handle::None;
    if (const auto g = gizmo(view); g && hovered_) {
        hover_ = editor::pick_handle(view, *g, settings_.tool, mouse_, 14 * ImGui::GetFontSize() / 16);
    }
    if (pressed && !io.KeyAlt) {
        if (hover_ != Handle::None) {
            owns_left_ = true;
            begin_handle(hover_, view, mouse_);
        } else { // a drag selects what its box holds, a click the one under it
            owns_left_ = true;
            box_ = mouse_;
        }
    } else if (clicked && !owned) {
        click(mouse_, size);
    }
}

std::string MapTools::hint() const {
    if (sculpting_ && (painting_ == Painting::Paint || painting_ == Painting::Erase)) {
        return "Drag: paint · Shift: erase · Ctrl+click: pick material · [ ]: radius · Esc: stop";
    }
    if (sculpting_) return "Drag: brush · Shift: smooth · Ctrl+click: take height · [ ]: radius · Esc: stop";
    if (road_.active()) return road_.hint();
    if (area_.busy()) {
        return area_.hint();
    }
    if (modal_) {
        return modal_->status(motion_) + " · Enter: confirm · Esc: cancel";
    }
    if (placing()) {
        return "Placing " + stem(placing_) + " · Click: place · R: turn · Shift+click: the last one · Esc: stop";
    }
    if (settings_.measuring) {
        return "Measuring · M: end";
    }
    return {};
}

// --- Toolbar -----------------------------------------------------------------------------------

void MapTools::header() {
    if (road_.active()) {
        road_.header();
        return;
    }
    space_combo(settings_.local);
    const auto toggle = [&](const char* name, Icon icon, bool& value, const char* about) {
        if (icon_button(name, icon, value)) {
            value = !value;
        }
        ui_mark(std::string("tool.") + name);
        tip(about);
    };
    ImGui::SameLine();
    toggle("Snap", Icon::Snap, settings_.snap, "Snap");
    ImGui::SameLine(0, 1);
    if (icon_button("Steps", Icon::Dropdown)) {
        ImGui::OpenPopup("snap_steps");
    }
    ui_mark("tool.Steps");
    tip("Snap steps");
    if (ImGui::BeginPopup("snap_steps")) {
        const auto steps = [](const char* title, float& value, const std::initializer_list<float> choices,
                              const char* format) {
            ImGui::TextDisabled("%s", title);
            for (const float c : choices) {
                char label[32];
                std::snprintf(label, sizeof label, format, c);
                if (ImGui::Selectable(label, c == value, ImGuiSelectableFlags_NoAutoClosePopups,
                                      ImVec2(ImGui::GetFontSize() * 6, 0))) {
                    value = c;
                }
            }
        };
        ImGui::BeginGroup();
        steps("Grid", settings_.grid_m, {0.1f, 0.25f, 0.5f, 1, 2, 5, 10}, "%g m");
        ImGui::EndGroup();
        ImGui::SameLine();
        ImGui::BeginGroup();
        steps("Angle", settings_.angle_degrees, {1, 5, 15, 45, 90}, "%g deg");
        ImGui::EndGroup();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    toggle("Follow", Icon::Follow, settings_.follow, "Follow terrain");
    ImGui::SameLine();
    toggle("Grid", Icon::Grid, settings_.grid, "Show grid");
}

void MapTools::shelf(const std::function<void()>& add_marker, float size) {
    // One of the column is on: what a click in the picture does.
    const bool mode = sculpting_ || road_.active() || area_.drawing() || placing() || settings_.measuring;
    if (transform_shelf(settings_.tool, size, !mode) && mode) {
        cancel();
        area_.cancel();
        settings_.measuring = false;
    }
    ImGui::Dummy(ImVec2(size, size * 0.2f));
    if (icon_button("Add", Icon::Add, placing() || area_.drawing(), size)) {
        ImGui::OpenPopup("add_area");
    }
    ui_mark("tool.Add");
    tip("Add");
    const bool paints = painting_ == Painting::Paint || painting_ == Painting::Erase;
    if (icon_button("Terrain", Icon::Terrain, sculpting_ && !paints, size)) {
        if (sculpting_ && !paints) {
            cancel();
        } else {
            start_terrain(paints ? Painting::None : painting_);
        }
    }
    ui_mark("tool.Terrain");
    tip("Terrain");
    if (icon_button("Paint", Icon::Paint, sculpting_ && paints, size)) {
        if (sculpting_ && paints) {
            cancel();
        } else {
            start_terrain(Painting::Paint);
        }
    }
    ui_mark("tool.Paint");
    tip("Paint ground");
    if (icon_button("Road", Icon::Road, road_.active(), size)) {
        run(Action::Roads);
    }
    ui_mark("tool.Road");
    tip("Roads");
    ImGui::Dummy(ImVec2(size, size * 0.2f));
    if (icon_button("Measure", Icon::Measure, settings_.measuring, size)) {
        run(Action::Measure);
    }
    ui_mark("tool.Measure");
    tip("Measure");
    if (ImGui::BeginPopup("add_area")) {
        if (ImGui::MenuItem("Position marker", nullptr, false, bool(add_marker))) add_marker();
        ui_mark("tool.add.Position marker");
        ImGui::Separator();
        for (const DrawAction& a : kDrawActions) {
            const editor::EntityKindInfo* info = editor::entity_info(a.kind);
            if (!info || !drawable(a.kind)) {
                continue;
            }
            if (ImGui::MenuItem(info->name, key_text(binding(a.action).chord).c_str())) {
                run(a.action);
            }
            ui_mark(std::string("tool.add.") + info->name);
            tip(info->tip);
        }
        ImGui::Separator();
        for (const HeaderAction& a : kHeaderActions) {
            if (ImGui::MenuItem(a.name)) {
                run(a.action);
            }
            ui_mark(std::string("tool.add.") + a.name);
            tip(a.tip);
        }
        ImGui::EndPopup();
    }
}

// --- Commands ----------------------------------------------------------------------------------

void MapTools::show_layer_of(model::MapEntityKind kind) {
    for (std::size_t i = 0; i < editor::kMapLayers; ++i) {
        const auto layer = static_cast<editor::MapLayer>(i);
        if (const editor::EntityKindInfo* info = editor::entity_info(layer); info && info->kind == kind) {
            view_.set_shown(layer, true);
        }
    }
}

bool MapTools::run(Action action) {
    editor::MapDocument& d = *view_.document();
    if (drag_ || stroke_ || ground_stroke_) {
        return true; // nothing else happens in the middle of a drag
    }
    if (modal_ || area_.grabbing()) {
        return true;
    }
    if (road_.active() && (road_.dragging() || road_.run(action))) {
        return true;
    }
    if (action == Action::Roads) {
        const bool start = !road_.active();
        cancel();
        area_.cancel();
        settings_.measuring = false;
        if (start) road_.start();
        return true;
    }
    for (const DrawAction& a : kDrawActions) {
        if (a.action == action) {
            if (drawable(a.kind)) {
                cancel();
                settings_.measuring = false;
                show_layer_of(a.kind); // what is drawn must be seen
                area_.begin_draw(a.kind);
            }
            return true;
        }
    }
    for (const HeaderAction& a : kHeaderActions) {
        if (a.action == action) {
            cancel();
            settings_.measuring = false;
            view_.set_shown(a.kind == AreaTool::HeaderKind::Entry || a.kind == AreaTool::HeaderKind::Exit ? editor::MapLayer::EntryPoints
                                                                                     : editor::MapLayer::Cameras,
                            true);
            area_.begin_header(a.kind);
            return true;
        }
    }
    if (transform_action(action, settings_.tool, settings_.local)) {
        if (sculpting_ || road_.active()) cancel();
        return true;
    }
    // The brush does not touch the selection: keys that would change it do nothing.
    if (sculpting_ && (action == Action::PreviousObject || action == Action::NextObject || action == Action::Delete ||
                       action == Action::ModalGrab || action == Action::ModalRotate ||
                       action == Action::ModalScale || action == Action::DuplicateGrab)) return true;
    if (sculpting_ && action != Action::Undo && action != Action::Redo) cancel();
    const auto align = [&](int axis, editor::Align how) { edit_.align(axis, how); };
    switch (action) {
    case Action::ModalGrab:
        if (area_.can_grab()) { // points of an area or line, or whole areas and points
            area_.begin_grab(hovered_ ? mouse_ : Vec2{size_.x / 2, size_.y / 2}, size_);
        } else if (!area_.drawing()) {
            start_modal(editor::ModalKind::Grab, false);
        }
        break;
    case Action::ModalRotate:
        if (!area_.drawing()) {
            start_modal(editor::ModalKind::Rotate, false);
        }
        break;
    case Action::ModalScale:
        if (!area_.drawing()) {
            start_modal(editor::ModalKind::Scale, false);
        }
        break;
    case Action::DuplicateGrab:
        if (!area_.drawing()) {
            start_modal(editor::ModalKind::Grab, true);
        }
        break;
    case Action::Undo:
        if (area_.drawing() && area_.has_points()) {
            area_.take_back(); // the last point of the shape being drawn
            break;
        }
        edit_.history().undo();
        break;
    case Action::Redo:
        edit_.history().redo();
        break;
    case Action::Delete:
        if (area_.drawing()) {
            area_.take_back();
        } else if (!area_.delete_vertices()) {
            edit_.remove_selected();
        }
        break;
    case Action::Copy:
    case Action::Cut:
        if (const std::string copied = edit_.copy(); !copied.empty()) {
            ImGui::SetClipboardText(copied.c_str());
            if (action == Action::Cut) {
                edit_.remove_selected();
            }
        }
        break;
    case Action::Paste:
        paste();
        break;
    case Action::Duplicate: {
        edit_.duplicate({});
        break;
    }
    case Action::SelectAll:
        select_all();
        break;
    case Action::Deselect:
        d.selection().clear();
        break;
    case Action::SnapGrid:
        settings_.snap = !settings_.snap;
        break;
    case Action::ShowGrid:
        settings_.grid = !settings_.grid;
        break;
    case Action::FollowGround:
        settings_.follow = !settings_.follow;
        break;
    case Action::Measure:
        if (placing()) {
            cancel();
        }
        settings_.measuring = !settings_.measuring;
        ruler_.clear();
        cursor_.reset();
        break;
    case Action::DropToSurface: {
        Excluded moving;
        for (const ElementId id : edit_.movable()) {
            moving.insert(id.value);
        }
        edit_.drop(
            [&](ElementId, const editor::Placement& p) { return view_.ground_height(p.position, moving); });
        break;
    }
    case Action::Hide:
        edit_.hide_selected();
        break;
    case Action::UnhideAll:
        edit_.unhide_all();
        break;
    case Action::Lock:
        edit_.toggle_locked_selected();
        break;
    case Action::Group:
        edit_.group_selected();
        break;
    case Action::Ungroup:
        edit_.ungroup_selected();
        break;
    case Action::PreviousObject:
        step_selection(-1);
        break;
    case Action::NextObject:
        step_selection(1);
        break;
    case Action::AlignMinX:
        align(0, editor::Align::Min);
        break;
    case Action::AlignCenterX:
        align(0, editor::Align::Center);
        break;
    case Action::AlignMaxX:
        align(0, editor::Align::Max);
        break;
    case Action::AlignMinY:
        align(1, editor::Align::Min);
        break;
    case Action::AlignCenterY:
        align(1, editor::Align::Center);
        break;
    case Action::AlignMaxY:
        align(1, editor::Align::Max);
        break;
    case Action::AlignMinZ:
        align(2, editor::Align::Min);
        break;
    case Action::AlignCenterZ:
        align(2, editor::Align::Center);
        break;
    case Action::AlignMaxZ:
        align(2, editor::Align::Max);
        break;
    case Action::DistributeX:
        edit_.distribute(0, false);
        break;
    case Action::DistributeY:
        edit_.distribute(1, false);
        break;
    case Action::DistributeZ:
        edit_.distribute(2, false);
        break;
    case Action::DistributeGapsX:
        edit_.distribute(0, true);
        break;
    case Action::DistributeGapsY:
        edit_.distribute(1, true);
        break;
    case Action::DistributeGapsZ:
        edit_.distribute(2, true);
        break;
    case Action::FrameSelection: {
        if (d.selection().empty()) {
            return false; // the app frames everything
        }
        const auto ids = d.selection().ids();
        view_.frame_elements(ids);
        break;
    }
    default:
        return false;
    }
    view_.sync();
    return true;
}

void MapTools::nudge(Vec3 by, bool fresh) {
    if (fresh || nudge_gesture_ == 0) {
        nudge_gesture_ = edit_.new_gesture();
    }
    editor::Motion m;
    m.move = by;
    edit_.transform(m, "Nudge", nudge_gesture_);
    view_.sync();
}

void MapTools::keys(float dt) {
    const ImGuiIO& io = ImGui::GetIO();
    if (modal_) {
        return;
    }
    if (sculpting_) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            if (stroke_ || ground_stroke_) finish_stroke(false);
            else cancel();
        }
        if (!stroke_ && !ground_stroke_) {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) brush_.radius /= editor::kBrushKeyStep;
            if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) brush_.radius *= editor::kBrushKeyStep;
            brush_.radius = std::clamp(brush_.radius, brush_range().first, brush_range().second);
        }
        return;
    }
    if (road_.active()) {
        road_.keys();
        return;
    }
    if (area_.busy()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            area_.cancel();
        } else if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
                   ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
            area_.drawing() ? area_.finish_drawing() : area_.end_grab(true);
        }
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (drag_ || placing() || box_) {
            cancel();
        } else if (settings_.measuring) {
            settings_.measuring = false;
        } else {
            view_.document()->selection().clear();
        }
        return;
    }
    if (drag_) {
        return;
    }
    if (settings_.measuring && ImGui::IsKeyPressed(ImGuiKey_Backspace) && !ruler_.empty()) {
        ruler_.pop_back();
    }
    if (placing()) {
        if (ImGui::IsKeyPressed(ImGuiKey_R)) {
            heading_ += (io.KeyShift ? -1 : 1) * settings_.angle_degrees * kDegrees;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
            update_ghost(hovered_ ? mouse_ : Vec2{size_.x / 2, size_.y / 2}, false);
            commit_place(!io.KeyShift); // one after another until Esc; with Shift only this one
        }
    }

    render::Camera& camera = view_.scene().camera;
    struct Arrow {
        ImGuiKey key;
        float right, forward;
    };
    constexpr Arrow kArrows[] = {{ImGuiKey_LeftArrow, -1, 0},
                                 {ImGuiKey_RightArrow, 1, 0},
                                 {ImGuiKey_UpArrow, 0, 1},
                                 {ImGuiKey_DownArrow, 0, -1}};
    // Alt turns the camera and Ctrl moves it; alone the arrows move the selection.
    if (io.KeyAlt || io.KeyCtrl) {
        const float speed = 500 * dt;
        for (const Arrow& a : kArrows) {
            if (!ImGui::IsKeyDown(a.key)) {
                continue;
            }
            if (io.KeyAlt) {
                camera.orbit(a.right * speed * 0.005f, -a.forward * speed * 0.005f);
            } else {
                camera.pan(-a.right * speed, a.forward * speed, size_.y);
            }
        }
        const float zoom = (ImGui::IsKeyDown(ImGuiKey_PageUp) ? 1.0f : 0.0f) -
                           (ImGui::IsKeyDown(ImGuiKey_PageDown) ? 1.0f : 0.0f);
        if (io.KeyCtrl && zoom != 0) {
            editor::pivot_on_ground(camera, view_.ground_along(camera.eye(), camera.forward()),
                                    view_.scene().zoom_max);
            camera.zoom(std::pow(0.88f, zoom * dt * 8), view_.scene().zoom_min, view_.scene().zoom_max);
        }
        return;
    }
    const float step = grid_units() * (io.KeyShift ? 10 : 1);
    // The world axis nearest to what is up on the screen.
    // From above or below the view's up is that; from the side, its forward.
    const Vec3 ahead = camera.forward();
    const Vec3 look = std::abs(ahead.z) > 0.99f ? camera.up() : ahead;
    const bool along_x = std::abs(look.x) > std::abs(look.y);
    const Vec3 forward =
        along_x ? Vec3{look.x > 0 ? 1.0f : -1.0f, 0, 0} : Vec3{0, look.y > 0 ? 1.0f : -1.0f, 0};
    const Vec3 right{forward.y, -forward.x, 0};
    for (const Arrow& a : kArrows) {
        if (ImGui::IsKeyPressed(a.key)) {
            nudge(right * (a.right * step) + forward * (a.forward * step), ImGui::IsKeyPressed(a.key, false));
        }
    }
    for (const auto& [key, up] : {std::pair{ImGuiKey_PageUp, 1.0f}, std::pair{ImGuiKey_PageDown, -1.0f}}) {
        if (ImGui::IsKeyPressed(key)) {
            nudge({0, 0, up * step}, ImGui::IsKeyPressed(key, false));
        }
    }
}

// --- Drawing -----------------------------------------------------------------------------------

void MapTools::draw_grid(ImDrawList& draw, Vec2 from, const editor::PickView& view) const {
    const float step = grid_units();
    Vec3 middle = view_.scene().camera.pivot;
    if (ghost_at_) {
        middle = *ghost_at_;
    } else if (const auto pivot = edit_.pivot()) {
        middle = *pivot;
    }
    const float x0 = editor::snap(middle.x, step), y0 = editor::snap(middle.y, step);
    // A front or side view sees the ground edge on: an upright grid facing it instead.
    const render::Camera& camera = view_.scene().camera;
    const Vec3 look = camera.forward();
    const bool along_x = std::abs(look.x) > 0.9999f;
    if (camera.orthographic && (along_x || std::abs(look.y) > 0.9999f)) {
        const float u0 = along_x ? y0 : x0, z0 = editor::snap(middle.z, step);
        const float reach = step * static_cast<float>(kGridLines);
        const auto point = [&](float u, float z) {
            return along_x ? Vec3{middle.x, u, z} : Vec3{u, middle.y, z};
        };
        std::vector<std::pair<Vec2, Vec2>> pieces;
        for (int i = -kGridLines; i <= kGridLines; ++i) {
            const float at = step * static_cast<float>(i);
            const ImU32 color = IM_COL32(255, 255, 255, i == 0 ? 90 : 45);
            draw_world_line(draw, from, view, {point(u0 + at, z0 - reach), point(u0 + at, z0 + reach)}, false, color,
                     1, pieces);
            draw_world_line(draw, from, view, {point(u0 - reach, z0 + at), point(u0 + reach, z0 + at)}, false, color,
                     1, pieces);
        }
        return;
    }
    const auto height = [&](float x, float y) { return view_.terrain_height(x, y).value_or(middle.z) + 3; };
    std::vector<std::pair<Vec2, Vec2>> segments;
    std::vector<Vec3> line;
    for (int along = 0; along < 2; ++along) {
        for (int i = -kGridLines; i <= kGridLines; ++i) {
            line.clear();
            for (int j = -kGridLines; j <= kGridLines; j += 2) {
                const float x = x0 + step * static_cast<float>(along ? j : i);
                const float y = y0 + step * static_cast<float>(along ? i : j);
                line.push_back({x, y, height(x, y)});
            }
            draw_world_line(draw, from, view, line, false, IM_COL32(255, 255, 255, i == 0 ? 90 : 45), 1, segments);
        }
    }
}

void MapTools::draw_ruler(ImDrawList& draw, Vec2 from, const editor::PickView& view) const {
    std::vector<Vec3> points = ruler_;
    if (cursor_) {
        points.push_back(*cursor_);
    }
    std::vector<std::pair<Vec2, Vec2>> segments;
    draw_world_line(draw, from, view, points, false, IM_COL32(255, 255, 255, 255), 2, segments);
    float total = 0;
    const auto screen = [&](Vec3 p) -> std::optional<ImVec2> {
        const auto s = editor::project(view, p);
        return s ? std::optional(ImVec2(from.x + s->x, from.y + s->y)) : std::nullopt;
    };
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (const auto p = screen(points[i])) {
            draw.AddCircleFilled(*p, 3, IM_COL32(255, 255, 255, 255));
        }
        if (i == 0) {
            continue;
        }
        const float length = render::length(points[i] - points[i - 1]);
        total += length;
        if (const auto p = screen((points[i] + points[i - 1]) * 0.5f)) {
            text(draw, *p, metres(length));
        }
    }
    if (points.size() > 2) {
        if (const auto p = screen(points.back())) {
            text(draw, ImVec2(p->x + 8, p->y + 8), "total " + metres(total));
        }
    }
}

void MapTools::draw_gizmo(ImDrawList& draw, Vec2 from, const editor::PickView& view) const {
    const auto g = gizmo(view);
    if (!g) {
        return;
    }
    const Handle active = drag_ ? drag_->handle() : hover_;
    draw_transform_gizmo(draw, from, view, *g, settings_.tool, active);
    if (drag_) {
        std::string readout;
        char value[96];
        if (drag_->tool() == Tool::Move) {
            std::snprintf(value, sizeof value, "%.2f, %.2f, %.2f m", motion_.move.x / editor::kUnitsPerMetre,
                          motion_.move.y / editor::kUnitsPerMetre, motion_.move.z / editor::kUnitsPerMetre);
        } else if (drag_->tool() == Tool::Rotate) {
            std::snprintf(value, sizeof value, "%.1f deg", motion_.angle / kDegrees);
        } else {
            std::snprintf(value, sizeof value, "x %.2f, %.2f, %.2f", motion_.factors.x, motion_.factors.y,
                          motion_.factors.z);
        }
        text(draw, ImVec2(from.x + mouse_.x + 16, from.y + mouse_.y + 16), value);
    }
}

void MapTools::draw(ImDrawList& draw, Vec2 from, Vec2 size) {
    size_ = size;
    const editor::PickView view = view_.view(size);
    draw.PushClipRect(ImVec2(from.x, from.y), ImVec2(from.x + size.x, from.y + size.y), true);
    if (settings_.grid) {
        draw_grid(draw, from, view);
    }
    if (settings_.measuring || !ruler_.empty()) {
        draw_ruler(draw, from, view);
    }
    if (placing() && ghost_at_ && !ghost_drawn_) {
        if (const auto p = editor::project(view, *ghost_at_)) {
            draw.AddCircle(ImVec2(from.x + p->x, from.y + p->y), 8, IM_COL32(255, 230, 60, 255), 0, 2);
        }
    }
    landscape_overlay(draw, from, view);
    if (road_.active()) road_.draw(draw, from, size);
    if (sculpting_ || road_.active()) {
        draw.PopClipRect();
        return;
    }
    if (modal_) {
        draw_modal_axes(draw, from, view, *modal_);
    } else {
        draw_gizmo(draw, from, view);
    }
    area_.draw(draw, from, size);
    if (box_) {
        const ImVec2 a(from.x + box_->x, from.y + box_->y), b(from.x + mouse_.x, from.y + mouse_.y);
        draw.AddRectFilled(a, b, IM_COL32(255, 210, 40, 30));
        draw.AddRect(a, b, IM_COL32(255, 210, 40, 200));
    }
    draw.PopClipRect();
}

} // namespace oe::editor_app

#include "editor_app.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"
#include "oe/render/math.hpp"
#include "oe/editor/file_io.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <numbers>
#include <set>
#include "oe/vfs/path.hpp"

namespace oe::editor_app {

std::string EditorApp::marker_file_of_view() const {
    std::string own = codec::native::marker_path(view_path_);
    // A native prototype without a marker file of its own name uses the one of "x.e4p", the name
    // maps refer to it by.
    if (view_path_.ends_with(".oeproto.toml") && workspace_) {
        std::error_code error;
        const editor::Project* p = workspace_->project.get();
        const bool there = workspace_->files.exists(own) ||
                           (p && std::filesystem::exists(editor::file_in_folder(p->folder(), own), error));
        if (!there) {
            return codec::native::marker_path(view_path_.substr(0, view_path_.size() - 13) + ".e4p");
        }
    }
    return own;
}

const EditorApp::MarkerDraft* EditorApp::current_markers() const {
    if (!view_ || !workspace_ || !workspace_->project || view_path_.empty() ||
        (!view_is_map_ && !(lights_ && lights_->vehicle()))) return nullptr;
    const auto key = workspace_->project->folder().string() + ":" + marker_file_of_view();
    auto it = marker_drafts_.find(key);
    return it == marker_drafts_.end() ? nullptr : &it->second;
}

bool EditorApp::markers_dirty() const {
    const auto* d = current_markers();
    return d && d->list != d->saved;
}

EditorApp::MarkerDraft* EditorApp::marker_draft(bool existing_only) {
    if (!view_ || !workspace_ || !workspace_->project ||
        view_path_.empty() || (!view_is_map_ && !(lights_ && lights_->vehicle()))) return nullptr;
    const auto path = marker_file_of_view();
    const auto key = workspace_->project->folder().string() + ":" + path;
    if (existing_only && !marker_drafts_.contains(key)) return nullptr;
    auto [it, fresh] = marker_drafts_.try_emplace(key);
    auto& d = it->second;
    if (fresh) {
        if (workspace_->project->read_only()) d.error = "Project is read only";
        // The disk first: the file system does not list a file saved since it was mounted.
        const auto file = editor::file_in_folder(workspace_->project->folder(), path);
        if (auto on_disk = editor::read_file(file)) {
            d.base = std::move(*on_disk);
        } else if (auto mounted = workspace_->files.read(path)) {
            d.base = std::move(*mounted);
        }
        if (const auto& bytes = d.base) {
            auto result = codec::native::read_markers({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
            if (!result) d.error = result.error().message;
            else d.saved = d.list = std::move(*result);
        }
    }
    return &d;
}

bool EditorApp::save_markers(MarkerDraft& d) {
    const auto path = marker_file_of_view();
    const auto file = editor::file_in_folder(workspace_->project->folder(), path);
    const auto text = codec::native::write_markers(d.list);
    if (auto parsed = codec::native::read_markers(text); !parsed) {
        log_.add(parsed.error().message);
        return false;
    }
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    if (error) {
        log_.add(error.message());
        return false;
    }
    Bytes data(text.begin(), text.end());
    const auto kept = editor::write_keeping_newer(file, d.base, data);
    if (!kept) {
        log_.add(kept.error().message);
        return false;
    }
    if (*kept) {
        log_.add(path + " had changed on disk: that version is kept as .bak");
    }
    d.base = std::move(data);
    d.saved = d.list;
    log_.add("Saved " + path);
    return true;
}

void EditorApp::marker_popup() {
    if (!after_markers_) return;
    auto* draft = marker_draft(true);
    if (!draft) {
        after_markers_ = nullptr;
        return;
    }
    constexpr auto title = "Save position markers?";
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(view_path_.c_str());
    bool proceed = ImGui::Button("Save") && save_markers(*draft);
    ImGui::SameLine();
    if (ImGui::Button("Discard")) {
        draft->list = draft->saved;
        draft->selected.clear();
        draft->undo.clear();
        draft->redo.clear();
        proceed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || proceed) {
        ImGui::CloseCurrentPopup();
        auto then = std::exchange(after_markers_, nullptr);
        if (proceed) ask_before_map(std::move(then));
    }
    ImGui::EndPopup();
}

namespace {
using Marker = codec::native::PositionMarker;
using render::operator+;
using render::operator-;
using render::operator*;

Mat3 orientation(const Marker& m) {
    return editor::from_euler_degrees({m.roll, m.tilt, m.yaw});
}

void unique_name(const codec::native::Markers& list, Marker& m) {
    const std::string base = m.name.empty() ? "POS" : m.name;
    int suffix = 0;
    while (m.name.empty() || std::any_of(list.begin(), list.end(), [&](const auto& other) {
        return other.name == m.name;
    })) m.name = base + "_" + std::to_string(++suffix);
}
} // namespace

// Keep selection and transforms together so deleting or duplicating a range undoes as one edit.
void EditorApp::MarkerDraft::begin() {
    if (!before) before = static_cast<const MarkerState&>(*this);
}

void EditorApp::MarkerDraft::finish(bool keep) {
    if (!before) return;
    if (!keep) {
        static_cast<MarkerState&>(*this) = std::move(*before);
    } else if (list != before->list) {
        if (undo.size() >= 64) undo.erase(undo.begin());
        undo.push_back(std::move(*before));
        redo.clear();
    }
    before.reset();
    drag.reset();
    modal.reset();
}

bool EditorApp::MarkerDraft::movable() const {
    return std::any_of(selected.begin(), selected.end(), [&](auto i) {
        return !list[i].locked && !list[i].hidden;
    });
}

Vec3 EditorApp::MarkerDraft::pivot() const {
    Vec3 center{};
    std::size_t count = 0;
    for (auto i : selected) {
        if (list[i].locked || list[i].hidden) continue;
        center = center + list[i].position;
        ++count;
    }
    if (count) return center * (1.f / static_cast<float>(count));
    return selected.empty() ? center : list[selected.back()].position;
}

editor::Gizmo EditorApp::MarkerDraft::gizmo(const editor::PickView& view, const ToolSettings& settings) const {
    editor::Gizmo g;
    g.pivot = pivot();
    if (settings.local || settings.tool == editor::Tool::Scale) g.axes = orientation(list[selected.back()]);
    g.size = editor::gizmo_size(view, g.pivot, transform_pixels());
    return g;
}

void EditorApp::MarkerDraft::transform(const editor::Motion& motion, Vec3 origin) {
    for (auto i : selected) {
        const auto& original = before->list[i];
        if (original.locked || original.hidden) continue;
        editor::Placement place{original.position, orientation(original), original.scale, {}};
        const auto next = editor::moved(place, motion, origin, nullptr);
        auto& m = list[i];
        m.position = next.position;
        m.scale = next.scale;
        const Vec3 angles = motion.angle == 0 ? Vec3{original.roll, original.tilt, original.yaw}
                                              : editor::euler_degrees(next.rotation);
        m.roll = angles.x;
        m.tilt = angles.y;
        m.yaw = angles.z;
    }
}

void EditorApp::select_marker(MarkerDraft& d, std::size_t i, bool toggle) {
    if (auto* map = view_->document()) map->selection().clear();
    if (lights_) lights_->select_marker();
    if (!toggle) d.selected.clear();
    if (view_is_map_ && outliner_query_[0] &&
        vfs::fold_case(d.list[i].name).find(vfs::fold_case(outliner_query_.data())) == std::string::npos) {
        outliner_query_[0] = 0;
        outliner_dirty_ = true;
    }
    if (!std::erase(d.selected, i)) d.selected.push_back(i);
    d.active = d.visible = true;
}

void EditorApp::create_marker(MarkerDraft& d, Vec3 position) {
    d.begin();
    Marker m;
    unique_name(d.list, m);
    m.position = position;
    d.list.push_back(std::move(m));
    select_marker(d, d.list.size() - 1, false);
    d.reveal = true;
    d.finish();
}

void EditorApp::marker_outliner() {
    auto* draft = marker_draft();
    if (!draft) return;
    auto& d = *draft;
    if (!d.error.empty()) {
        ImGui::TextWrapped("Position markers: %s", d.error.c_str());
        return;
    }
    constexpr auto label = "Position markers";
    ImGui::PushID("position_markers");
    const auto query = view_is_map_ ? vfs::fold_case(outliner_query_.data()) : std::string();
    if (view_is_map_) {
        if (d.reveal) d.expanded = true;
        if (map_layer_header(label, d.list.size(), d.expanded || !query.empty(), d.visible,
                             "Show in the viewport") && query.empty()) d.expanded = !d.expanded;
        if (!d.visible && d.active) marker_action(Action::Deselect);
    } else if (prototype_group(label, "markers.add")) {
        create_marker(d, view_->scene().camera.pivot);
    }
    if (!view_is_map_) {
        auto add_slot = [&](const char* prefix) {
            d.begin();
            Marker m;
            m.name = prefix;
            unique_name(d.list, m);
            m.position = view_->scene().camera.pivot;
            d.list.push_back(std::move(m));
            d.finish();
            d.visible = true;
            select_marker(d, d.list.size() - 1, false);
            d.reveal = true;
        };
        const int pressed = button_row({{"Seat", "Add a seat marker"},
                                        {"Exit", "Add an exit marker"},
                                        {"Equip", "Add an equipment marker"},
                                        {"Sync", "Set the vehicle's seat count and equipment flags from the markers",
                                         nullptr, lights_ && !d.list.empty()}});
        constexpr const char* kSlots[] = {"Seat", "Exit", "Equipment"};
        if (pressed >= 0 && pressed < 3) {
            add_slot(kSlots[pressed]);
        }
        if (lights_ && !d.list.empty()) {
            if (pressed == 3) {
                int seats = 0;
                std::uint32_t equip_flags = 0;
                const std::pair<const char*, std::uint32_t> kMap[] = {
                    {"extinguisher", 1u << 16}, {"shears", 1u << 17},       {"chainsaw", 1u << 18},
                    {"hose", 1u << 19},         {"jumppad", 1u << 20},      {"roadblock", 1u << 21},
                    {"flashgrenade", 1u << 22}, {"axe", 1u << 23},
                };
                for (const auto& mk : d.list) {
                    const std::string lo = vfs::fold_case(mk.name);
                    if (lo.starts_with("seat")) {
                        ++seats;
                    }
                    for (const auto& [item, count] : mk.equipment) {
                        if (count <= 0) continue;
                        const std::string ilo = vfs::fold_case(item);
                        for (const auto& [tok, flag] : kMap) {
                            if (ilo.find(tok) != std::string::npos) {
                                equip_flags |= flag;
                            }
                        }
                    }
                }
                if (lights_->sync_vehicle_slots(seats, equip_flags)) {
                    log_.add("Synced vehicle seats and equipment flags from markers");
                }
            }
        }
    }
    if (!view_is_map_ || d.expanded || !query.empty()) {
        for (std::size_t i = 0; i < d.list.size(); ++i) {
            auto& m = d.list[i];
            if (!query.empty() && vfs::fold_case(m.name).find(query) == std::string::npos) continue;
            ImGui::PushID(static_cast<int>(i));
            const bool chosen = std::find(d.selected.begin(), d.selected.end(), i) != d.selected.end();
            const bool primary = chosen && i == d.selected.back();
            if (view_is_map_) {
                ImGui::Indent();
                bool shown = !m.hidden, locked = m.locked;
                ImGui::BeginDisabled(d.drag.has_value() || d.modal.has_value());
                if (object_flags(shown, locked, primary)) {
                    d.begin();
                    m.hidden = !shown;
                    m.locked = locked;
                    d.finish();
                    if (!d.active) select_marker(d, i, false);
                }
                ImGui::EndDisabled();
            }
            const auto* name = m.name.empty() ? "(unnamed)" : m.name.c_str();
            const bool clicked = view_is_map_ ? map_row(name, chosen, m.hidden)
                                              : prototype_row(name, chosen, m.hidden);
            if (clicked) {
                select_marker(d, i, ImGui::GetIO().KeyCtrl);
                if (ImGui::IsMouseDoubleClicked(0)) view_->scene().camera.pivot = m.position;
            }
            ui_mark("markers.row." + std::to_string(i));
            ImGui::SetItemTooltip("%s", name);
            if (d.reveal && primary) ImGui::SetScrollHereY();
            if (view_is_map_) ImGui::Unindent();
            ImGui::PopID();
        }
    }
    d.reveal = false;
    ImGui::PopID();
}

void EditorApp::marker_inspector(MarkerDraft& d) {
    ImGui::SeparatorText("Position marker");
    ImGui::PushID("marker_inspector");
    const auto index = d.selected.back();
    auto& m = d.list[index];
    auto& pivot = view_->scene().camera.pivot;
    if (d.selected.size() > 1) {
        ImGui::TextDisabled("%zu selected. Fields edit the primary marker.", d.selected.size());
    }
    if (!view_is_map_) {
        bool shown = !m.hidden, locked = m.locked;
        ImGui::BeginDisabled(d.drag.has_value() || d.modal.has_value());
        const bool changed = ImGui::Checkbox("Visible", &shown);
        ui_mark("outliner.visible");
        ImGui::SameLine();
        if (ImGui::Checkbox("Locked", &locked) || changed) {
            d.begin();
            m.hidden = !shown;
            m.locked = locked;
            d.finish();
        }
        ui_mark("outliner.locked");
        ImGui::EndDisabled();
    }
    if (m.locked) {
        ImGui::TextDisabled("Locked");
        help("L unlocks it.");
        ui_mark("markers.locked");
    }
    // Only copy the edited row until the first change in this gesture.
    Marker old = m;
    ImGui::BeginDisabled(m.locked || d.modal.has_value() || d.drag.has_value());
    ImGui::PushID(static_cast<int>(index));
    auto field = [](const char* label, std::string& value) {
        std::vector<char> buf(value.begin(), value.end());
        buf.resize(buf.size() + 256);
        if (ImGui::InputText(prop(label), buf.data(), buf.size())) value = buf.data();
    };
    field("Name", m.name);
    ui_mark("markers.name");
    if (m.name.empty() || std::count_if(d.list.begin(), d.list.end(),
                                        [&](const Marker& other) { return other.name == m.name; }) > 1) {
        ImGui::TextDisabled("Bad name");
        help("Markers are not saved until every name is set and unique.");
    }
    switch (button_row({{"Focus", "Turn the view round this marker"},
                        {"Move here", "Put it in the middle of the view"},
                        {"Face center", "Turn it to the middle of the view"}})) {
    case 0: pivot = m.position; break;
    case 1: m.position = pivot; break;
    case 2:
        m.yaw = std::atan2(pivot.y - m.position.y, pivot.x - m.position.x) * 180.f / std::numbers::pi_v<float>;
        break;
    default: break;
    }
    constexpr float unit = model::kUnitsPerMetre;
    float xyz[] = {m.position.x / unit, m.position.y / unit, m.position.z / unit};
    if (ImGui::DragFloat3(prop("Position"), xyz, .01f, 0, 0, "%.2f"))
        m.position = {xyz[0] * unit, xyz[1] * unit, xyz[2] * unit};
    tip("X, Y and Z in metres");
    float angles[]{m.roll, m.tilt, m.yaw};
    if (ImGui::DragFloat3(prop("Rotation"), angles, 1.f, 0, 0, "%.1f")) {
        m.roll = angles[0];
        m.tilt = angles[1];
        m.yaw = angles[2];
    }
    float scale[]{m.scale.x, m.scale.y, m.scale.z};
    if (ImGui::DragFloat3(prop("Scale"), scale, .01f, .001f, 1000.f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
        m.scale = {scale[0], scale[1], scale[2]};
    if (view_is_map_ && wide_button("Drop to ground")) {
        if (const auto z = view_->terrain_height(m.position.x, m.position.y)) m.position.z = *z;
    }
    if (!view_is_map_ && ImGui::BeginCombo(prop("Door"), m.door.empty() ? "None" : m.door.c_str())) {
        if (ImGui::Selectable("None", m.door.empty())) m.door.clear();
        if (const auto prototype = view_->prototype(view_path_)) {
            std::set<std::string> attachments;
            for (const auto& part : prototype->parts) {
                if (!part.attachment.empty() && !part.model->mesh.morph_animations.empty())
                    attachments.insert(part.attachment);
            }
            static ImGuiTextFilter filter;
            filter.Draw("Filter");
            for (const auto& name : attachments) {
                if (filter.PassFilter(name.c_str()) &&
                    ImGui::Selectable(name.c_str(), name == vfs::fold_case(m.door))) m.door = name;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SeparatorText("Equipment capacity");
    for (auto it = m.equipment.begin(); it != m.equipment.end();) {
        ImGui::PushID(it->first.c_str());
        ImGui::InputInt(prop(it->first.c_str(), remove_button_width()), &it->second);
        const bool remove = remove_button("Remove this item");
        it->second = std::clamp(it->second, 1, 65535);
        ImGui::PopID();
        if (remove) it = m.equipment.erase(it);
        else ++it;
    }
    ImGui::InputTextWithHint(prop("New item", button_width("Add") + ImGui::GetStyle().ItemSpacing.x), "Equipment ID",
                             d.item, sizeof(d.item));
    ImGui::SameLine();
    const bool taken = std::any_of(d.list.begin(), d.list.end(),
                                   [&](const Marker& other) { return other.equipment.contains(d.item); });
    ImGui::BeginDisabled(taken);
    if (ImGui::Button("Add") && *d.item) {
        m.equipment.emplace(d.item, 1);
        *d.item = 0;
    }
    ImGui::EndDisabled();
    if (taken) {
        help("A marker already has this equipment ID.");
    }
    ImGui::PopID();
    if (old != m && !d.before) {
        d.begin();
        d.before->list[index] = std::move(old);
    }
    if (!d.modal && !d.drag && !ImGui::IsAnyItemActive()) d.finish();
    if (button_row({{"Delete", "Remove (X, Delete or Backspace)", nullptr, true, true}}) == 0) marker_action(Action::Delete);
    ImGui::EndDisabled();
    ImGui::PopID();
}

bool EditorApp::marker_action(Action action) {
    auto* draft = marker_draft(true);
    if (!draft) return false;
    if (action == Action::UnhideAll) {
        draft->begin();
        for (auto& m : draft->list) m.hidden = false;
        draft->finish();
        return false; // also unhide map objects
    }
    if (!draft->active) return false;
    auto& d = *draft;
    if (d.drag || d.modal) return true;
    if (action == Action::Deselect || action == Action::Measure || action == Action::Place) {
        d.finish();
        d.selected.clear();
        d.placing = d.active = false;
        if (lights_) lights_->deselect_marker();
        return action == Action::Deselect;
    }
    if (action == Action::Undo || action == Action::Redo) {
        d.finish();
        auto& from = action == Action::Undo ? d.undo : d.redo;
        auto& to = action == Action::Undo ? d.redo : d.undo;
        if (!from.empty()) {
            to.push_back(static_cast<const MarkerState&>(d));
            static_cast<MarkerState&>(d) = std::move(from.back());
            from.pop_back();
            d.reveal = true;
        }
        return true;
    }
    if (action == Action::SelectAll) {
        d.selected.clear();
        for (std::size_t i = 0; i < d.list.size(); ++i) d.selected.push_back(i);
        return true;
    }
    if (action == Action::Paste && !marker_clip_.empty()) {
        d.begin();
        d.selected.clear();
        for (auto m : marker_clip_) {
            m.hidden = m.locked = false;
            unique_name(d.list, m);
            std::erase_if(m.equipment, [&](const auto& item) {
                return std::any_of(d.list.begin(), d.list.end(), [&](const Marker& other) {
                    return other.equipment.contains(item.first);
                });
            });
            d.selected.push_back(d.list.size());
            d.list.push_back(std::move(m));
        }
        d.reveal = true;
        d.finish();
        return true;
    }
    if (d.selected.empty()) return false;
    if (lights_ && lights_->vehicle()) {
        if (lights_->marker_tool_action(action)) return true;
    } else if (transform_action(action, tool_settings_.tool, tool_settings_.local)) return true;
    switch (action) {
    case Action::FrameSelection:
        view_->scene().camera.pivot = d.pivot();
        return true;
    case Action::NextObject:
    case Action::PreviousObject:
        select_marker(d, (d.selected.back() + (action == Action::NextObject ? 1 : d.list.size()-1)) %
                         d.list.size(), false);
        d.reveal = true;
        return true;
    case Action::Lock: {
        const bool lock = std::any_of(d.selected.begin(), d.selected.end(), [&](auto i) {
            return !d.list[i].locked;
        });
        d.begin();
        for (auto i : d.selected) d.list[i].locked = lock;
        d.finish();
        return true;
    }
    case Action::Hide:
        d.begin();
        for (auto i : d.selected) d.list[i].hidden = true;
        d.finish();
        return true;
    case Action::DropToSurface:
        d.begin();
        for (auto i : d.selected) {
            if (d.list[i].locked) continue;
            auto& p = d.list[i].position;
            if (const auto z = view_->terrain_height(p.x, p.y)) p.z = *z;
        }
        d.finish();
        return true;
    case Action::Duplicate:
    case Action::DuplicateGrab:
    case Action::Copy:
    case Action::Cut:
        marker_clip_.clear();
        for (auto i : d.selected)
            if (action != Action::Cut || !d.list[i].locked) marker_clip_.push_back(d.list[i]);
        if (action == Action::Copy) return true;
        if (action != Action::Cut) {
            marker_action(Action::Paste);
            if (action == Action::DuplicateGrab) marker_action(Action::ModalGrab);
            return true;
        }
        [[fallthrough]];
    case Action::Delete: {
        d.begin();
        auto remove = d.selected;
        std::sort(remove.rbegin(), remove.rend());
        for (auto i : remove) {
            if (d.list[i].locked) continue;
            d.list.erase(d.list.begin() + i);
            std::erase(d.selected, i);
            for (auto& j : d.selected) if (j > i) --j;
        }
        d.finish();
        return true;
    }
    case Action::ModalGrab:
    case Action::ModalRotate:
    case Action::ModalScale: {
        if (!d.movable()) return true;
        d.begin();
        const auto kind = action == Action::ModalGrab ? editor::ModalKind::Grab :
                          action == Action::ModalRotate ? editor::ModalKind::Rotate : editor::ModalKind::Scale;
        const auto mouse = ImGui::GetIO().MousePos;
        const bool local = lights_ && lights_->vehicle() ? lights_->marker_local() : tool_settings_.local;
        d.modal.emplace(kind, d.pivot(), local ? orientation(d.list[d.selected.back()]) : Mat3{},
                        Vec2{mouse.x-picture_from_.x, mouse.y-picture_from_.y});
        d.modal->keep_on_ground(view_is_map_);
        return true;
    }
    default:
        return false;
    }
}

ToolSettings EditorApp::marker_settings() const {
    ToolSettings settings = tool_settings_;
    if (lights_ && lights_->vehicle()) {
        settings.tool = lights_->marker_tool();
        settings.local = lights_->marker_local();
    }
    return settings;
}

bool EditorApp::marker_viewport(Vec2 from, Vec2 size) {
    auto* draft = marker_draft();
    if (!draft || !draft->error.empty()) return false;
    auto& d = *draft;
    if ((tools_ && (tools_->modal() || tools_->terrain_active() || tools_->placing() || tools_->areas().busy() || tool_settings_.measuring)) ||
        (lights_ && (lights_->modal() || lights_->placing()))) {
        d.placing = false;
        if (d.active && !d.drag && !d.modal) marker_action(Action::Deselect);
        return false;
    }
    const auto& io = ImGui::GetIO();
    const auto view = view_->view(size);
    const Vec2 mouse{io.MousePos.x - from.x, io.MousePos.y - from.y};
    const bool down = io.MouseDown[0];
    const bool pressed = ImGui::IsItemActivated() && down && !io.KeyAlt;
    const bool hover = ImGui::IsItemHovered();
    const auto settings = marker_settings();
    editor::Snapping snap;
    if (settings.snap != io.KeyCtrl) {
        snap = {settings.grid_m * editor::kUnitsPerMetre,
                settings.angle_degrees * std::numbers::pi_v<float> / 180.f, settings.scale_step};
    }
    if (d.placing) {
        if (ImGui::IsMouseClicked(1) || ImGui::IsKeyPressed(ImGuiKey_Escape)) d.placing = false;
        if (pressed) {
            if (auto pos = view_->terrain_at(mouse, size)) {
                pos->x = editor::snap(pos->x, snap.move);
                pos->y = editor::snap(pos->y, snap.move);
                pos->z = view_->terrain_height(pos->x, pos->y).value_or(pos->z);
                create_marker(d, *pos);
                d.placing = io.KeyShift;
                d.pressed = true;
            }
        }
        return true;
    }
    if (d.pressed) {
        d.pressed = down;
        return true;
    }
    if (d.modal || d.drag) {
        const auto input = d.modal ? modal_input(*d.modal) :
            (ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsMouseClicked(1)) ? ModalInput::Cancel :
            down ? ModalInput::Running : ModalInput::Confirm;
        if (input != ModalInput::Cancel && (d.modal || io.MouseDragMaxDistanceSqr[0] >= 16)) {
            const auto motion = d.modal ? d.modal->motion(view, mouse, snap) : d.drag->motion(view, mouse, snap);
            d.transform(motion, d.modal ? d.modal->pivot() : d.drag->gizmo().pivot);
            if (view_is_map_ && settings.follow && motion.move.z == 0 && motion.move != Vec3{}) {
                for (auto i : d.selected) {
                    if (d.list[i].locked || d.list[i].hidden) continue;
                    const auto old = d.before->list[i].position;
                    auto& p = d.list[i].position;
                    const auto a = view_->terrain_height(old.x, old.y);
                    const auto b = view_->terrain_height(p.x, p.y);
                    if (a && b) p.z += *b - *a;
                }
            }
        }
        if (input != ModalInput::Running) {
            d.finish(input == ModalInput::Confirm);
            d.pressed = down;
        }
        return true;
    }
    d.hover = editor::Handle::None;
    if (!d.visible || d.list.empty()) return false;
    if (hover && d.movable() && settings.tool != editor::Tool::Select) {
        const auto g = d.gizmo(view, settings);
        d.hover = editor::pick_handle(view, g, settings.tool, mouse, 14 * ImGui::GetFontSize() / 16);
        if (pressed && d.hover != editor::Handle::None) {
            d.begin();
            d.drag.emplace(view, g, settings.tool, d.hover, mouse);
            return true;
        }
    }
    if (pressed) {
        float closest = 100;
        std::optional<std::size_t> hit;
        for (std::size_t i = 0; i < d.list.size(); ++i) {
            if (d.list[i].hidden || d.list[i].locked) continue;
            const auto p = editor::project(view, d.list[i].position);
            if (!p) continue;
            const float dx = p->x - mouse.x, dy = p->y - mouse.y;
            const float dist = dx*dx + dy*dy;
            if (dist < closest) {
                hit = i;
                closest = dist;
            }
        }
        if (hit) {
            select_marker(d, *hit, io.KeyCtrl);
            d.reveal = d.pressed = true;
            return true;
        }
        d.box = mouse;
        if (!io.KeyCtrl) marker_action(Action::Deselect);
    }
    // Let the regular selection tool handle empty clicks and boxes without markers.
    if (tools_ && !down && !tools_->boxing()) d.box.reset();
    if (!down && d.box) {
        const auto a = *d.box;
        d.box.reset();
        if (io.MouseDragMaxDistanceSqr[0] >= 16) {
            bool add = io.KeyCtrl;
            for (std::size_t i = 0; i < d.list.size(); ++i) {
                if (d.list[i].hidden || d.list[i].locked) continue;
                auto p = editor::project(view, d.list[i].position);
                if (p && p->x >= std::min(a.x, mouse.x) && p->x <= std::max(a.x, mouse.x) &&
                    p->y >= std::min(a.y, mouse.y) && p->y <= std::max(a.y, mouse.y)) {
                    select_marker(d, i, add);
                    add = true;
                    d.reveal = true;
                }
            }
            if (d.reveal) {
                if (tools_) tools_->cancel();
                return true;
            }
        }
    }
    return false;
}

void EditorApp::draw_markers(ImDrawList& draw, Vec2 from, Vec2 size) {
    auto* d = marker_draft();
    if (!d || !d->visible || !d->error.empty()) return;
    const auto view = view_->view(size);
    draw.PushClipRect({from.x, from.y}, {from.x+size.x, from.y+size.y}, true);
    for (std::size_t i = 0; i < d->list.size(); ++i) {
        const auto& m = d->list[i];
        if (m.hidden) continue;
        const auto p = editor::project(view, m.position);
        if (!p) continue;
        const bool selected = std::find(d->selected.begin(), d->selected.end(), i) != d->selected.end();
        const auto color = selected ? IM_COL32(255,195,40,255) : IM_COL32(60,235,255,255);
        const ImVec2 start(from.x+p->x, from.y+p->y);
        const auto axes = orientation(m);
        const auto line = [&](int axis, float length, ImU32 tint) {
            const Vec3 delta = editor::object_axis(axes, axis) * length;
            if (auto end = editor::project(view, m.position + delta))
                draw.AddLine(start, {from.x+end->x,from.y+end->y}, tint, 2);
        };
        line(0, 35*m.scale.x, color);
        if (selected) {
            line(1, 15*m.scale.y, IM_COL32(80,230,110,255));
            line(2, 15*m.scale.z, IM_COL32(90,145,250,255));
        }
        draw.AddCircleFilled(start, 5, color);
        draw.AddText({start.x+7,start.y-16}, color, m.name.c_str());
        ui_mark_at("marker." + m.name, start.x, start.y);
    }
    const auto settings = marker_settings();
    if (d->placing) {
        draw.AddText({from.x+10, from.y+34}, IM_COL32_WHITE, "Click terrain to place marker  |  Esc to cancel");
    } else if (d->modal) {
        draw_modal_axes(draw, from, view, *d->modal);
    } else if (d->movable() && settings.tool != editor::Tool::Select) {
        draw_transform_gizmo(draw, from, view, d->gizmo(view, settings), settings.tool,
                             d->drag ? d->drag->handle() : d->hover);
    }
    draw.PopClipRect();
}

} // namespace oe::editor_app

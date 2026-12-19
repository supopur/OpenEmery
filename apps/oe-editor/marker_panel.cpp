#include "editor_app.hpp"
#include "oe/editor/file_io.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <numbers>
#include <set>
#include "oe/vfs/path.hpp"

namespace oe::editor_app {

EditorApp::MarkerDraft* EditorApp::marker_draft(bool include_closed) {
    if ((!show_markers_ && !include_closed) || !view_ || !workspace_ || !workspace_->project ||
        view_path_.empty() || (!view_is_map_ && !can_edit_lights())) return nullptr;
    const auto path = codec::native::marker_path(view_path_);
    const auto key = workspace_->project->folder().string() + ":" + path;
    if (include_closed && !marker_drafts_.contains(key)) return nullptr;
    auto [it, fresh] = marker_drafts_.try_emplace(key);
    auto& d = it->second;
    if (fresh) {
        if (const auto bytes = workspace_->files.read(path)) {
            auto result = codec::native::read_markers({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
            if (!result) d.error = result.error().message;
            else d.previous = d.saved = d.list = std::move(*result);
        }
    }
    return &d;
}

bool EditorApp::save_markers(MarkerDraft& d) {
    const auto path = codec::native::marker_path(view_path_);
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
    if (auto result = editor::write_file_atomic(file, ByteView(
            reinterpret_cast<const std::uint8_t*>(text.data()), text.size())); !result) {
        log_.add(result.error().message);
        return false;
    }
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
        draft->previous = draft->list = draft->saved;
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

void EditorApp::marker_panel() {
    if (!show_markers_) return;
    ImGui::SetNextWindowSize({360, 510}, ImGuiCond_FirstUseEver);
    auto* draft = marker_draft();
    const auto flags = draft && draft->list != draft->saved ? ImGuiWindowFlags_UnsavedDocument : 0;
    if (!ImGui::Begin("Position markers", &show_markers_, flags)) {
        ImGui::End();
        return;
    }
    if (!draft || !draft->error.empty()) {
        ImGui::TextWrapped("%s", draft ? draft->error.c_str() : "Open a map or prototype in a mod project.");
        ImGui::End();
        return;
    }
    auto& d = *draft;
    const auto path = codec::native::marker_path(view_path_);
    ImGui::TextWrapped("%s", path.c_str());
    if (ImGui::Button("Save markers")) save_markers(d);
    auto history = [&](const char* label, auto& src, auto& dst) {
        ImGui::SameLine();
        ImGui::BeginDisabled(src.empty());
        if (ImGui::Button(label)) {
            dst.push_back(std::move(d.list));
            d.list = std::move(src.back());
            src.pop_back();
            d.previous = d.list;
        }
        ImGui::EndDisabled();
    };
    history("Undo", d.undo, d.redo);
    history("Redo", d.redo, d.undo);
    auto& pivot = view_->scene().camera.pivot;

    ImGui::TextWrapped("Pan to position the center cross. Save markers separately before quitting.");
    if (ImGui::Button("Add at center")) {
        d.selected = static_cast<int>(d.list.size());
        auto& m = d.list.emplace_back();
        int suffix = d.selected;
        do {
            m.name = "POS_" + std::to_string(++suffix);
        } while (std::any_of(d.list.begin(), d.list.end() - 1, [&](const auto& other) {
            return other.name == m.name;
        }));
        m.position = pivot;
    }
    if (ImGui::BeginListBox("##markers", {-1, 110})) {
        for (int i = 0; i < static_cast<int>(d.list.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(d.list[i].name.c_str(), i == d.selected)) d.selected = i;
            ImGui::PopID();
        }
        ImGui::EndListBox();
    }
    if (d.selected >= 0 && d.selected < static_cast<int>(d.list.size())) {
        auto& m = d.list[d.selected];
        auto field = [](const char* label, std::string& value) {
            std::vector<char> buf(value.begin(), value.end());
            buf.resize(buf.size() + 256);
            if (ImGui::InputText(label, buf.data(), buf.size())) value = buf.data();
        };
        field("Name", m.name);
        if (ImGui::Button("Focus")) pivot = m.position;
        ImGui::SameLine();
        if (ImGui::Button("Move here")) m.position = pivot;
        ImGui::SameLine();
        if (ImGui::Button("Face center"))
            m.yaw = std::atan2(pivot.y - m.position.y, pivot.x - m.position.x) * 180.f / std::numbers::pi_v<float>;
        float xyz[] = {m.position.x, m.position.y, m.position.z};
        if (ImGui::DragFloat3("Position", xyz, .25f)) m.position = {xyz[0], xyz[1], xyz[2]};
        ImGui::DragFloat("Yaw (deg)", &m.yaw, 1.f);
        if (view_is_map_ && ImGui::Button("Snap Z to terrain")) {
            if (const auto z = view_->terrain_height(m.position.x, m.position.y)) m.position.z = *z;
        }
        if (!view_is_map_ && ImGui::BeginCombo("Door", m.door.empty() ? "None" : m.door.c_str())) {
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
            const bool remove = ImGui::SmallButton("X");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(88);
            ImGui::InputInt(it->first.c_str(), &it->second);
            it->second = std::clamp(it->second, 1, 65535);
            ImGui::PopID();
            if (remove) it = m.equipment.erase(it);
            else ++it;
        }
        ImGui::InputTextWithHint("##item", "Equipment ID", d.item, sizeof(d.item));
        ImGui::SameLine();
        if (ImGui::Button("Add item") && *d.item) {
            m.equipment.emplace(d.item, 1);
            *d.item = 0;
        }
        if (ImGui::Button("Delete marker")) d.list.erase(d.list.begin() + d.selected);
    }
    if (d.list != d.previous) {
        if (d.undo.size() >= 64) d.undo.erase(d.undo.begin());
        d.undo.push_back(std::move(d.previous));
        d.previous = d.list;
        d.redo.clear();
    }
    ImGui::End();
}

void EditorApp::draw_markers(ImDrawList& draw, Vec2 from, Vec2 size) {
    auto* d = marker_draft();
    if (!d) return;
    const auto view = view_->view(size);
    const ImVec2 c(from.x + size.x / 2, from.y + size.y / 2);
    draw.AddLine({c.x-7,c.y}, {c.x+7,c.y}, IM_COL32_WHITE);
    draw.AddLine({c.x,c.y-7}, {c.x,c.y+7}, IM_COL32_WHITE);
    int i = 0;
    for (const auto& m : d->list) {
        const auto color = i++ == d->selected ? IM_COL32(255,195,40,255) : IM_COL32(60,235,255,255);
        const auto p = editor::project(view, m.position);
        if (!p) continue;
        const float a = m.yaw * (std::numbers::pi_v<float> / 180.f);
        const auto end = editor::project(view, {m.position.x + 35*std::cos(a), m.position.y + 35*std::sin(a), m.position.z});
        const ImVec2 start(from.x+p->x, from.y+p->y);
        draw.AddCircleFilled(start, 5, color);
        if (end) draw.AddLine(start, {from.x+end->x,from.y+end->y}, color, 3);
        draw.AddText({start.x+7,start.y-16}, color, m.name.c_str());
    }
}

} // namespace oe::editor_app

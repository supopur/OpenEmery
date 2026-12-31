// The editor's side of materials: the material window, what the asset browser asks for, what is
// dragged onto the picture, and drawing again what a written material changes (docs/editor.md
// "Materials").

#include "editor_app.hpp"

#include "picture_picker.hpp"
#include "widgets.hpp"

#include "oe/codec/native/material.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/map_commands.hpp"
#include "oe/editor/material_document.hpp"
#include "oe/editor/project.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <system_error>

namespace oe::editor_app {
namespace {

std::string payload_text(const ImGuiPayload& p) {
    return std::string(static_cast<const char*>(p.Data), static_cast<std::size_t>(p.DataSize));
}

} // namespace

MaterialPanel* EditorApp::materials() {
    if (!materials_ && workspace_) {
        materials_ = std::make_unique<MaterialPanel>(renderer_, *workspace_, log_);
    }
    return materials_.get();
}

void EditorApp::drop_files(std::vector<std::filesystem::path> files) {
    if (!files.empty()) {
        dropped_ = std::move(files.front()); // one card at a time; a folder holds a whole set
    }
}

void EditorApp::choose_material_source(bool folder) {
    (void)renderer_.take_chosen_folder(); // an answer nobody waited for
    picking_material_ = true;
    if (folder) {
        renderer_.choose_folder({});
    } else {
        renderer_.choose_file({}, "Materials", "zip;png;jpg;jpeg;exr;tga");
    }
}

// The answer of the dialog above: before the other dialogs look for theirs.
void EditorApp::take_material_choice() {
    if (!picking_material_) {
        return;
    }
    if (auto chosen = renderer_.take_chosen_folder()) {
        dropped_ = std::filesystem::path(std::u8string(chosen->begin(), chosen->end()));
        picking_material_ = false;
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || package_.is_open() || dialog_ != Dialog::None) {
        picking_material_ = false; // closed without a choice: the next answer is another's
    }
}

void EditorApp::materials_frame() {
    if (!workspace_) {
        return;
    }
    if (const auto wanted = browser_.take_material()) {
        using Kind = MaterialRequest::Kind;
        switch (wanted->kind) {
        case Kind::Open:
            materials()->open(wanted->path);
            break;
        case Kind::New:
            materials()->create(wanted->path);
            break;
        case Kind::Variant:
            materials()->create({}, wanted->path);
            break;
        case Kind::FromTexture: {
            std::filesystem::path disk;
            const vfs::ParsedPath parsed = vfs::parse(wanted->path);
            for (auto root = workspace_->roots.rbegin(); root != workspace_->roots.rend(); ++root) {
                const auto at = editor::file_in_folder(root->folder, parsed.path);
                std::error_code error;
                if (!at.empty() && std::filesystem::is_regular_file(at, error)) {
                    disk = at;
                    break;
                }
            }
            if (disk.empty()) {
                log_.add(wanted->path + ": not found");
            } else {
                materials()->import_texture(wanted->path, disk);
            }
            break;
        }
        case Kind::Import:
            choose_material_source(false);
            break;
        case Kind::ImportFolder:
            choose_material_source(true);
            break;
        }
    }
    if (!dropped_.empty()) {
        materials()->import_source(std::exchange(dropped_, {}));
    }
    if (!materials_) {
        return;
    }
    materials_->draw();
    if (const std::string created = materials_->take_created(); !created.empty()) {
        browser_.select(created);
        show_assets();
    }
    if (const std::vector<std::string> saved = materials_->take_saved(); !saved.empty()) {
        materials_written(saved);
    }
}

void EditorApp::materials_written(std::vector<std::string> paths) {
    // Variants and layered materials show the one that was written.
    if (workspace_->index) {
        const editor::AssetIndex& index = *workspace_->index;
        for (std::size_t i = 0; i < paths.size() && paths.size() < 1000; ++i) {
            const std::size_t at = index.find(paths[i]);
            if (at >= index.size()) {
                continue;
            }
            for (const std::uint32_t user : index.assets()[at].used_by) {
                const editor::Asset& a = index.assets()[user];
                if (a.kind == model::AssetKind::Material &&
                    std::find(paths.begin(), paths.end(), a.path) == paths.end()) {
                    paths.push_back(a.path);
                }
            }
        }
    }
    for (const std::string& path : paths) {
        workspace_->thumbnails->forget(path);
    }
    workspace_->rescan();
    if (view_ && view_->document()) {
        view_->refresh_materials(paths);
    } else if (view_ && !view_path_.empty()) {
        if (const std::string model = view_->shown_model(); !model.empty()) {
            reimport_model(model); // loaded again, with the camera kept
        }
    }
}

void EditorApp::ask_before_materials(std::function<void()> then) {
    if (materials_ && materials_->dirty()) {
        materials_->guard(std::move(then));
    } else {
        then();
    }
}

// Writes the slot list and shows the model with it; `disk` is in the mod, `file` its path there.
void EditorApp::apply_slots(const SlotEdit& edit, const std::optional<std::string>& text) {
    if (materials_) {
        materials_->stop_reading(); // the preview is loaded again, which reads the files anew
    }
    if (auto r = editor::write_slot_file(edit.disk, text); !r) {
        log_.add(edit.file + ": " + r.error().message);
        return;
    }
    workspace_->live->add(edit.file, edit.disk);
    workspace_->rescan();
    reimport_model(edit.model);
}

bool EditorApp::slot_history(Action action) {
    if (!view_ || view_->document() || lights_ || slot_view_ != view_path_) {
        return false;
    }
    auto& from = action == Action::Undo ? slot_undo_ : slot_redo_;
    auto& to = action == Action::Undo ? slot_redo_ : slot_undo_;
    if (from.empty()) {
        return false;
    }
    const SlotEdit edit = from.back();
    from.pop_back();
    apply_slots(edit, action == Action::Undo ? edit.before : edit.after);
    to.push_back(edit);
    return true;
}

// Puts `material` on a surface of a model: every instance of it changes.
void EditorApp::set_slot(const MaterialTarget& target, const std::string& material) {
    const editor::Project* project = workspace_->project.get();
    if (!project || project->read_only()) {
        log_.add("open a mod to set materials");
        return;
    }
    SlotEdit edit;
    edit.model = target.model;
    edit.file = vfs::parse(target.model).path + std::string(codec::native::kSlotsSuffix);
    edit.disk = editor::file_in_folder(project->folder(), edit.file);
    if (edit.disk.empty()) {
        log_.add(edit.file + ": not a file name");
        return;
    }
    std::optional<Bytes> before; // what the new text starts from: the mod's file, else one below
    std::error_code error;
    if (std::filesystem::exists(edit.disk, error)) {
        auto read = editor::read_file(edit.disk);
        if (!read) {
            log_.add(edit.file + ": " + read.error().message);
            return;
        }
        before = std::move(*read);
        edit.before = std::string(before->begin(), before->end());
    } else if (workspace_->files.exists(edit.file)) {
        if (auto read = workspace_->files.read(edit.file)) {
            before = std::move(*read);
        }
    }
    auto text = editor::with_material_slot(before, target.name, target.index, material);
    if (!text) {
        log_.add(edit.file + ": " + text.error().message);
        return;
    }
    edit.after = std::move(*text);
    if (view_->document()) {
        // A step of the map's history; the view loads the model again when it hears of it.
        workspace_->live->add(edit.file, edit.disk);
        view_->history()->push(editor::set_material_slots(edit.disk, target.model, edit.before, edit.after,
                                                          "Set material"));
        view_->history()->seal();
        workspace_->rescan();
    } else {
        if (slot_view_ != view_path_) {
            slot_view_ = view_path_;
            slot_undo_.clear();
        }
        slot_redo_.clear();
        apply_slots(edit, edit.after);
        slot_undo_.push_back(std::move(edit));
    }
}

// Right after the viewport's item: a material or picture dragged over the picture.
void EditorApp::material_drop(Vec2 from, Vec2 size) {
    drop_target_.reset();
    if (lights_ || !view_ || !view_->loaded() || !ImGui::BeginDragDropTarget()) {
        return;
    }
    constexpr ImGuiDragDropFlags kPeek =
        ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect;
    const ImGuiPayload* material = ImGui::AcceptDragDropPayload(kMaterialPayload, kPeek);
    const ImGuiPayload* payload = material ? material : ImGui::AcceptDragDropPayload(kTexturePayload, kPeek);
    if (payload) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        auto target = view_->material_target({mouse.x - from.x, mouse.y - from.y}, size);
        std::string value = payload_text(*payload);
        if (target && !material) { // a picture: only surfaces take one, by the name they store
            value = target->polygon ? surface_picture_name(value) : std::string();
            if (value.empty()) {
                target.reset();
            }
        }
        if (material && tools_ && tools_->painting_ground()) {
            target.reset(); // the brush is out: a ball is for the brush, whatever lies under the pointer
        }
        if (!target && material && tools_ && payload->IsDelivery() &&
            view_->terrain_at({mouse.x - from.x, mouse.y - from.y}, size)) {
            tools_->paint_with(value); // open ground: paint with it
        }
        if (target) {
            drop_target_ = target;
            if (payload->IsDelivery()) {
                drop_target_.reset();
                if (!target->polygon) {
                    set_slot(*target, value);
                } else if (tools_) {
                    tools_->edit().edit_entities(
                        {target->element},
                        [&](model::MapEntity& e) { editor::set_surface_texture(e, value); }, "Set material");
                }
            }
        }
    }
    ImGui::EndDragDropTarget();
}

// What the dragged material would be put on.
void EditorApp::draw_drop_target(ImDrawList& draw, Vec2 from, Vec2 size) {
    if (!drop_target_ || !view_ || !ImGui::GetDragDropPayload()) {
        return;
    }
    const editor::PickView view = view_->view(size);
    const ImU32 line = IM_COL32(255, 200, 60, 255), fill = IM_COL32(255, 200, 60, 60);
    const auto screen = [&](Vec3 p) -> std::optional<ImVec2> {
        const auto at = editor::project(view, p);
        return at ? std::optional(ImVec2(from.x + at->x, from.y + at->y)) : std::nullopt;
    };
    draw.PushClipRect({from.x, from.y}, {from.x + size.x, from.y + size.y}, true);
    const auto& outline = drop_target_->outline;
    for (std::size_t i = 0; i < outline.size(); ++i) {
        const auto a = screen(outline[i]), b = screen(outline[(i + 1) % outline.size()]);
        if (a && b) {
            draw.AddLine(*a, *b, line, 3);
        }
    }
    for (const auto& triangle : drop_target_->triangles) {
        const auto a = screen(triangle[0]), b = screen(triangle[1]), c = screen(triangle[2]);
        if (a && b && c) {
            draw.AddTriangleFilled(*a, *b, *c, fill);
        }
    }
    draw.PopClipRect();
    if (!drop_target_->polygon) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const std::string name =
            drop_target_->name.empty() ? std::to_string(drop_target_->index) : drop_target_->name;
        plate_text(draw, ImVec2(mouse.x + 16, mouse.y - ImGui::GetFrameHeight()), IM_COL32(230, 230, 230, 255),
                   name.c_str());
    }
}

} // namespace oe::editor_app

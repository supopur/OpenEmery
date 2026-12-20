#include "asset_browser.hpp"

#include "map_tools.hpp" // the drag and drop payload
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/file_io.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>

namespace oe::editor_app {
namespace {

std::string_view folder_of(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}

struct Kind {
    model::AssetKind kind;
    const char* one;
    const char* many;
};
constexpr Kind kKinds[] = {{model::AssetKind::Prototype, "Prototype", "Prototypes"},
                           {model::AssetKind::Model, "Model", "Models"},
                           {model::AssetKind::Texture, "Texture", "Textures"},
                           {model::AssetKind::Sound, "Sound", "Sounds"},
                           {model::AssetKind::Map, "Map", "Maps"}};

const char* kind_name(model::AssetKind kind) {
    return kKinds[static_cast<std::size_t>(kind)].one;
}

} // namespace

void AssetBrowser::set_query(const std::string& query) {
    std::snprintf(query_.data(), query_.size(), "%s", query.c_str());
    dirty_ = true;
}

void AssetBrowser::draw(Workspace* workspace) {
    if (!workspace || workspace->roots.empty()) {
        ImGui::TextDisabled("No files");
        help("Start with the game's folder (oe-editor <game dir>), or open a mod.");
        return;
    }
    toolbar(*workspace);
    if (!workspace->index) {
        ImGui::TextDisabled("Listing...");
        return;
    }
    if (dirty_ || shown_ != workspace->index) {
        shown_ = workspace->index;
        const auto from = std::chrono::steady_clock::now();
        shown_->search(query_.data(), kinds_, from_, results_);
        search_ms_ =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        dirty_ = false;
    }
    const float width = ImGui::GetContentRegionAvail().x;
    const float side =
        std::clamp(width * 0.3f, 180 * ImGui::GetStyle().FontScaleDpi, 420 * ImGui::GetStyle().FontScaleDpi);
    grid(*workspace, width - side - ImGui::GetStyle().ItemSpacing.x);
    ImGui::SameLine();
    if (ImGui::BeginChild("details", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        details(*workspace);
    }
    ImGui::EndChild();
}

void AssetBrowser::toolbar(const Workspace& workspace) {
    const float em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(std::min(14 * em, ImGui::GetContentRegionAvail().x));
    if (ImGui::InputTextWithHint("##search", "Search", query_.data(), query_.size())) {
        dirty_ = true;
    }
    for (const Kind& k : kKinds) {
        same_line_if_fits(checkbox_width(k.many));
        dirty_ |= ImGui::CheckboxFlags(k.many, &kinds_, editor::asset_kind_bit(k.kind));
    }
    same_line_if_fits(8 * em);
    ImGui::SetNextItemWidth(8 * em);
    int from = static_cast<int>(from_);
    if (ImGui::Combo("##from", &from, "Mod + base\0Mod only\0Base only\0")) {
        from_ = static_cast<editor::AssetFrom>(from);
        dirty_ = true;
    }
    if (!workspace.index) {
        return;
    }
    same_line_if_fits(ImGui::CalcTextSize("00000 of 00000").x);
    ImGui::TextDisabled("%zu of %zu", results_.size(), workspace.index->size());
    ImGui::SetItemTooltip("search: %.1f ms", search_ms_);
    if (!workspace.scan->done()) {
        same_line_if_fits(ImGui::CalcTextSize("refs 00000/00000").x);
        ImGui::TextDisabled("refs %zu/%zu", workspace.scan->read(), workspace.scan->total());
        tip("Reading what every file uses");
    }
}

void AssetBrowser::grid(Workspace& workspace, float width) {
    if (!ImGui::BeginChild("grid", ImVec2(width, 0))) {
        ImGui::EndChild();
        return;
    }
    const float em = ImGui::GetFontSize();
    const float picture = 6 * em, pad = 0.4f * em;
    const ImVec2 cell(picture + 2 * pad, picture + ImGui::GetTextLineHeight() + 2 * pad);
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    const int columns =
        std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + spacing.x) / (cell.x + spacing.x)));
    const int rows = (static_cast<int>(results_.size()) + columns - 1) / columns;
    const editor::AssetIndex& index = *shown_;

    ImGuiListClipper clipper;
    clipper.Begin(rows, cell.y + spacing.y);
    int target = -1;
    if (scroll_to_selected_ && workspace.scan->done()) {
        const std::size_t asset = index.find(selected_);
        const auto at = std::find(results_.begin(), results_.end(), asset);
        if (at != results_.end()) {
            target = static_cast<int>(at - results_.begin()) / columns;
            clipper.IncludeItemByIndex(target);
        }
        scroll_to_selected_ = false;
    }
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int column = 0; column < columns; ++column) {
                const std::size_t n = static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
                                      static_cast<std::size_t>(column);
                if (n >= results_.size()) {
                    break;
                }
                const std::uint32_t at = results_[n];
                const editor::Asset& a = index.assets()[at];
                if (column > 0) {
                    ImGui::SameLine();
                }
                ImGui::PushID(static_cast<int>(at));
                const ImVec2 from = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##cell", index.find(selected_) == at,
                                      ImGuiSelectableFlags_AllowDoubleClick, cell)) {
                    selected_ = a.path;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        if (a.kind == model::AssetKind::Map) {
                            open_map_ = editor::asset_vfs_path(a);
                        } else if (a.kind == model::AssetKind::Prototype || a.kind == model::AssetKind::Model) {
                            edit_ = editor::asset_vfs_path(a);
                        }
                    }
                }
                ui_mark("assets.cell." + a.path);
                // A prototype can be dragged into the viewport.
                if (a.kind == model::AssetKind::Prototype && ImGui::BeginDragDropSource()) {
                    const std::string path = editor::asset_vfs_path(a);
                    ImGui::SetDragDropPayload(kPrototypePayload, path.data(), path.size());
                    ImGui::TextUnformatted(std::string(a.name()).c_str());
                    ImGui::EndDragDropSource();
                }
                if (ImGui::IsItemVisible()) {
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    const ImVec2 a0(from.x + pad, from.y + pad), a1(a0.x + picture, a0.y + picture);
                    if (const std::uint64_t image = workspace.thumbnails->get(index, at)) {
                        draw->AddImage(ImTextureRef(static_cast<ImTextureID>(image)), a0, a1);
                    } else {
                        draw->AddRectFilled(a0, a1, ImGui::GetColorU32(ImGuiCol_FrameBg), pad);
                        const char* label = kind_name(a.kind);
                        const ImVec2 size = ImGui::CalcTextSize(label);
                        draw->AddText(ImVec2(a0.x + (picture - size.x) / 2, a0.y + (picture - size.y) / 2),
                                      ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
                    }
                    const std::string name(a.name());
                    ImGui::PushStyleColor(
                        ImGuiCol_Text,
                        ImGui::GetStyleColorVec4(a.broken ? ImGuiCol_TextDisabled : ImGuiCol_Text));
                    ellipsis_text(a0.x, a1.y, a1.x, name.c_str());
                    ImGui::PopStyleColor();
                    ImGui::SetItemTooltip("%s\n%s, %s", a.path.c_str(), kind_name(a.kind),
                                          a.mod ? "mod" : "base game");
                }
                ImGui::PopID();
            }
            if (row == target) {
                ImGui::SetScrollHereY();
            }
        }
    }
    ImGui::EndChild();
}

void AssetBrowser::links(const char* title, const editor::AssetIndex& index,
                         const std::vector<std::uint32_t>& assets) {
    ImGui::SeparatorText((std::string(title) + " (" + std::to_string(assets.size()) + ")").c_str());
    ImGui::PushID(title);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(assets.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const editor::Asset& a = index.assets()[assets[static_cast<std::size_t>(i)]];
            ImGui::PushID(i);
            if (ImGui::Selectable(std::string(a.name()).c_str())) {
                selected_ = a.path;
                scroll_to_selected_ = true;
            }
            ImGui::SetItemTooltip("%s", a.path.c_str());
            // Which of several of one name: its folder, unless it is the selected asset's own.
            if (const std::string_view in = folder_of(a.path); in != folder_of(selected_)) {
                const auto below = in.find('/'); // without "Prototypes", "Models" and so on
                const std::string shown(below == std::string_view::npos ? in : in.substr(below + 1));
                ImGui::SameLine();
                ImGui::TextDisabled("%s", shown.c_str());
            }
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}

void AssetBrowser::details(Workspace& workspace) {
    const editor::AssetIndex& index = *shown_;
    const std::size_t at = selected_.empty() ? index.size() : index.find(selected_);
    if (at >= index.size()) {
        ImGui::TextDisabled("No selection");
        return;
    }
    const editor::Asset& a = index.assets()[at];
    ImGui::TextWrapped("%s", std::string(a.name()).c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", a.path.c_str());
    ImGui::PopStyleColor();
    ImGui::TextDisabled("%s, %s, %llu KB", kind_name(a.kind), a.mod ? "mod" : "base game",
                        static_cast<unsigned long long>((a.size + 1023) / 1024));
    if (a.broken) {
        ImGui::TextDisabled("Unreadable");
        help(a.problem.c_str());
    }
    if (a.kind == model::AssetKind::Map) {
        if (ImGui::Button("Open map")) {
            open_map_ = editor::asset_vfs_path(a);
        }
        ui_mark("assets.open_map");
    }
    if (a.kind == model::AssetKind::Model) {
        if (ImGui::Button("Preview")) {
            edit_ = editor::asset_vfs_path(a);
        }
        ui_mark("assets.preview");
        const std::string folded = vfs::fold_case(a.path);
        if (folded.ends_with(".glb") || folded.ends_with(".gltf")) {
            const std::string stem = a.path.substr(0, a.path.find_last_of('.'));
            const std::string toml_rel = stem + ".import.toml";
            if (import_loaded_ != a.path) {
                import_loaded_ = a.path;
                import_settings_ = {};
                import_status_.clear();
                if (auto bytes = workspace.files.read(a.mod ? "mod:" + toml_rel : "base:" + toml_rel)) {
                    const std::string_view sv(reinterpret_cast<const char*>(bytes->data()), bytes->size());
                    if (auto parsed = codec::gltf::parse_import_settings(sv)) {
                        import_settings_ = *parsed;
                    } else {
                        import_status_ = parsed.error().message;
                    }
                }
            }
            ImGui::SeparatorText("glTF import");
            const bool writable = a.mod && workspace.project && !workspace.project->read_only();
            ImGui::BeginDisabled(!writable);
            ImGui::DragFloat("Scale", &import_settings_.scale, 0.5f, 0.01f, 1000.0f, "%.2f");
            ImGui::Checkbox("Y up (glTF standard)", &import_settings_.y_up);
            if (ImGui::Button("Apply & Reimport")) {
                const std::string text = codec::gltf::write_import_settings(import_settings_);
                const auto disk = workspace.project->folder() / std::filesystem::path(std::u8string(toml_rel.begin(), toml_rel.end()));
                if (auto saved = editor::write_file_atomic(
                        disk, ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()))) {
                    import_status_ = "Saved";
                    reimport_ = editor::asset_vfs_path(a);
                } else {
                    import_status_ = saved.error().message;
                }
            }
            ui_mark("assets.reimport");
            ImGui::EndDisabled();
            if (!import_status_.empty()) {
                ImGui::TextDisabled("%s", import_status_.c_str());
            }
        }
    }
    if (a.kind == model::AssetKind::Prototype) {
        if (ImGui::Button("Edit")) {
            edit_ = editor::asset_vfs_path(a);
        }
        ui_mark("assets.edit");
        tip("Open it on its own, to edit its lights (double-click)");
        ImGui::SameLine();
        if (ImGui::Button("Place")) {
            place_ = editor::asset_vfs_path(a);
        }
        ui_mark("assets.place");
        tip("Place it on the open map (P); or drag it into the viewport");
    }
    // Only in a mod project: in a legacy mod its own maps would lose it.
    if (a.mod && a.kind != model::AssetKind::Map && workspace.project && !workspace.project->read_only()) {
        if (ImGui::Button("Rename")) {
            rename_ = a.path;
        }
        ui_mark("assets.rename");
        tip("Rename the file; the mod's native maps follow");
    }
    if (!workspace.scan->done()) {
        ImGui::TextDisabled("Reading...");
        return;
    }
    links("Used by", index, a.used_by);
    links("Uses", index, a.uses);
    if (!a.missing.empty()) {
        ImGui::SeparatorText(("Missing (" + std::to_string(a.missing.size()) + ")").c_str());
        for (const std::uint32_t r : a.missing) {
            ImGui::TextWrapped("%s", a.references[r].c_str());
        }
    }
}

std::string AssetBrowser::selected_prototype(const Workspace& workspace) const {
    if (!workspace.index || selected_.empty()) {
        return {};
    }
    const std::size_t at = workspace.index->find(selected_);
    if (at >= workspace.index->size()) {
        return {};
    }
    const editor::Asset& a = workspace.index->assets()[at];
    return a.kind == model::AssetKind::Prototype ? editor::asset_vfs_path(a) : std::string();
}

} // namespace oe::editor_app

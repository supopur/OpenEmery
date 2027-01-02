#include "asset_browser.hpp"

#include "map_tools.hpp" // the drag and drop payload
#include "picture_picker.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/file_io.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <utility>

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
                           {model::AssetKind::Map, "Map", "Maps"},
                           {model::AssetKind::Material, "Material", "Materials"}};

// Under a picture: in its middle, or cut at the right if it is longer.
void centred_text(float left, float top, float right, const char* text) {
    const float spare = right - left - ImGui::CalcTextSize(text).x;
    ellipsis_text(left + std::max(0.0f, std::floor(spare / 2)), top, right, text);
}

const char* kind_name(model::AssetKind kind) {
    return kKinds[static_cast<std::size_t>(kind)].one;
}

} // namespace

void AssetBrowser::set_icon_size(float size) {
    icon_ = std::isfinite(size) ? std::clamp(size, 3.0f, 16.0f) : kIconSize;
}

void AssetBrowser::resize_icons(int step) {
    const float before = icon_;
    set_icon_size(step == 0 ? kIconSize : icon_ * (step > 0 ? 1.2f : 1 / 1.2f));
    keep_row_ = keep_row_ || icon_ != before;
}

// Cmd (Ctrl) with + and - or the wheel, over the browser or while it has the keyboard.
void AssetBrowser::icon_keys() {
    const ImGuiIO& io = ImGui::GetIO();
    const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    if (!io.KeyCtrl || (!over && !ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))) {
        return;
    }
    const auto pressed = [](ImGuiKey a, ImGuiKey b) { return ImGui::IsKeyPressed(a) || ImGui::IsKeyPressed(b); };
    if (pressed(ImGuiKey_Equal, ImGuiKey_KeypadAdd)) {
        resize_icons(1);
    } else if (pressed(ImGuiKey_Minus, ImGuiKey_KeypadSubtract)) {
        resize_icons(-1);
    } else if (pressed(ImGuiKey_0, ImGuiKey_Keypad0)) {
        resize_icons(0);
    }
    if (over && io.MouseWheel != 0) {
        const float before = icon_;
        set_icon_size(icon_ * std::exp(std::clamp(io.MouseWheel, -3.0f, 3.0f) * 0.12f));
        keep_row_ = keep_row_ || icon_ != before;
    }
}

void AssetBrowser::set_query(const std::string& query) {
    std::snprintf(query_.data(), query_.size(), "%s", query.c_str());
    if (!query.empty()) {
        folder_mode_ = false;
    }
    dirty_ = true;
}

void AssetBrowser::select(std::string path) {
    selected_ = std::move(path);
    scroll_to_selected_ = true;
    std::string in(folder_of(selected_));
    // A native map is one thing: it sits in the folder above its own.
    if (vfs::fold_case(selected_).ends_with("/map.toml")) {
        in = folder_of(in);
    }
    if (const auto colon = in.find(':'); colon != std::string::npos) {
        in.erase(0, colon + 1);
    }
    folder_ = std::move(in);
    reveal_ = true;
}

std::string AssetBrowser::prototype_folder() const {
    const std::string folded = vfs::fold_case(folder_);
    return folded == "prototypes" || folded.starts_with("prototypes/") ? folder_ : std::string();
}

void AssetBrowser::draw(Workspace* workspace) {
    if (!workspace || workspace->roots.empty()) {
        ImGui::TextDisabled("No files");
        help("Start with the game's folder (oe-editor <game dir>), or open a mod.");
        return;
    }
    icon_keys();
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
        folders_.build(*shown_, kinds_, from_);
        dirty_ = false;
    }
    const float scale = ImGui::GetStyle().FontScaleDpi * ImGui::GetStyle().FontScaleMain;
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    float width = ImGui::GetContentRegionAvail().x;
    const float side = std::clamp(width * 0.26f, 180 * scale, 380 * scale);
    if (folder_mode_) {
        const float left = std::clamp(width * 0.2f, 180 * scale, 300 * scale);
        tree(left);
        ImGui::SameLine();
        width -= left + spacing;
    }
    grid(*workspace, width - side - spacing);
    ImGui::SameLine();
    if (ImGui::BeginChild("details", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
        details(*workspace);
    }
    ImGui::EndChild();
}

void AssetBrowser::toolbar(const Workspace& workspace) {
    const float em = ImGui::GetFontSize();
    // One line: how to look, what for, which kinds and whose; the one button that makes something is
    // at the right end.
    const auto mode = [this](const char* label, bool folders, const char* hint) {
        if (toggle_button(label, folder_mode_ == folders)) {
            folder_mode_ = folders;
            scroll_to_selected_ = true;
        }
        ui_mark(std::string("assets.mode.") + label);
        tip(hint);
    };
    mode("Folders", true, "");
    ImGui::SameLine(0, 1);
    mode("Search", false, "");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(std::clamp(ImGui::GetContentRegionAvail().x * 0.22f, 9 * em, 20 * em));
    if (ImGui::InputTextWithHint("##search", "Search all files", query_.data(), query_.size())) {
        folder_mode_ = query_[0] == '\0' && folder_mode_;
        dirty_ = true;
    }
    ui_mark("assets.search");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(8 * em);
    int from = static_cast<int>(from_);
    if (ImGui::Combo("##from", &from, "Mod + base\0Mod only\0Base only\0")) {
        from_ = static_cast<editor::AssetFrom>(from);
        dirty_ = true;
    }
    tip("File source");
    const bool all = kinds_ == editor::kAllAssetKinds;
    same_line_if_fits(button_width("All"));
    if (toggle_button("All", all)) {
        kinds_ = editor::kAllAssetKinds;
        dirty_ = true;
        folder_mode_ = folder_mode_ || (left_folders_ && query_[0] == '\0');
        left_folders_ = false;
    }
    ui_mark("assets.kind.All");
    for (const Kind& k : kKinds) {
        if (const float room = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            ImGui::GetItemRectMax().x + 1 + button_width(k.many) <= room) {
            ImGui::SameLine(0, 1);
        }
        const unsigned bit = editor::asset_kind_bit(k.kind);
        if (toggle_button(k.many, !all && (kinds_ & bit) != 0)) {
            // A click shows that kind alone; with Shift it is added or taken away.
            kinds_ = ImGui::GetIO().KeyShift && !all ? kinds_ ^ bit : bit;
            kinds_ = kinds_ == 0 ? static_cast<unsigned>(editor::kAllAssetKinds) : kinds_;
            dirty_ = true;
            // Each material has a folder of its own: show all the balls at once, and go back afterwards.
            const bool balls = kinds_ == editor::asset_kind_bit(model::AssetKind::Material);
            if (balls && folder_mode_) {
                folder_mode_ = false;
                left_folders_ = true;
            } else if (!balls && left_folders_) {
                folder_mode_ = query_[0] == '\0';
                left_folders_ = false;
            }
        }
        ui_mark(std::string("assets.kind.") + k.many);
    }
    // With materials alone shown, the buttons make those.
    const bool materials = kinds_ == editor::asset_kind_bit(model::AssetKind::Material);
    const float make = materials ? button_width("New material") + button_width("Import") +
                                       ImGui::GetStyle().ItemSpacing.x
                                 : button_width("New prototype");
    same_line_if_fits(make);
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),
                                  ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - make));
    if (materials) {
        if (ImGui::Button("New material")) {
            ask_material(MaterialRequest::Kind::New);
        }
        ui_mark("assets.new_material");
        ImGui::SameLine();
        if (ImGui::Button("Import")) {
            ask_material(MaterialRequest::Kind::Import);
        }
        ui_mark("assets.import_material");
    } else {
        if (ImGui::Button("New prototype")) {
            new_ = NewPrefill{};
            new_->folder = folder_mode_ ? prototype_folder() : std::string();
        }
        ui_mark("assets.new");
    }
    if (!workspace.index) {
        return;
    }
    if (!folder_mode_) {
        same_line_if_fits(ImGui::CalcTextSize("00000 of 00000").x);
        ImGui::TextDisabled("%zu of %zu", results_.size(), workspace.index->size());
        ImGui::SetItemTooltip("search: %.1f ms", search_ms_);
    }
    if (!workspace.scan->done()) {
        same_line_if_fits(ImGui::CalcTextSize("refs 00000/00000").x);
        ImGui::TextDisabled("refs %zu/%zu", workspace.scan->read(), workspace.scan->total());
        tip("Indexing");
    }
}

void AssetBrowser::tree(float width) {
    if (ImGui::BeginChild("tree", ImVec2(width, 0), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const std::uint32_t child : folders_.folders()[0].folders) {
            tree_node(child);
        }
        reveal_ = false;
    }
    ImGui::EndChild();
}

void AssetBrowser::tree_node(std::uint32_t folder) {
    const editor::AssetFolder& f = folders_.folders()[folder];
    const std::uint32_t current = folders_.find(folder_);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (f.folders.empty()) {
        flags |= ImGuiTreeNodeFlags_Leaf;
    }
    if (folder == current) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    if (reveal_) {
        for (std::uint32_t up = folders_.folders()[current].parent; up != 0; up = folders_.folders()[up].parent) {
            if (up == folder) {
                ImGui::SetNextItemOpen(true);
            }
        }
    }
    if (f.mod) { // the mod's own stand out from the game's
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.82f, 1.0f, 1.0f));
    }
    ImGui::PushID(static_cast<int>(folder));
    const bool open = ImGui::TreeNodeEx("##folder", flags, "%s", f.name.c_str());
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        open_folder(f.path);
    }
    if (reveal_ && folder == current) {
        ImGui::SetScrollHereY();
    }
    ui_mark("assets.folder." + f.path);
    if (f.mod) {
        ImGui::PopStyleColor();
    }
    ImGui::SetItemTooltip("%s\n%zu files%s", f.path.c_str(), f.total, f.mod ? ", some from the mod" : "");
    if (open) {
        for (const std::uint32_t child : f.folders) {
            tree_node(child);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}

void AssetBrowser::breadcrumb() {
    const std::uint32_t current = folders_.find(folder_);
    std::vector<std::uint32_t> way;
    for (std::uint32_t at = current;; at = folders_.folders()[at].parent) {
        way.push_back(at);
        if (at == 0) {
            break;
        }
    }
    for (auto i = way.size(); i-- > 0;) {
        const editor::AssetFolder& f = folders_.folders()[way[i]];
        const char* label = way[i] == 0 ? "All" : f.name.c_str();
        if (i + 1 < way.size()) {
            ImGui::SameLine(0, 2);
            ImGui::TextDisabled("/");
            ImGui::SameLine(0, 2);
            same_line_if_fits(button_width(label));
        }
        ImGui::PushID(static_cast<int>(way[i]));
        if (ImGui::SmallButton(label)) {
            open_folder(f.path);
        }
        ui_mark("assets.crumb." + f.path);
        ImGui::PopID();
    }
}

void AssetBrowser::grid(Workspace& workspace, float width) {
    if (!ImGui::BeginChild("grid", ImVec2(width, 0))) {
        ImGui::EndChild();
        return;
    }
    const float em = ImGui::GetFontSize();
    const float picture = std::floor(icon_ * em), pad = 0.4f * em;
    const ImVec2 cell(picture + 2 * pad, picture + ImGui::GetTextLineHeight() + 2 * pad);
    const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
    if (folder_mode_) {
        breadcrumb();
        ImGui::Separator();
    }
    const editor::AssetFolder& open = folders_.folders()[folders_.find(folder_)];
    const std::vector<std::uint32_t>& assets = folder_mode_ ? open.assets : results_;
    const std::size_t subfolders = folder_mode_ ? open.folders.size() : 0;
    const std::size_t count = subfolders + assets.size();
    if (folder_mode_ && count == 0) {
        ImGui::TextDisabled("Empty");
        help("Nothing here passes the filters above.");
    }
    const int columns =
        std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + spacing.x) / (cell.x + spacing.x)));
    const int rows = (static_cast<int>(count) + columns - 1) / columns;
    const editor::AssetIndex& index = *shown_;

    // Another size keeps what was at the top there.
    const float row_height = cell.y + spacing.y, first = ImGui::GetCursorPosY();
    if (std::exchange(keep_row_, false)) {
        ImGui::SetScrollY(first + row_share_ * static_cast<float>(rows) * row_height);
    } else if (rows > 0) {
        row_share_ = std::max(0.0f, ImGui::GetScrollY() - first) / (static_cast<float>(rows) * row_height);
    }
    ImGuiListClipper clipper;
    clipper.Begin(rows, row_height);
    int target = -1;
    if (scroll_to_selected_ && workspace.scan->done()) {
        const std::size_t asset = index.find(selected_);
        const auto at = std::find(assets.begin(), assets.end(), asset);
        if (at != assets.end()) {
            target = static_cast<int>(subfolders + static_cast<std::size_t>(at - assets.begin())) / columns;
            clipper.IncludeItemByIndex(target);
        }
        scroll_to_selected_ = false;
    }
    std::uint32_t go = 0; // opened after the list, which it changes
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            for (int column = 0; column < columns; ++column) {
                const std::size_t n = static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
                                      static_cast<std::size_t>(column);
                if (n >= count) {
                    break;
                }
                if (column > 0) {
                    ImGui::SameLine();
                }
                if (n < subfolders) {
                    const std::uint32_t folder = open.folders[n];
                    ImGui::PushID(-1 - static_cast<int>(folder));
                    folder_cell(folder, picture, pad);
                    if (ImGui::IsItemClicked()) {
                        go = folder;
                    }
                    ImGui::PopID();
                } else {
                    const std::uint32_t at = assets[n - subfolders];
                    ImGui::PushID(static_cast<int>(at));
                    asset_cell(workspace, at, picture, pad);
                    ImGui::PopID();
                }
            }
            if (row == target) {
                ImGui::SetScrollHereY();
            }
        }
    }
    if (ImGui::BeginPopupContextWindow("grid menu",
                                       ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        material_menu_items();
        ImGui::EndPopup();
    }
    if (go != 0) {
        open_folder(folders_.folders()[go].path);
        ImGui::SetScrollY(0);
    }
    ImGui::EndChild();
}

void AssetBrowser::folder_cell(std::uint32_t folder, float picture, float pad) {
    const editor::AssetFolder& f = folders_.folders()[folder];
    const ImVec2 cell(picture + 2 * pad, picture + ImGui::GetTextLineHeight() + 2 * pad);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::Selectable("##cell", false, 0, cell);
    ui_mark("assets.tile." + f.path);
    if (ImGui::BeginPopupContextItem()) {
        const std::string folded = vfs::fold_case(f.path);
        if (ImGui::MenuItem("Open")) {
            open_folder(f.path);
        }
        if ((folded == "prototypes" || folded.starts_with("prototypes/")) &&
            ImGui::MenuItem("New prototype here...")) {
            new_ = NewPrefill{};
            new_->folder = f.path;
        }
        ImGui::EndPopup();
    }
    if (!ImGui::IsItemVisible()) {
        return;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 a0(from.x + pad, from.y + pad), a1(a0.x + picture, a0.y + picture);
    const ImU32 color = f.mod ? IM_COL32(90, 150, 200, 255) : IM_COL32(170, 140, 80, 255);
    // A folder: its tab and its body.
    draw->AddRectFilled(ImVec2(a0.x + picture * 0.1f, a0.y + picture * 0.2f),
                        ImVec2(a0.x + picture * 0.45f, a0.y + picture * 0.35f), color, pad * 0.5f);
    draw->AddRectFilled(ImVec2(a0.x + picture * 0.1f, a0.y + picture * 0.3f),
                        ImVec2(a1.x - picture * 0.1f, a1.y - picture * 0.18f), color, pad * 0.5f);
    const std::string number = std::to_string(f.total);
    const ImVec2 size = ImGui::CalcTextSize(number.c_str());
    draw->AddText(ImVec2(a0.x + (picture - size.x) / 2, a0.y + picture * 0.55f - size.y / 2),
                  IM_COL32_BLACK, number.c_str());
    centred_text(a0.x, a1.y, a1.x, f.name.c_str());
    ImGui::SetItemTooltip("%s\n%zu files", f.path.c_str(), f.total);
}

void AssetBrowser::material_menu_items() {
    if (ImGui::MenuItem("New material")) {
        const std::string folded = vfs::fold_case(folder_);
        const bool inside = folder_mode_ && (folded == "materials" || folded.starts_with("materials/"));
        ask_material(MaterialRequest::Kind::New, inside ? folder_ : std::string());
    }
    if (ImGui::MenuItem("Import material...")) {
        ask_material(MaterialRequest::Kind::Import);
    }
    if (ImGui::MenuItem("Import folder...")) {
        ask_material(MaterialRequest::Kind::ImportFolder);
    }
}

void AssetBrowser::item_menu(const editor::Asset& a) {
    if (!ImGui::BeginPopupContextItem()) {
        return;
    }
    selected_ = a.path;
    if (a.kind == model::AssetKind::Prototype) {
        if (ImGui::MenuItem("Edit")) {
            edit_ = editor::asset_vfs_path(a);
        }
        if (ImGui::MenuItem("Place")) {
            place_ = editor::asset_vfs_path(a);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Copy as new...")) {
            new_ = NewPrefill{editor::PrototypeStart::Copy, editor::asset_vfs_path(a), {}, {}};
        }
        if (ImGui::MenuItem("Variant...")) {
            new_ = NewPrefill{editor::PrototypeStart::Variant, editor::asset_vfs_path(a), {}, {}};
        }
    } else if (a.kind == model::AssetKind::Model) {
        if (ImGui::MenuItem("Preview")) {
            edit_ = editor::asset_vfs_path(a);
        }
        if (ImGui::MenuItem("New prototype...")) {
            new_ = NewPrefill{editor::PrototypeStart::Model, {}, {}, editor::asset_vfs_path(a)};
        }
    } else if (a.kind == model::AssetKind::Map) {
        if (ImGui::MenuItem("Open map")) {
            open_map_ = editor::asset_vfs_path(a);
        }
    } else if (a.kind == model::AssetKind::Material) {
        if (ImGui::MenuItem("Edit")) {
            ask_material(MaterialRequest::Kind::Open, a.path);
        }
        if (ImGui::MenuItem("Variant")) {
            ask_material(MaterialRequest::Kind::Variant, a.path);
        }
        ImGui::Separator();
        material_menu_items();
    } else if (a.kind == model::AssetKind::Texture) {
        if (ImGui::MenuItem("Make material")) {
            ask_material(MaterialRequest::Kind::FromTexture, a.path);
        }
    } else {
        ImGui::TextDisabled("%s", kind_name(a.kind));
    }
    ImGui::EndPopup();
}

void AssetBrowser::asset_cell(Workspace& workspace, std::uint32_t at, float picture, float pad) {
    const editor::AssetIndex& index = *shown_;
    const editor::Asset& a = index.assets()[at];
    const ImVec2 cell(picture + 2 * pad, picture + ImGui::GetTextLineHeight() + 2 * pad);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    if (ImGui::Selectable("##cell", index.find(selected_) == at, ImGuiSelectableFlags_AllowDoubleClick,
                          cell)) {
        selected_ = a.path;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (a.kind == model::AssetKind::Map) {
                open_map_ = editor::asset_vfs_path(a);
            } else if (a.kind == model::AssetKind::Prototype && double_places_) {
                place_ = editor::asset_vfs_path(a);
            } else if (a.kind == model::AssetKind::Prototype || a.kind == model::AssetKind::Model) {
                edit_ = editor::asset_vfs_path(a);
            } else if (a.kind == model::AssetKind::Material) {
                ask_material(MaterialRequest::Kind::Open, a.path);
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
    // Materials and pictures onto surfaces, models and fields.
    if ((a.kind == model::AssetKind::Material || a.kind == model::AssetKind::Texture) &&
        ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(a.kind == model::AssetKind::Material ? kMaterialPayload : kTexturePayload,
                                  a.path.data(), a.path.size());
        if (const std::uint64_t image = workspace.thumbnails->get(index, at)) {
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(image)), ImVec2(picture, picture));
        }
        ImGui::TextUnformatted(std::string(a.name()).c_str());
        ImGui::EndDragDropSource();
    }
    item_menu(a);
    if (!ImGui::IsItemVisible()) {
        return;
    }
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
    ImGui::PushStyleColor(ImGuiCol_Text,
                          ImGui::GetStyleColorVec4(a.broken ? ImGuiCol_TextDisabled : ImGuiCol_Text));
    centred_text(a0.x, a1.y, a1.x, name.c_str());
    ImGui::PopStyleColor();
    ImGui::SetItemTooltip("%s\n%s, %s", a.path.c_str(), kind_name(a.kind), a.mod ? "mod" : "base game");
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
                select(a.path);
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
    if (a.kind == model::AssetKind::Material) {
        if (wide_button("Edit", nullptr, "assets.edit_material")) {
            ask_material(MaterialRequest::Kind::Open, a.path);
        }
    }
    if (a.kind == model::AssetKind::Map) {
        if (wide_button("Open map", nullptr, "assets.open_map")) {
            open_map_ = editor::asset_vfs_path(a);
        }
    }
    if (a.kind == model::AssetKind::Model) {
        if (wide_button("Preview", nullptr, "assets.preview")) {
            edit_ = editor::asset_vfs_path(a);
        }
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
            ImGui::DragFloat(prop("Scale"), &import_settings_.scale, 0.5f, 0.01f, 1000.0f, "%.2f");
            ImGui::Checkbox(prop("Y up"), &import_settings_.y_up);
            if (wide_button("Reimport", nullptr, "assets.reimport")) {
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
            ImGui::EndDisabled();
            if (!import_status_.empty()) {
                ImGui::TextDisabled("%s", import_status_.c_str());
            }
        }
    }
    if (a.kind == model::AssetKind::Prototype) {
        switch (button_row(
            {{"Place", nullptr, "assets.place"},
             {"Edit", nullptr, "assets.edit"},
             {"Copy", nullptr, "assets.copy"},
             {"Variant", "Linked copy",
              "assets.variant"}})) {
        case 0:
            place_ = editor::asset_vfs_path(a);
            break;
        case 1:
            edit_ = editor::asset_vfs_path(a);
            break;
        case 2:
            new_ = NewPrefill{editor::PrototypeStart::Copy, editor::asset_vfs_path(a), {}, {}};
            break;
        case 3:
            new_ = NewPrefill{editor::PrototypeStart::Variant, editor::asset_vfs_path(a), {}, {}};
            break;
        default:
            break;
        }
    }
    // Only in a mod project: in a legacy mod its own maps would lose it.
    if (a.mod && a.kind != model::AssetKind::Map && a.kind != model::AssetKind::Material && workspace.project && !workspace.project->read_only()) {
        if (wide_button("Rename", nullptr, "assets.rename")) {
            rename_ = a.path;
        }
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

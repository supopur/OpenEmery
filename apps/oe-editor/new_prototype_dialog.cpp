#include "new_prototype_dialog.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/file_io.hpp"
#include "oe/editor/project.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace oe::editor_app {
namespace {

using editor::PrototypeKind;
using editor::PrototypeStart;

constexpr const char* kTitle = "New prototype";

struct Type {
    PrototypeKind kind;
    const char* label;
    const char* hint;
};
constexpr Type kTypes[] = {
    {PrototypeKind::Object, "Object", "Props, furniture, trees, equipment: anything that stands there"},
    {PrototypeKind::Vehicle, "Vehicle", "Cars, fire engines, helicopters, boats"},
    {PrototypeKind::Person, "Person", "Civilians, rescuers, gangsters, animals"},
    {PrototypeKind::House, "House", "A building seen from outside"},
    {PrototypeKind::OpenHouse, "Open house", "A building with rooms to walk into"}};

PrototypeKind kind_of_path(std::string_view path) {
    return editor::prototype_kind(model::PropertyNode{}, path);
}

// A door, wheel or other piece: another prototype of its kind attaches it. Variants of it do not count.
bool is_part(const editor::AssetIndex& index, std::uint32_t at) {
    const editor::Asset& a = index.assets()[at];
    const std::string_view name = a.name();
    const std::string stem = vfs::fold_case(name.substr(0, name.find_last_of('.')));
    return std::any_of(a.used_by.begin(), a.used_by.end(), [&](std::uint32_t user) {
        const editor::Asset& by = index.assets()[user];
        return by.kind == model::AssetKind::Prototype && kind_of_path(by.path) == kind_of_path(a.path) &&
               !vfs::fold_case(by.name()).starts_with(stem);
    });
}

std::filesystem::path to_path(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string_view folder_of(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}

// Without "base:" or "mod:".
std::string relative(std::string_view path) {
    return vfs::parse(path).path;
}

// The folders as they are now, not as they were when the editor listed them.
vfs::Vfs mount(const Workspace& workspace) {
    vfs::Vfs files;
    for (const auto& root : workspace.roots) {
        if (auto mounted = vfs::DirectoryMount::open(root.folder)) {
            files.add_mount(root.mod ? "mod" : "base", std::move(*mounted));
        }
    }
    return files;
}

// A button that stays pressed while it is what is chosen.
bool choice(const char* label, bool on) {
    if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
    }
    const bool clicked = ImGui::Button(label);
    if (on) {
        ImGui::PopStyleColor();
    }
    ui_mark(std::string("new.") + label);
    return clicked;
}

template <class Array> void copy_into(Array& to, std::string_view from) {
    std::snprintf(to.data(), to.size(), "%.*s", static_cast<int>(from.size()), from.data());
}

} // namespace

void NewPrototypeDialog::open(const NewPrefill& prefill) {
    open_ = appearing_ = true;
    stale_ = true;
    importing_ = false;
    name_.fill('\0');
    file_.fill('\0');
    folder_.fill('\0');
    query_.fill('\0');
    model_query_.fill('\0');
    file_typed_ = folder_chosen_ = false;
    error_.clear();
    source_ = prefill.source;
    model_ = prefill.model;
    start_ = prefill.start;
    kind_ = PrototypeKind::Object;
    if (!source_.empty()) {
        kind_ = kind_of_path(relative(source_));
    } else if (!prefill.folder.empty()) {
        kind_ = kind_of_path(prefill.folder + "/x");
    }
    // Vehicles, people and houses need many settings to work: start from one that has them.
    if (source_.empty() && model_.empty() && start_ == PrototypeStart::Model &&
        kind_ != PrototypeKind::Object) {
        start_ = PrototypeStart::Copy;
    }
    if (!prefill.folder.empty()) {
        copy_into(folder_, prefill.folder);
        folder_chosen_ = true;
    } else if (!source_.empty()) {
        copy_into(folder_, folder_of(relative(source_)));
    } else {
        copy_into(folder_, editor::default_folder(kind_));
    }
}

void NewPrototypeDialog::set_kind(PrototypeKind kind) {
    if (kind == kind_) {
        return;
    }
    kind_ = kind;
    source_.clear();
    model_.clear();
    start_ = kind == PrototypeKind::Object ? PrototypeStart::Model : PrototypeStart::Copy;
    if (!folder_chosen_) {
        copy_into(folder_, editor::default_folder(kind_));
    }
    stale_ = true;
}

void NewPrototypeDialog::pick_source(const std::string& path) {
    source_ = path;
    model_.clear(); // the source's own
    if (!folder_chosen_) {
        copy_into(folder_, folder_of(relative(path)));
    }
}

void NewPrototypeDialog::refresh(Workspace& workspace) {
    if (!workspace.index || (!stale_ && index_ == workspace.index)) {
        return;
    }
    index_ = workspace.index;
    stale_ = false;
    const editor::AssetIndex& index = *index_;
    index.search(query_.data(), editor::asset_kind_bit(model::AssetKind::Prototype), editor::AssetFrom::All,
                 sources_);
    std::erase_if(sources_, [&](std::uint32_t at) {
        const std::string& path = index.assets()[at].path;
        if (kind_of_path(path) != kind_) {
            return true;
        }
        // A converted prototype has both files: list it once.
        const std::string folded = vfs::fold_case(path);
        return folded.ends_with(".e4p") &&
               index.find(path.substr(0, path.size() - 4) + ".oeproto.toml") < index.size();
    });
    // Whole things first, their doors and wheels after them.
    std::stable_partition(sources_.begin(), sources_.end(),
                          [&](std::uint32_t at) { return !is_part(index, at); });
    index.search(model_query_.data(), editor::asset_kind_bit(model::AssetKind::Model), editor::AssetFrom::All,
                 models_);
    editor::AssetFolders tree;
    tree.build(index, editor::asset_kind_bit(model::AssetKind::Prototype), editor::AssetFrom::All);
    folders_.clear();
    for (const editor::AssetFolder& f : tree.folders()) {
        if (vfs::fold_case(f.path).starts_with("prototypes")) {
            folders_.push_back(f.path);
        }
    }
    std::sort(folders_.begin(), folders_.end());
}

void NewPrototypeDialog::asset_list(Workspace& workspace, const std::vector<std::uint32_t>& list,
                                    std::string& chosen, float height, bool source) {
    if (ImGui::BeginChild(source ? "sources" : "models", ImVec2(0, height), ImGuiChildFlags_Borders)) {
        const float em = ImGui::GetFontSize();
        const float picture = 2.4f * em;
        const editor::AssetIndex& index = *index_;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(list.size()), picture + ImGui::GetStyle().ItemSpacing.y);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const std::uint32_t at = list[static_cast<std::size_t>(i)];
                const editor::Asset& a = index.assets()[at];
                const std::string path = editor::asset_vfs_path(a);
                ImGui::PushID(static_cast<int>(at));
                const ImVec2 from = ImGui::GetCursorScreenPos();
                const bool on = vfs::fold_case(relative(chosen)) == vfs::fold_case(a.path);
                if (ImGui::Selectable("##row", on, ImGuiSelectableFlags_DontClosePopups, ImVec2(0, picture))) {
                    source ? pick_source(path) : void(chosen = path);
                }
                ui_mark(std::string(source ? "new.source." : "new.model.") + a.path);
                if (ImGui::IsItemVisible()) {
                    ImDrawList* draw = ImGui::GetWindowDrawList();
                    const ImVec2 a1(from.x + picture, from.y + picture);
                    if (const std::uint64_t image = workspace.thumbnails->get(index, at)) {
                        draw->AddImage(ImTextureRef(static_cast<ImTextureID>(image)), from, a1);
                    } else {
                        draw->AddRectFilled(from, a1, ImGui::GetColorU32(ImGuiCol_FrameBg));
                    }
                    const float x = a1.x + ImGui::GetStyle().ItemSpacing.x;
                    const std::string name(a.name()), in(folder_of(a.path));
                    draw->AddText(ImVec2(x, from.y + picture / 2 - ImGui::GetTextLineHeight()),
                                  ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
                    draw->AddText(ImVec2(x, from.y + picture / 2), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                  (in + (a.mod ? "  (mod)" : "") + (source && is_part(index, at) ? "  (part)" : "")).c_str());
                    ImGui::SetItemTooltip("%s", a.path.c_str());
                }
                ImGui::PopID();
            }
        }
        if (list.empty()) {
            ImGui::TextDisabled("Nothing found");
        }
    }
    ImGui::EndChild();
}

std::string NewPrototypeDialog::folder_text() const {
    std::string folder = folder_.data();
    while (!folder.empty() && folder.back() == '/') {
        folder.pop_back();
    }
    return folder;
}

bool NewPrototypeDialog::folder_combo(const Workspace&) {
    bool changed = false;
    if (ImGui::BeginCombo("##folders", nullptr, ImGuiComboFlags_NoPreview | ImGuiComboFlags_HeightLarge)) {
        for (const std::string& folder : folders_) {
            if (ImGui::Selectable(folder.c_str(), folder == folder_.data())) {
                copy_into(folder_, folder);
                changed = true;
            }
            ui_mark("new.folder." + folder);
        }
        ImGui::EndCombo();
    }
    ui_mark("new.folders");
    return changed;
}

void NewPrototypeDialog::import_model(Workspace& workspace, const std::string& file) {
    error_.clear();
    const std::filesystem::path from = to_path(file);
    const std::u8string extension = from.extension().u8string();
    if (vfs::fold_case(std::string(extension.begin(), extension.end())) != ".glb") {
        error_ = "Choose a .glb file (it holds its textures).";
        return;
    }
    const std::u8string stem8 = from.stem().u8string();
    const std::string stem = editor::file_name_from(std::string(stem8.begin(), stem8.end()));
    const auto data = editor::read_file(from);
    if (stem.empty() || !data) {
        error_ = "The file cannot be read.";
        return;
    }
    // Models/ mirrors Prototypes/.
    std::string below = folder_text();
    const auto slash = below.find('/');
    below = slash == std::string::npos ? std::string() : below.substr(slash);
    const std::string path = "Models" + below + "/" + stem + ".glb";
    const std::filesystem::path to = editor::file_in_folder(workspace.project->folder(), path);
    std::error_code ec;
    if (std::filesystem::exists(to, ec)) {
        const auto there = editor::read_file(to);
        if (!there || *there != *data) {
            error_ = path + " is already there: rename your file.";
            return;
        }
    } else {
        std::filesystem::create_directories(to.parent_path(), ec);
        if (auto written = editor::write_file_atomic(to, *data); !written) {
            error_ = written.error().message;
            return;
        }
        imported_ = true;
    }
    model_ = "mod:" + path;
}

bool NewPrototypeDialog::create(Workspace& workspace) {
    const vfs::Vfs files = mount(workspace);
    const codec::legacy::FileReader read = [&files](const std::string& path) -> std::optional<Bytes> {
        if (auto data = files.read(path)) {
            return std::move(*data);
        }
        return std::nullopt;
    };
    editor::NewPrototype request;
    request.start = start_;
    request.kind = kind_;
    request.source = start_ == PrototypeStart::Model ? std::string() : source_;
    request.name = name_.data();
    request.file = file_.data();
    request.folder = folder_text();
    request.model = model_;
    if (start_ == PrototypeStart::Model && !model_.empty()) {
        assets::AssetLoader loader(files, 1);
        const auto model = loader.model(model_);
        if (!model) {
            error_ = "The model cannot be read.";
            return false;
        }
        request.bounds = model->render.bounds;
    }
    const auto made = editor::create_prototype(read, workspace.project->folder(), request);
    if (!made) {
        error_ = made.error().message;
        return false;
    }
    created_file_ = made->path;
    created_ = "mod:" + made->path.substr(0, made->path.size() - std::string_view(".oeproto.toml").size()) +
               ".e4p";
    return true;
}

NewPrototypeDialog::Outcome NewPrototypeDialog::draw(Workspace& workspace, drivers::Renderer& renderer) {
    if (!open_) {
        return Outcome::None;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    const float em = ImGui::GetFontSize();
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 size(std::min(58 * em, display.x * 0.94f), std::min(38 * em, display.y * 0.92f));
    ImGui::SetNextWindowSize(size);
    ImGui::SetNextWindowPos(ImVec2(display.x / 2, display.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return Outcome::None;
    }
    Outcome outcome = Outcome::None;
    const bool writable = workspace.project && !workspace.project->read_only();
    refresh(workspace);
    if (importing_) {
        if (const auto chosen = renderer.take_chosen_folder(); chosen && writable) {
            importing_ = false;
            import_model(workspace, *chosen);
            stale_ = true;
        }
    }

    for (const Type& type : kTypes) {
        if (&type != kTypes) {
            ImGui::SameLine();
        }
        if (choice(type.label, kind_ == type.kind)) {
            set_kind(type.kind);
        }
        tip(type.hint);
    }
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Start from");
    ImGui::SameLine();
    if (choice("Copy", start_ == PrototypeStart::Copy)) {
        start_ = PrototypeStart::Copy;
    }
    tip("Take everything of an existing one, then change what you like");
    ImGui::SameLine();
    if (choice("Variant", start_ == PrototypeStart::Variant)) {
        start_ = PrototypeStart::Variant;
    }
    tip("Stores only your changes: later changes of the original reach it too");
    ImGui::SameLine();
    if (choice("A model", start_ == PrototypeStart::Model)) {
        start_ = PrototypeStart::Model;
    }
    tip("Settings that work, around a 3D model of your choice. Vehicles get no wheels or doors yet.");
    ImGui::Separator();

    const float footer = ImGui::GetFrameHeightWithSpacing() * 2 + ImGui::GetStyle().ItemSpacing.y;
    const float height = ImGui::GetContentRegionAvail().y - footer;
    const bool from_model = start_ == PrototypeStart::Model;
    if (ImGui::BeginChild("pick", ImVec2(ImGui::GetContentRegionAvail().x * 0.52f, height))) {
        auto& query = from_model ? model_query_ : query_;
        const float import = from_model ? button_width("Import .glb...") : 0;
        ImGui::SetNextItemWidth(from_model ? -(import + ImGui::GetStyle().ItemSpacing.x) : -1);
        if (ImGui::InputTextWithHint("##query", from_model ? "Search models" : "Search prototypes",
                                     query.data(), query.size())) {
            stale_ = true;
        }
        ui_mark("new.query");
        if (from_model) {
            ImGui::SameLine();
            ImGui::BeginDisabled(!writable);
            if (ImGui::Button("Import .glb...")) {
                importing_ = true;
                renderer.choose_file({}, "glTF binary", "glb");
            }
            ImGui::EndDisabled();
            tip("Copy your own model into the mod's Models folder");
        }
        if (index_) {
            from_model ? asset_list(workspace, models_, model_, 0, false)
                       : asset_list(workspace, sources_, source_, 0, true);
        } else {
            ImGui::TextDisabled("Listing...");
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("fields", ImVec2(0, height))) {
        ImGui::TextDisabled("Name");
        help("What the game calls it");
        ImGui::SetNextItemWidth(-1);
        if (appearing_) {
            ImGui::SetKeyboardFocusHere();
            appearing_ = false;
        }
        const bool entered = ImGui::InputText("##name", name_.data(), name_.size(),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        ui_mark("new.name");
        if (!file_typed_) {
            copy_into(file_, editor::file_name_from(name_.data()));
        }
        ImGui::TextDisabled("File name");
        help("Made from the name. Maps and scripts refer to the prototype by it.");
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputText("##file", file_.data(), file_.size())) {
            file_typed_ = file_[0] != '\0';
        }
        ui_mark("new.file");
        ImGui::TextDisabled("Folder");
        help("Choose one, or type a new one below Prototypes/");
        ImGui::SetNextItemWidth(-(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x));
        if (ImGui::InputText("##folder", folder_.data(), folder_.size())) {
            folder_chosen_ = true;
        }
        ui_mark("new.folder_text");
        ImGui::SameLine();
        folder_chosen_ |= folder_combo(workspace);

        ImGui::Spacing();
        ImGui::SeparatorText(from_model ? "Model" : "Based on");
        const std::string& shown = from_model ? model_ : source_;
        if (shown.empty()) {
            ImGui::TextDisabled("Pick one on the left");
        } else {
            if (index_) {
                if (const std::size_t at = index_->find(shown); at < index_->size()) {
                    if (const std::uint64_t image = workspace.thumbnails->get(*index_, at)) {
                        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(image)), ImVec2(7 * em, 7 * em));
                    }
                }
            }
            ImGui::TextWrapped("%s", relative(shown).c_str());
        }
        if (!from_model) {
            ImGui::TextDisabled("Model");
            help("Its look. Wheels, doors and lights stay where the original has them.");
            ImGui::SetNextItemWidth(-1);
            const std::string label = model_.empty() ? std::string("Same as original") : relative(model_);
            if (ImGui::BeginCombo("##model", label.c_str(), ImGuiComboFlags_HeightLargest)) {
                if (ImGui::InputTextWithHint("##models", "Search models", model_query_.data(),
                                             model_query_.size())) {
                    stale_ = true;
                }
                if (ImGui::Selectable("Same as original", model_.empty())) {
                    model_.clear();
                }
                if (index_) {
                    asset_list(workspace, models_, model_, 14 * em, false);
                }
                ImGui::EndCombo();
            }
            ui_mark("new.other_model");
        }
        if (entered && writable) {
            if (create(workspace)) {
                outcome = Outcome::Created;
            }
        }
    }
    ImGui::EndChild();

    ImGui::Separator();
    // One line: what will be written, or what is wrong.
    if (!writable) {
        ImGui::TextDisabled("Open a mod to create into");
        help("Nothing is written into the game's folder.");
    } else if (!error_.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", error_.c_str());
    } else {
        ImGui::TextDisabled("%s/%s.oeproto.toml", folder_text().c_str(), file_.data());
    }
    const bool complete = name_[0] && file_[0] && folder_[0] && (from_model ? !model_.empty() : !source_.empty());
    ImGui::BeginDisabled(!writable || !complete);
    if (ImGui::Button("Create") && create(workspace)) {
        outcome = Outcome::Created;
    }
    ui_mark("new.create");
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool cancel = ImGui::Button("Cancel");
    ui_mark("new.cancel");
    if (!writable) {
        ImGui::SameLine();
        if (ImGui::Button("New mod...")) {
            outcome = Outcome::NewMod;
        }
        ImGui::SameLine();
        if (ImGui::Button("Open mod...")) {
            outcome = Outcome::OpenMod;
        }
    }
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive();
    if (cancel || escape || outcome != Outcome::None) {
        open_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return outcome;
}

} // namespace oe::editor_app

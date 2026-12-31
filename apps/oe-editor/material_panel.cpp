#include "material_panel.hpp"

#include "icons.hpp"
#include "material_io.hpp"
#include "picture_picker.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/file_io.hpp"
#include "oe/editor/project.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <system_error>

namespace oe::editor_app {
namespace {

using model::MapRef;
using model::SurfaceMaterial;
using Map = MapRef SurfaceMaterial::*;

constexpr auto kClamp = ImGuiSliderFlags_AlwaysClamp;
constexpr std::size_t kMostLayers = 4;

constexpr std::pair<const char*, Map> kMaps[] = {
    {"Base Color", &SurfaceMaterial::base_color}, {"Normal", &SurfaceMaterial::normal},
    {"Roughness", &SurfaceMaterial::roughness},   {"Metallic", &SurfaceMaterial::metallic},
    {"Height", &SurfaceMaterial::height},         {"Occlusion", &SurfaceMaterial::occlusion},
    {"Alpha", &SurfaceMaterial::alpha},           {"Emission", &SurfaceMaterial::emission}};

std::string_view folder_of(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}

std::string_view file_of(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

// A name a file can have.
std::string file_name(std::string_view text) {
    std::string out(text.substr(0, 80));
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 32 || std::string_view("/\\:*?\"<>|.").find(c) != std::string_view::npos) {
            c = '_';
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out.empty() ? std::string("material") : out;
}

// What the slider of a map without an explicit value becomes, as the reader takes it.
void map_added(SurfaceMaterial& m, Map map) {
    if (map == &SurfaceMaterial::metallic && m.metallic_value == 0) {
        m.metallic_value = 1;
    }
    if (map == &SurfaceMaterial::emission && m.emission_strength == 0) {
        m.emission_strength = 1;
    }
}

// The round button at a row's end.
bool socket_button(const char* id, bool filled) {
    const float side = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(side, side));
    const ImU32 colour = ImGui::GetColorU32(ImGui::IsItemHovered() || filled ? ImGuiCol_Text : ImGuiCol_TextDisabled);
    draw_svg_icon(*ImGui::GetWindowDrawList(), filled ? "socket_full" : "socket_empty",
                  ImVec2(at.x + side / 2, at.y + side / 2), side * kIconShare, colour);
    return pressed;
}

float socket_room() {
    return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
}

} // namespace

MaterialPanel::MaterialPanel(drivers::Renderer& renderer, Workspace& workspace, Log& log)
    : workspace_(workspace), log_(log), ball_(renderer), card_ball_(renderer) {}

bool MaterialPanel::writable() const {
    return workspace_.project && !workspace_.project->read_only();
}

bool MaterialPanel::write_file(const std::string& path, ByteView data) {
    if (!writable()) {
        log_.add("open a mod to save materials");
        return false;
    }
    const std::filesystem::path disk = editor::file_in_folder(workspace_.project->folder(), path);
    std::error_code error;
    std::filesystem::create_directories(disk.parent_path(), error);
    if (disk.empty()) {
        log_.add(path + ": not a file name");
        return false;
    }
    if (auto r = editor::write_file_atomic(disk, data); !r) {
        log_.add(path + ": " + r.error().message);
        return false;
    }
    workspace_.live->add(path, disk);
    return true;
}

// "folder/name.oemat.toml", or with a number while that is taken.
std::string MaterialPanel::free_path(const std::string& folder, const std::string& name) const {
    for (int n = 1;; ++n) {
        const std::string numbered = n == 1 ? name : name + "_" + std::to_string(n);
        const std::string path = folder + "/" + numbered + std::string(codec::native::kMaterialSuffix);
        std::error_code error;
        const bool on_disk = writable() && std::filesystem::exists(
                                               editor::file_in_folder(workspace_.project->folder(), path), error);
        if (n >= 10000 || (!on_disk && !workspace_.files.exists(path))) {
            return path;
        }
    }
}

void MaterialPanel::guard(std::function<void()> then) {
    if (!dirty()) {
        then();
        return;
    }
    then_ = std::move(then);
    asking_ = true;
}

void MaterialPanel::open(const std::string& file) {
    if (editor_ && vfs::fold_case(editor_->file()) == vfs::fold_case(file)) {
        open_ = bring_ = true;
        return;
    }
    guard([this, file] { load(file); });
}

void MaterialPanel::load(const std::string& file) {
    std::filesystem::path disk;
    if (writable()) {
        disk = editor::file_in_folder(workspace_.project->folder(), file);
    }
    auto opened = editor::MaterialEditor::open(file, std::move(disk), file_reader(workspace_.files),
                                               file_exists(workspace_.files));
    if (!opened) {
        log_.add(file + ": " + opened.error().message);
        return;
    }
    ball_.clear();
    editor_ = std::move(*opened);
    shown_revision_ = 0;
    open_ = bring_ = true;
}

void MaterialPanel::create(const std::string& folder, const std::string& parent) {
    if (!writable()) {
        log_.add("open a mod to make materials");
        return;
    }
    guard([this, folder, parent] {
        const std::string in = !parent.empty() ? std::string(folder_of(parent))
                               : folder.empty() ? std::string("Materials")
                                                : folder;
        std::string text;
        std::string path;
        if (parent.empty()) {
            path = free_path(in.empty() ? "Materials" : in, "material");
            text = codec::native::write_material(SurfaceMaterial{}, path);
        } else {
            const auto base = load_material(workspace_.files, parent);
            if (!base) {
                log_.add(parent + ": " + base.error().message);
                return;
            }
            path = free_path(in.empty() ? "Materials" : in, codec::native::material_name(parent) + "_variant");
            text = codec::native::write_material(*base, path, parent, &*base);
        }
        if (write_file(path, ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()))) {
            saved_.push_back(path);
            created_ = path;
            load(path);
        }
    });
}

bool MaterialPanel::save() {
    if (!editor_ || !editor_->writable()) {
        log_.add("open a mod to save materials");
        return false;
    }
    if (auto r = editor_->save(); !r) {
        log_.add("save: " + r.error().message);
        return false;
    }
    workspace_.live->add(editor_->file(),
                         editor::file_in_folder(workspace_.project->folder(), editor_->file()));
    saved_.push_back(editor_->file());
    log_.add("saved " + editor_->file());
    return true;
}

void MaterialPanel::stop_reading() {
    ball_.clear();
    card_ball_.clear();
    shown_revision_ = 0;
    card_changed_ = true;
}

void MaterialPanel::draw() {
    focused_ = false;
    if (open_ && editor_) {
        window();
    }
    card();
    question();
}

void MaterialPanel::change(const char* label, const std::function<void(SurfaceMaterial&)>& edit,
                           std::uint64_t gesture) {
    editor_->change(edit, label, gesture);
}

void MaterialPanel::window() {
    const float em = ImGui::GetFontSize();
    const ImGuiViewport* screen = ImGui::GetMainViewport();
    const float height = std::min(46 * em, screen->WorkSize.y - 2 * em);
    ImGui::SetNextWindowSize(ImVec2(23 * em, height), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(screen->WorkPos.x + screen->WorkSize.x - 47 * em,
                                   screen->WorkPos.y + em),
                            ImGuiCond_FirstUseEver);
    if (std::exchange(bring_, false)) {
        ImGui::SetNextWindowFocus();
    }
    const std::string title = codec::native::material_name(editor_->file()) + (dirty() ? " *" : "") + "###material";
    bool stay = true;
    if (ImGui::Begin(title.c_str(), &stay, ImGuiWindowFlags_NoDocking)) {
        focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        if (shown_revision_ != editor_->revision()) {
            shown_revision_ = editor_->revision();
            ball_.show(editor_->material(), file_reader(workspace_.files), material_lookup(workspace_.files));
        }
        const float side = std::min(ImGui::GetContentRegionAvail().x, 14 * em);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - side) / 2);
        if (const std::uint64_t image = ball_.image()) {
            ImGui::Image(ImTextureRef(static_cast<ImTextureID>(image)), ImVec2(side, side));
        } else {
            ImGui::Dummy(ImVec2(side, side));
        }
        ui_mark("material.ball");
        if (!ball_.problem().empty()) {
            warning(ball_.problem().c_str());
        }
        if (ImGui::Button("Presets")) {
            ImGui::OpenPopup("presets");
        }
        ui_mark("material.presets");
        if (ImGui::BeginPopup("presets")) {
            for (const editor::MaterialPreset preset : editor::kMaterialPresets) {
                if (ImGui::MenuItem(editor::preset_name(preset))) {
                    change(editor::preset_name(preset),
                           [preset](SurfaceMaterial& m) { editor::apply_preset(m, preset); });
                }
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!dirty() || !editor_->writable());
        if (ImGui::Button("Save")) {
            save();
        }
        ui_mark("material.save");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Variant")) {
            create({}, editor_->file());
        }
        ImGui::Separator();
        if (ImGui::BeginChild("values")) {
            values();
        }
        ImGui::EndChild();
    }
    ImGui::End();
    if (!stay) {
        guard([this] {
            ball_.clear();
            editor_.reset();
            open_ = false;
        });
    }
}

void MaterialPanel::slider(const char* label, float value, float low, float high, const char* format,
                           const std::function<void(SurfaceMaterial&, float)>& set, float reserve) {
    const bool moved = ImGui::SliderFloat(prop(label, reserve), &value, low, high, format, kClamp);
    if (ImGui::IsItemActivated()) {
        gesture_ = editor_->new_gesture();
    }
    if (moved) {
        change(label, [&](SurfaceMaterial& m) { set(m, value); }, gesture_);
    }
}

void MaterialPanel::set_map(Map map, const std::string& path) {
    change("Set map", [&](SurfaceMaterial& m) {
        if (path.empty()) {
            m.*map = MapRef{};
        } else {
            m.*map = MapRef{path, 0};
            map_added(m, map);
        }
    });
}

void MaterialPanel::socket(const char* id, Map map) {
    ImGui::PushID(id);
    if (const auto dropped = accept_picture_drop(PickSet::Textures)) { // on the row's field
        set_map(map, *dropped);
    }
    ImGui::SameLine();
    const MapRef now = editor_->material().*map;
    if (socket_button("##socket", !now.empty())) {
        ImGui::OpenPopup("map");
    }
    ui_mark(std::string("material.socket.") + id);
    if (!now.empty()) {
        ImGui::SetItemTooltip("%s", std::string(file_of(now.path)).c_str());
    }
    if (const auto dropped = accept_picture_drop(PickSet::Textures)) {
        set_map(map, *dropped);
    }
    std::string value = now.path;
    if (picture_popup("map", workspace_.index.get(), workspace_.thumbnails.get(), PickSet::Textures, value,
                      "Clear")) {
        set_map(map, value);
    }
    // Which channel holds a single value: of packed pictures.
    if (const MapRef ref = editor_->material().*map;
        !ref.empty() && map != &SurfaceMaterial::base_color && map != &SurfaceMaterial::normal) {
        constexpr std::array<const char*, 5> kNames{"All", "R", "G", "B", "A"};
        constexpr std::array<char, 5> kChannels{0, 'r', 'g', 'b', 'a'};
        std::size_t at = 0;
        for (std::size_t i = 0; i < kChannels.size(); ++i) {
            if (kChannels[i] == ref.channel) {
                at = i;
            }
        }
        if (ImGui::BeginCombo(prop("Channel"), kNames[at])) {
            for (std::size_t i = 0; i < kChannels.size(); ++i) {
                if (ImGui::Selectable(kNames[i], i == at)) {
                    change("Channel", [&](SurfaceMaterial& m) { (m.*map).channel = kChannels[i]; });
                }
            }
            ImGui::EndCombo();
        }
    }
    ImGui::PopID();
}

void MaterialPanel::values() {
    const SurfaceMaterial& m = editor_->material(); // the same object through every change
    const float room = socket_room();
    const auto gesture_start = [&] {
        if (ImGui::IsItemActivated()) {
            gesture_ = editor_->new_gesture();
        }
    };
    const auto colour = [&](const char* label, Vec3 value, const auto& set, float reserve) {
        float rgb[3] = {value.x, value.y, value.z};
        const bool moved = ImGui::ColorEdit3(prop(label, reserve), rgb);
        gesture_start();
        if (moved) {
            change(label, [&](SurfaceMaterial& out) { set(out, Vec3{rgb[0], rgb[1], rgb[2]}); }, gesture_);
        }
    };
    const auto choice = [&](const char* label, int now, const char* items, const auto& set) {
        if (ImGui::Combo(prop(label), &now, items)) {
            change(label, [&](SurfaceMaterial& out) { set(out, now); });
        }
    };
    const auto flag = [&](const char* label, bool now, const auto& set) {
        if (ImGui::Checkbox(prop(label), &now)) {
            change(label, [&](SurfaceMaterial& out) { set(out, now); });
        }
    };

    if (section("Surface")) {
        colour("Base Color", {m.color.x, m.color.y, m.color.z},
               [](SurfaceMaterial& out, Vec3 c) { out.color = {c.x, c.y, c.z, out.color.w}; }, room);
        socket("Base Color", &SurfaceMaterial::base_color);
        slider("Metallic", m.metallic_value, 0, 1, "%.2f",
               [](SurfaceMaterial& out, float v) { out.metallic_value = v; }, room);
        socket("Metallic", &SurfaceMaterial::metallic);
        if (m.roughness.empty()) {
            slider("Roughness", m.roughness_value, 0, 1, "%.2f",
                   [](SurfaceMaterial& out, float v) { out.roughness_value = v; }, room);
        } else {
            float low = m.roughness_min, high = m.roughness_max;
            const bool moved = ImGui::DragFloatRange2(prop("Roughness", room), &low, &high, 0.005f, 0, 1, "%.2f",
                                                      nullptr, kClamp);
            gesture_start();
            if (moved) {
                change("Roughness", [&](SurfaceMaterial& out) {
                    out.roughness_min = std::min(low, high);
                    out.roughness_max = std::max(low, high);
                }, gesture_);
            }
        }
        socket("Roughness", &SurfaceMaterial::roughness);
        if (!m.roughness.empty()) {
            flag("Gloss", m.gloss, [](SurfaceMaterial& out, bool v) { out.gloss = v; });
        }
        slider("IOR", m.ior, 1, 3, "%.2f", [](SurfaceMaterial& out, float v) { out.ior = v; });
        slider("Occlusion", m.occlusion_strength, 0, 1, "%.2f",
               [](SurfaceMaterial& out, float v) { out.occlusion_strength = v; }, room);
        socket("Occlusion", &SurfaceMaterial::occlusion);
        slider("Alpha", m.color.w, 0, 1, "%.2f", [](SurfaceMaterial& out, float v) { out.color.w = v; }, room);
        socket("Alpha", &SurfaceMaterial::alpha);
        choice("Blending", static_cast<int>(m.alpha_mode), "Opaque\0Cutout\0Blend\0",
               [](SurfaceMaterial& out, int v) { out.alpha_mode = static_cast<model::MaterialAlpha>(v); });
        if (m.alpha_mode == model::MaterialAlpha::Cutout) {
            slider("Cutoff", m.alpha_cutoff, 0.01f, 1, "%.2f",
                   [](SurfaceMaterial& out, float v) { out.alpha_cutoff = v; });
        }
    }
    if (section("Normal")) {
        slider("Strength", m.normal_strength, 0, 4, "%.2f",
               [](SurfaceMaterial& out, float v) { out.normal_strength = v; }, room);
        socket("Normal", &SurfaceMaterial::normal);
        flag("Flip Green", m.normal_directx, [](SurfaceMaterial& out, bool v) { out.normal_directx = v; });
    }
    if (section("Height")) {
        slider("Depth", m.height_cm, 0, 50, "%.1f cm",
               [](SurfaceMaterial& out, float v) { out.height_cm = v; }, room);
        socket("Height", &SurfaceMaterial::height);
        slider("Level", m.height_level, 0, 1, "%.2f", [](SurfaceMaterial& out, float v) { out.height_level = v; });
    }
    if (section("Coat", m.coat > 0)) {
        slider("Coat", m.coat, 0, 1, "%.2f", [](SurfaceMaterial& out, float v) { out.coat = v; });
        slider("Coat Roughness", m.coat_roughness, 0, 1, "%.2f",
               [](SurfaceMaterial& out, float v) { out.coat_roughness = v; });
        slider("Flakes", m.flakes, 0, 1, "%.2f", [](SurfaceMaterial& out, float v) { out.flakes = v; });
    }
    if (section("Emission", m.emission_strength > 0)) {
        colour("Color", m.emission_color, [](SurfaceMaterial& out, Vec3 c) { out.emission_color = c; }, room);
        socket("Emission", &SurfaceMaterial::emission);
        slider("Power", m.emission_strength, 0, 100, "%.2f",
               [](SurfaceMaterial& out, float v) { out.emission_strength = v; });
    }
    if (section("Mapping")) {
        float size[2] = {m.size_m[0], m.size_m[1]};
        const bool moved = ImGui::DragFloat2(prop("Size"), size, 0.02f, 0.02f, 1000, "%.2f m", kClamp);
        gesture_start();
        if (moved) {
            const float before[2] = {m.size_m[0], m.size_m[1]};
            change("Size", [&](SurfaceMaterial& out) {
                const bool first = size[0] != before[0];
                if (link_size_) { // the other side keeps the proportion
                    const float by = first ? size[0] / before[0] : size[1] / before[1];
                    size[first ? 1 : 0] = std::clamp(before[first ? 1 : 0] * by, 0.02f, 1000.0f);
                }
                out.size_m[0] = size[0];
                out.size_m[1] = size[1];
            }, gesture_);
        }
        ImGui::Checkbox(prop("Link"), &link_size_);
        slider("Rotation", m.rotation, -180, 180, "%.0f deg",
               [](SurfaceMaterial& out, float v) { out.rotation = v; });
        choice("Break-up", static_cast<int>(m.break_up), "Off\0Natural\0Patterned\0",
               [](SurfaceMaterial& out, int v) { out.break_up = static_cast<model::BreakUp>(v); });
        flag("Seamless", m.seamless, [](SurfaceMaterial& out, bool v) { out.seamless = v; });
        slider("Edge blend", m.edge_blend, 0, 1, "%.2f",
               [](SurfaceMaterial& out, float v) { out.edge_blend = v; });
    }
    if (section("Type")) {
        choice("Type", static_cast<int>(m.type), "Standard\0Car Paint\0Glass\0Foliage\0Layered\0",
               [](SurfaceMaterial& out, int v) { out.type = static_cast<model::MaterialType>(v); });
        if (m.type == model::MaterialType::Foliage) {
            slider("Translucency", m.translucency, 0, 1, "%.2f",
                   [](SurfaceMaterial& out, float v) { out.translucency = v; });
        }
        slider("Wetness", m.absorbs, 0, 1, "%.2f", [](SurfaceMaterial& out, float v) { out.absorbs = v; });
        if (m.type == model::MaterialType::Layered || !m.layers.empty()) {
            layers();
        }
    }
}

void MaterialPanel::layers() {
    const SurfaceMaterial& m = editor_->material();
    for (std::size_t i = 0; i < m.layers.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::Separator();
        const model::MaterialLayer layer = m.layers[i];
        const auto set = [&](const char* label, const std::function<void(model::MaterialLayer&)>& edit,
                             std::uint64_t gesture = 0) {
            change(label, [&](SurfaceMaterial& out) {
                if (i < out.layers.size()) {
                    edit(out.layers[i]);
                }
            }, gesture);
        };
        std::string material = layer.material;
        bool chosen = picture_picker(prop("Layer", remove_button_width()), workspace_.index.get(),
                                     workspace_.thumbnails.get(), PickSet::Materials, material);
        if (const auto dropped = accept_picture_drop(PickSet::Materials)) {
            material = *dropped;
            chosen = true;
        }
        const bool removed = remove_button("Remove");
        if (chosen) {
            set("Layer", [&](model::MaterialLayer& l) { l.material = material; });
        }
        std::string mask = layer.mask.path;
        bool masked = picture_picker(prop("Mask"), workspace_.index.get(), workspace_.thumbnails.get(),
                                     PickSet::Textures, mask, "Everywhere");
        if (const auto dropped = accept_picture_drop(PickSet::Textures)) {
            mask = *dropped;
            masked = true;
        }
        if (masked) {
            set("Mask", [&](model::MaterialLayer& l) { l.mask = MapRef{mask, 0}; });
        }
        const auto row = [&](const char* label, float value, float model::MaterialLayer::*field) {
            const bool moved = ImGui::SliderFloat(prop(label), &value, 0, 1, "%.2f", kClamp);
            if (ImGui::IsItemActivated()) {
                gesture_ = editor_->new_gesture();
            }
            if (moved) {
                set(label, [&](model::MaterialLayer& l) { l.*field = value; }, gesture_);
            }
        };
        row("Amount", layer.amount, &model::MaterialLayer::amount);
        row("Height Blend", layer.height_blend, &model::MaterialLayer::height_blend);
        ImGui::PopID();
        if (removed) {
            change("Remove layer", [i](SurfaceMaterial& out) {
                if (i < out.layers.size()) {
                    out.layers.erase(out.layers.begin() + static_cast<std::ptrdiff_t>(i));
                }
            });
            break;
        }
    }
    if (m.layers.size() < kMostLayers) {
        std::string added;
        if (picture_picker(prop("Add layer"), workspace_.index.get(), workspace_.thumbnails.get(),
                           PickSet::Materials, added) &&
            vfs::fold_case(added) != vfs::fold_case(editor_->file())) {
            change("Add layer", [&](SurfaceMaterial& out) {
                out.layers.push_back({added, {}, 1, 0.5f});
                out.type = model::MaterialType::Layered;
            });
        }
    }
}

// --- Import ---------------------------------------------------------------------------------------

void MaterialPanel::import_source(const std::filesystem::path& source) {
    start_import(source, {});
}

void MaterialPanel::import_texture(const std::string& texture, const std::filesystem::path& disk) {
    const std::string folder(folder_of(texture));
    start_import(disk, folder.empty() ? std::string() : folder + "/");
}

void MaterialPanel::start_import(std::filesystem::path source, std::string in_place) {
    if (!writable()) {
        log_.add("open a mod to import materials");
        return;
    }
    if (reading_.valid() || card_) {
        log_.add("one import at a time");
        return;
    }
    reading_ = std::async(std::launch::async, [source = std::move(source), in_place = std::move(in_place)] {
        Imported out;
        out.in_place = in_place;
        try {
            auto files = materials::open_source(source);
            if (!files) {
                out.error = files.error().message;
                return out;
            }
            out.files = std::make_shared<std::vector<materials::NamedFile>>(*files);
            const std::u8string name8 = source.stem().u8string();
            const std::string name(name8.begin(), name8.end());
            auto proposal = materials::propose(std::move(*files), name);
            if (proposal) {
                out.proposal = std::move(*proposal);
            } else if (!in_place.empty()) { // a single picture: the base colour
                const std::u8string file8 = source.filename().u8string();
                out.proposal.name = name;
                out.proposal.material.base_color = {std::string(file8.begin(), file8.end()), 0};
            } else {
                out.error = proposal.error().message;
            }
            // What the card offers: the proposal's files under the names its maps use (it may rename
            // one), then the other pictures of the source.
            std::vector<materials::NamedFile> offered = out.proposal.files;
            for (materials::NamedFile& file : *out.files) {
                if (std::none_of(offered.begin(), offered.end(),
                                 [&](const materials::NamedFile& o) { return o.data == file.data; })) {
                    offered.push_back(std::move(file));
                }
            }
            out.proposal.files.clear();
            *out.files = std::move(offered);
        } catch (const std::exception& e) {
            out.error = e.what();
        }
        return out;
    });
}

void MaterialPanel::card() {
    if (reading_.valid() && reading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        Imported done = reading_.get();
        if (!done.error.empty()) {
            log_.add("import: " + done.error);
        } else {
            std::snprintf(name_.data(), name_.size(), "%s", done.proposal.name.c_str());
            card_ = std::move(done);
            card_changed_ = true;
        }
    }
    constexpr const char* kTitle = "Import material";
    if (reading_.valid()) {
        const ImGuiViewport* screen = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(screen->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::Begin("##reading", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking);
        ImGui::TextUnformatted("Reading...");
        ImGui::End();
    }
    if (!card_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(28 * em, 0));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize)) {
        return;
    }
    materials::Proposal& p = card_->proposal;
    if (std::exchange(card_changed_, false)) {
        // Reads the pictures from memory: nothing has been written yet.
        const auto files = card_->files;
        card_ball_.show(p.material,
                        [files](const std::string& name) -> Result<Bytes> {
                            for (const auto& file : *files) {
                                if (file.name == name) {
                                    return file.data;
                                }
                            }
                            return make_error(name + " is not in the source");
                        },
                        {});
    }
    const float side = 11 * em;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - side) / 2);
    if (const std::uint64_t image = card_ball_.image()) {
        ImGui::Image(ImTextureRef(static_cast<ImTextureID>(image)), ImVec2(side, side));
    } else {
        ImGui::Dummy(ImVec2(side, side));
    }
    ImGui::InputText(prop("Name"), name_.data(), name_.size());
    ui_mark("import.name");
    card_changed_ |= ImGui::DragFloat2(prop("Size"), p.material.size_m, 0.02f, 0.02f, 1000, "%.2f m", kClamp);
    for (const auto& [label, map] : kMaps) {
        MapRef& ref = p.material.*map;
        if (ImGui::BeginCombo(prop(label), ref.empty() ? "None" : ref.path.c_str())) {
            if (ImGui::Selectable("None", ref.empty())) {
                ref = {};
                card_changed_ = true;
            }
            for (const auto& file : *card_->files) {
                if (ImGui::Selectable(file.name.c_str(), ref.path == file.name)) {
                    ref = {file.name, 0};
                    map_added(p.material, map);
                    card_changed_ = true;
                }
            }
            ImGui::EndCombo();
        }
    }
    for (const std::string& note : p.notes) {
        ImGui::TextDisabled("%s", note.c_str());
    }
    const int pressed = dialog_footer("Import", name_[0] != '\0' && !p.material.base_color.empty(), "import.ok",
                                      "import.cancel");
    if (pressed > 0) {
        finish_import();
    }
    if (pressed != 0) {
        card_ball_.clear();
        card_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void MaterialPanel::finish_import() {
    const std::string name = file_name(name_.data());
    const bool in_place = !card_->in_place.empty();
    std::string path = free_path("Materials", name);
    std::string folder = card_->in_place;
    if (!in_place) {
        // A folder of its own: the material and its pictures.
        const std::string own = codec::native::material_name(path);
        folder = "Materials/" + own + "/";
        path = free_path("Materials/" + own, own);
    }
    SurfaceMaterial material = card_->proposal.material;
    std::vector<std::string> wanted;
    for (const auto& [label, map] : kMaps) {
        MapRef& ref = material.*map;
        if (!ref.empty()) {
            wanted.push_back(ref.path);
            ref.path = folder + ref.path;
        }
    }
    if (!in_place) {
        std::sort(wanted.begin(), wanted.end());
        wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
        for (const auto& file : *card_->files) {
            if (std::binary_search(wanted.begin(), wanted.end(), file.name) &&
                !write_file(folder + file.name, file.data)) {
                return;
            }
        }
    }
    const std::string text = codec::native::write_material(material, path);
    if (write_file(path, ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()))) {
        saved_.push_back(path);
        created_ = path;
        log_.add("imported " + path);
        guard([this, path] { load(path); });
    }
}

void MaterialPanel::question() {
    constexpr const char* kTitle = "Save material?";
    if (!asking_) {
        return;
    }
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }
    ImGui::TextUnformatted(editor_ ? editor_->file().c_str() : "");
    const int pressed = save_footer(editor_ && editor_->writable(), "material.ask.save", "material.ask.drop",
                                    "material.ask.cancel");
    if (pressed != 0) {
        asking_ = false;
        const std::function<void()> then = std::exchange(then_, nullptr);
        bool go_on = pressed == 2 || (pressed == 1 && save());
        if (pressed == 2) { // dropped: what was open is read again when asked for
            ball_.clear();
            editor_.reset();
            open_ = false;
        }
        ImGui::CloseCurrentPopup();
        if (go_on && then) {
            then();
        }
    }
    ImGui::EndPopup();
}

} // namespace oe::editor_app

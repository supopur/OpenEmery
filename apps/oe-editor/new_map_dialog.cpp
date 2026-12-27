#include "new_map_dialog.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/map_properties.hpp"
#include "oe/editor/project.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <system_error>
#include <utility>

namespace oe::editor_app {
namespace {

constexpr const char* kTitle = "New map";
constexpr const char* kDaylight = "Textures/Timegradients/timegradient_satur.tga"; // the base game's
constexpr float kUnitsPerMetre = 50;

struct Preset {
    const char* label;
    int chunks; // a side of the square; 0: custom
};
constexpr Preset kPresets[] = {{"Small", 8}, {"Usual", 16}, {"2x side", 32}, {"4x side", 64}, {"8x side", 128}, {"Custom", 0}};
constexpr int kCustomPreset = static_cast<int>(std::size(kPresets)) - 1;

struct Shape {
    const char* label;
    float ratio; // long side / short side; 0: custom
};
constexpr Shape kShapes[] = {{"1:1", 1},        {"4:3", 4.0f / 3}, {"3:2", 1.5f},  {"16:9", 16.0f / 9},
                             {"2:1", 2},        {"3:1", 3},        {"Custom", 0}};
constexpr int kCustomShape = static_cast<int>(std::size(kShapes)) - 1;

std::string preset_text(const Preset& preset) {
    if (preset.chunks == 0) {
        return preset.label;
    }
    char text[64];
    const auto metres = static_cast<double>(editor::map_chunks_metres(preset.chunks));
    std::snprintf(text, sizeof text, "%s - %.0f x %.0f m", preset.label, metres, metres);
    return text;
}

// A side in chunks, with its length in metres beside the number.
bool side_field(const char* label, int& chunks) {
    char format[48];
    std::snprintf(format, sizeof format, "%%d chunks (%.0f m)",
                  static_cast<double>(editor::map_chunks_metres(chunks)));
    return ImGui::DragInt(prop(label), &chunks, 0.2f, editor::kMinMapChunks, editor::kMaxMapChunks, format,
                          ImGuiSliderFlags_AlwaysClamp);
}

} // namespace

bool NewMapDialog::taken(const std::filesystem::path& mod, const std::string& name) {
    const std::filesystem::path target = editor::file_in_folder(mod, "Maps/" + name + "/map.toml");
    if (target.empty()) {
        return false;
    }
    const std::filesystem::path folder = target.parent_path();
    std::error_code error;
    if (!std::filesystem::exists(folder, error)) {
        return false;
    }
    return !std::filesystem::is_directory(folder, error) || !std::filesystem::is_empty(folder, error);
}

void NewMapDialog::open(const std::filesystem::path& mod) {
    *this = {};
    const std::string free = editor::free_map_name([&](const std::string& name) { return taken(mod, name); });
    std::snprintf(name_.data(), name_.size(), "%s", free.c_str());
    std::snprintf(time_.data(), time_.size(), "12:00");
}

editor::NewMapOptions NewMapDialog::options() const {
    editor::NewMapOptions out;
    out.width_chunks = size_.width;
    out.depth_chunks = size_.depth;
    out.ground_height = ground_m_ * kUnitsPerMetre;
    double seconds = 0;
    if (editor::parse_time(time_.data(), seconds)) {
        out.start_time = seconds;
    }
    out.time_gradient = daylight_ ? kDaylight : "";
    return out;
}

// The preset's area (or the present one) in the chosen shape.
void NewMapDialog::apply_shape() {
    const float ratio = kShapes[shape_].ratio;
    const int side = kPresets[preset_].chunks;
    const editor::MapChunks area = side ? editor::MapChunks{side, side} : size_;
    if (ratio > 0) {
        size_ = editor::shape_map(area, portrait_ ? 1 / ratio : ratio);
    } else if (side) {
        size_ = area;
    }
}

// The map's proportions, with the usual map outlined for comparison.
void NewMapDialog::preview() const {
    const float height = 6 * ImGui::GetFontSize();
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    const int usual = editor::kUsualMapChunks;
    const float scale = std::min(width / static_cast<float>(std::max(size_.width, usual)),
                                 height / static_cast<float>(std::max(size_.depth, usual)));
    const ImVec2 middle(at.x + width / 2, at.y + height / 2);
    ImDrawList& list = *ImGui::GetWindowDrawList();
    const auto box = [&](int w, int d, ImU32 colour, bool filled) {
        const float x = static_cast<float>(w) * scale / 2, y = static_cast<float>(d) * scale / 2;
        const ImVec2 from(middle.x - x, middle.y - y), to(middle.x + x, middle.y + y);
        if (filled) {
            list.AddRectFilled(from, to, colour);
        } else {
            list.AddRect(from, to, colour);
        }
    };
    box(size_.width, size_.depth, ImGui::GetColorU32(ImGuiCol_FrameBg), true);
    box(size_.width, size_.depth, ImGui::GetColorU32(ImGuiCol_Text), false);
    box(usual, usual, ImGui::GetColorU32(ImGuiCol_TextDisabled), false);
    tip("Outline: the usual map");
}

bool NewMapDialog::draw(const std::filesystem::path& mod, std::string& error,
                        const std::function<std::string()>& create) {
    if (!ImGui::IsPopupOpen(kTitle)) {
        ImGui::OpenPopup(kTitle);
    }
    ImGui::SetNextWindowSize(ImVec2(30 * ImGui::GetFontSize(), 0));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize)) {
        return false;
    }
    ImGui::InputText(prop("Name"), name_.data(), name_.size());
    ui_mark("dialog.map_name");
    tip("Folder name under Maps/");
    const char* problem = editor::map_name_problem(name_.data());
    if (!problem && taken(mod, name_.data())) {
        problem = "This name is taken";
    }
    if (problem) {
        warning(problem);
    }

    const std::string preset = preset_text(kPresets[preset_]);
    const bool sizes = ImGui::BeginCombo(prop("Size"), preset.c_str());
    ui_mark("dialog.map_size");
    tip("Area of the map; the shape keeps it about the same");
    if (sizes) {
        for (int i = 0; i <= kCustomPreset; ++i) {
            if (ImGui::Selectable(preset_text(kPresets[i]).c_str(), i == preset_)) {
                preset_ = i;
                apply_shape();
            }
        }
        ImGui::EndCombo();
    }

    const float swap = button_width("Swap") + ImGui::GetStyle().ItemSpacing.x;
    const bool shapes = ImGui::BeginCombo(prop("Shape", swap), kShapes[shape_].label);
    ui_mark("dialog.map_shape");
    tip("Width to depth");
    if (shapes) {
        for (int i = 0; i <= kCustomShape; ++i) {
            if (ImGui::Selectable(kShapes[i].label, i == shape_)) {
                shape_ = i;
                apply_shape();
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("Swap")) {
        std::swap(size_.width, size_.depth);
        portrait_ = !portrait_;
    }
    ui_mark("dialog.map_swap");
    tip("Swap width and depth");

    const auto custom = [&] {
        preset_ = kCustomPreset;
        shape_ = kCustomShape;
        portrait_ = size_.depth > size_.width;
    };
    if (side_field("Width", size_.width)) {
        custom();
    }
    ui_mark("dialog.map_width");
    tip("East to west. A chunk is 40.96 m; double-click to type");
    if (side_field("Depth", size_.depth)) {
        custom();
    }
    ui_mark("dialog.map_depth");
    tip("North to south. A chunk is 40.96 m; double-click to type");

    ImGui::DragFloat(prop("Ground"), &ground_m_, 0.1f, -editor::kMaxNewGround / kUnitsPerMetre,
                     editor::kMaxNewGround / kUnitsPerMetre, "%.1f m", ImGuiSliderFlags_AlwaysClamp);
    ui_mark("dialog.map_ground");
    tip("Height of the flat ground");
    ImGui::InputText(prop("Start time"), time_.data(), time_.size());
    ui_mark("dialog.map_time");
    tip("Hours and minutes, such as 14:30");
    double seconds = 0;
    const bool time_ok = editor::parse_time(time_.data(), seconds);
    if (!time_ok) {
        warning("Not a time of day");
    }
    ImGui::Checkbox(prop("Daylight"), &daylight_);
    ui_mark("dialog.map_daylight");
    tip("Use the base game's day colours, so the start time shows");

    preview();
    const auto width_m = static_cast<double>(editor::map_chunks_metres(size_.width));
    const auto depth_m = static_cast<double>(editor::map_chunks_metres(size_.depth));
    ImGui::TextDisabled("%.0f x %.0f m, %.2f km2, %d x %d cells", width_m, depth_m, width_m * depth_m / 1e6,
                        size_.width * 32, size_.depth * 32);
    if (size_.width > 64 || size_.depth > 64) {
        warning("Very large: needs much memory");
    }
    if (!error.empty()) {
        warning(error.c_str());
    }

    bool close = false;
    const int pressed = dialog_footer("Create", !problem && time_ok);
    if (pressed > 0) {
        error = create();
        close = error.empty();
    }
    if (pressed < 0) {
        close = true;
    }
    if (close) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return close;
}

} // namespace oe::editor_app

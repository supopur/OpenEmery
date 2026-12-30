#include "asset_rows.hpp"
#include "light_tools.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/render/math.hpp"
#include "oe/script/legacy_preprocess.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace oe::editor_app {
namespace {
using editor::PrototypeKind;
using editor::VehicleEdit;
using model::PropertyNode;

void toggle(PropertyNode& node, const char* key, const char* label, bool initial = false) {
    bool value = node.get_int(key).value_or(initial) != 0;
    if (ImGui::Checkbox(prop(label), &value)) {
        node.set(key, int(value));
    }
}

// Field semantics belong to the node. In particular, index, mode and count are not
// switches just because the current value happens to be zero or one.
bool is_switch(std::string_view node, std::string_view key) {
    if (node == "Prototype") {
        constexpr std::string_view keys[]{"isparticle", "CastShadow", "ReceiveShadow", "Collision",
                                          "Lit", "Ambient", "PureAmbient", "FakeShadow", "Reflection",
                                          "DirtSpot", "AlphaReflection"};
        return std::ranges::find(keys, key) != std::end(keys);
    }
    if (node == "PhysicsObject") {
        return key == "Enabled" || key == "UseAlwayPhysicsGeometry" || key == "static" ||
               key == "freezed" || key == "noMulti";
    }
    if (node == "light") {
        return key == "radiate" || key == "corona" || key == "billboard" || key == "capintensity" ||
               key == "brightlight" || key == "darklight";
    }
    return (node == "Collision" && key == "collision") || (node == "Child" && key == "Instantiate") ||
           (node == "VehicleWheel" && key == "Steering") || (node == "Door" && key == "Entrance") ||
           (node == "JumppadTarget" && key == "IsUsed") || (node == "litpolygon" && key == "textured") ||
           (node == "FireChild" && (key == "Inhouse" || key == "Unlink"));
}

bool flag_fields(int& value) {
    const auto original = static_cast<std::uint32_t>(value);
    auto flags = original;
    std::uint32_t known = 0;
    const char* group = nullptr;
    const float left = ImGui::GetCursorPosX();
    const float half = std::max(ImGui::GetContentRegionAvail().x / 2, 11 * ImGui::GetFontSize());
    const int columns = ImGui::GetContentRegionAvail().x >= 22 * ImGui::GetFontSize() ? 2 : 1;
    int column = 0;
    for (const auto& entry : codec::legacy::prototype_flags()) {
        if (!group || std::string_view(group) != entry.group) {
            group = entry.group;
            ImGui::SeparatorText(group);
            column = 0;
        }
        if (column++ % columns != 0) {
            ImGui::SameLine(static_cast<float>((column - 1) % columns) * half + left);
        }
        known |= entry.mask;
        bool on = (flags & entry.mask) != 0;
        if (ImGui::Checkbox(entry.label, &on)) {
            flags ^= entry.mask;
        }
        ui_mark("flags." + std::to_string(entry.mask));
    }
    if (flags & ~known) {
        ImGui::TextDisabled("Other bits kept: 0x%08X", static_cast<unsigned>(flags & ~known));
    }
    value = static_cast<std::int32_t>(flags);
    return flags != original;
}

struct EnumOptions {
    const char* labels;
    int first = 0;
};

EnumOptions options(std::string_view node, std::string_view key) {
    if (node == "Child" && key == "HoseSize") return {"None\0B\0C\0D\0"};
    if (node == "Child" && key == "WaterDirection") return {"Input\0Output\0Reversible\0"};
    if (node == "Prototype") {
        if (key == "TerrainClass") {
            return {"Anything\0Car\0Truck\0Off-road\0Tracked\0Boat\0Ship\0Diver\0Airplane\0Civilian\0Squad\0"
                    "Squad car\0Helicopter landing\0Animal\0Virtual floor\0Traffic\0"};
        }
        if (key == "Placement")
            return {"None\0Axis aligned\0Box aligned\0Corners\0Sampled\0Physics\0Custom\0"};
        if (key == "Role")
            return {"Unknown\0Civilian\0Squad\0Gangster\0Drowning\0Animal\0"};
        if (key == "SquadType")
            return {"None\0Fire\0Police\0Ambulance\0Technical\0"};
        if (key == "Gender")
            return {"Male\0Female\0Child\0Animal\0"};
        if (key == "Voice")
            return {"None\0" "0\0" "1\0" "2\0", -1};
        if (key == "AnimalRole")
            return {"None\0Cat\0Sheep\0Cow\0Wolf\0Horse\0Deer\0Crow\0Dove\0Seagull\0Attacking wolf\0"
                    "Pigeon\0Polar bear\0Rescue dog\0"};
        if (key == "ShadowCull")
            return {"Back (0)\0Mode 1\0Mode 2\0"};
    }
    if (node == "animation" && key == "mode")
        return {"Single\0Looped\0Looped ping-pong\0"};
    if (node == "Geom" && key == "class")
        return {"Box\0Sphere\0Cylinder (3)\0Capsule (4)\0", 1};
    if (node == "Door" && key == "ActionType")
        return {"Unspecified\0Equipment\0Passenger\0Special / loading\0"};
    return {nullptr};
}

bool enum_field(const char* label, int& value, EnumOptions choices) {
    const auto [items, first] = choices;
    const int original = value;
    const char* current = nullptr;
    int index = first;
    for (auto p = items; *p; p += std::char_traits<char>::length(p) + 1, ++index) {
        if (index == value)
            current = p;
    }
    if (ImGui::BeginCombo(prop(label), current ? current : std::to_string(value).c_str())) {
        index = first;
        for (auto p = items; *p; p += std::char_traits<char>::length(p) + 1, ++index) {
            if (ImGui::Selectable(p, index == value))
                value = index;
            if (ImGui::IsItemVisible())
                ui_mark("option." + std::string(p));
        }
        ImGui::EndCombo();
    }
    return value != original;
}

void option(PropertyNode& node, const char* key, const char* label) {
    const auto choices = options(node.name, key);
    int value = node.get_int(key).value_or(choices.first);
    if (choices.labels && enum_field(label, value, choices)) {
        node.set(key, value);
    }
}

bool vehicle_type(const char* label, int& value) {
    constexpr std::pair<int, const char*> types[] = {{0, "Civilian"},
                                                     {1, "BKF"},
                                                     {2, "BLF"},
                                                     {3, "EKW"},
                                                     {4, "ASF"},
                                                     {5, "DEKONP"},
                                                     {6, "DLK"},
                                                     {7, "RW"},
                                                     {8, "TLF"},
                                                     {9, "LF"},
                                                     {10, "FLB"},
                                                     {11, "LPF"},
                                                     {12, "FMB"},
                                                     {13, "TFMB"},
                                                     {14, "SW"},
                                                     {15, "MTW"},
                                                     {16, "PHC"},
                                                     {17, "STW"},
                                                     {18, "WAW"},
                                                     {19, "Police getaway"},
                                                     {20, "ITW"},
                                                     {21, "NEF"},
                                                     {22, "RHC"},
                                                     {23, "RHF"},
                                                     {24, "RTW"},
                                                     {25, "Taxi"},
                                                     {26, "Bus"},
                                                     {27, "Driver car"},
                                                     {28, "Gangster getaway"},
                                                     {29, "TV helicopter"},
                                                     {100, "RL"},
                                                     {101, "TRL"},
                                                     {102, "BH"},
                                                     {200, "GTF"},
                                                     {300, "GTW"},
                                                     {400, "Transport evacuation"}};
    const int original = value;
    std::string preview = std::to_string(value);
    for (auto [id, name] : types) {
        if (id == value)
            preview = name;
    }
    if (ImGui::BeginCombo(prop(label), preview.c_str())) {
        for (auto [id, name] : types) {
            if (ImGui::Selectable(name, id == value))
                value = id;
        }
        ImGui::EndCombo();
    }
    return value != original;
}

// "Radius (m)" is the label "Radius" and a value in "m".
std::pair<std::string, std::string> label_unit(std::string_view label) {
    const std::size_t at = label.rfind(" (");
    if (at == std::string_view::npos || !label.ends_with(")")) {
        return {std::string(label), "%.3f"};
    }
    return {std::string(label.substr(0, at)),
            "%.3f " + std::string(label.substr(at + 2, label.size() - at - 3))};
}

void number(PropertyNode& node, const char* key, const char* label, float scale = 1, float minimum = 0,
            float initial = 0) {
    float value = node.get_float(key).value_or(initial) / scale;
    const auto [name, format] = label_unit(label);
    if (ImGui::DragFloat(prop(name.c_str()), &value, 0.01f, minimum, 1000000, format.c_str(),
                         ImGuiSliderFlags_AlwaysClamp)) {
        node.set(key, value * scale);
    }
}

void vector_field(PropertyNode& node, const char* label, const char* x, const char* y, const char* z,
                  float scale = model::kUnitsPerMetre) {
    const char* keys[]{x, y, z};
    float values[3];
    for (int i = 0; i < 3; ++i)
        values[i] = node.get_float(keys[i]).value_or(0) / scale;
    const std::string name = label_unit(label).first;
    const bool changed = ImGui::DragFloat3(prop(name.c_str()), values, 0.01f, 0, 0, "%.2f");
    if (name != label) {
        tip(std::string_view(label).ends_with("(m)") ? "In metres" : "In degrees");
    }
    if (changed) {
        for (int i = 0; i < 3; ++i)
            node.set(keys[i], values[i] * scale);
    }
}

void sorted_unique(std::vector<std::string>& items) {
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
}
} // namespace

// A disengaged result leaves the value to the generic property editor.
std::optional<bool> LightTools::property_control(const PropertyNode& node, const std::string& key,
                                                model::PropertyValue& value) {
    constexpr auto label = "##value";
    const bool flags = node.name == "Prototype" && key == "Flags";
    const bool task = node.name == "Prototype" && key == "TaskType";
    const bool checkbox = is_switch(node.name, key);
    const auto choices = options(node.name, key);
    if (!flags && !task && !checkbox && !choices.labels)
        return std::nullopt;
    const auto stored = node.get_int(key);
    if (!stored)
        return std::nullopt;
    int number = *stored;
    if (checkbox) {
        bool on = number != 0;
        if (ImGui::Checkbox(prop(label), &on))
            number = on ? 1 : 0;
        ui_mark("property." + key);
    } else if (flags) {
        const auto count = std::popcount(static_cast<std::uint32_t>(number));
        const auto title = std::to_string(count) + " enabled   Edit...###edit_flags";
        if (ImGui::Button(title.c_str(), {-1, 0}))
            ImGui::OpenPopup("flag_picker");
        ui_mark("property.Flags");
        if (ImGui::BeginPopup("flag_picker")) {
            flag_fields(number);
            ImGui::EndPopup();
        }
    } else if (task) {
        vehicle_type(label, number);
    } else {
        enum_field(label, number, choices);
        ui_mark("property." + key);
    }
    if (number == *stored)
        return false;
    // Keep XML-derived string and float storage intact through undo and native save.
    if (std::holds_alternative<std::string>(value))
        value = std::to_string(number);
    else if (std::holds_alternative<float>(value))
        value = static_cast<float>(number);
    else
        value = number;
    return true;
}

void LightTools::choices(Choices source) {
    candidates_.clear();
    auto& loader = view_.loader();
    if (source == Choices::Material) {
        if (auto bytes = loader.read("mod:Specs/materials.xml")) {
            if (auto parsed = codec::legacy::read_fire_materials(*bytes)) {
                for (const auto& m : parsed->materials.materials)
                    candidates_.push_back(m.name);
            }
        }
    } else if (source == Choices::Terrain) {
        if (auto bytes = loader.read("mod:Specs/terrain.xml")) {
            if (auto parsed = codec::legacy::read_terrain_types(*bytes)) {
                for (const auto& t : parsed->types)
                    candidates_.push_back(t.name);
            }
        }
    } else if (source == Choices::Clip) {
        candidates_ = view_.scene().clip_names();
    } else {
        for (const auto& file : loader.vfs().list()) {
            const auto kind = codec::legacy::asset_kind(file);
            if ((source == Choices::Model && kind == model::AssetKind::Model) ||

                (source == Choices::Prototype && kind == model::AssetKind::Prototype)) {
                candidates_.push_back("mod:" + file);
            } else if (kind == model::AssetKind::Texture) {
                const auto folder = source == Choices::Corona     ? "textures/coronas/"
                                    : source == Choices::Lightmap ? "textures/lightmaps/"
                                    : source == Choices::Dirt     ? "textures/dirtspots/"
                                    : source == Choices::Smut     ? "textures/smut/"
                                                                  : "";
                if (*folder && vfs::fold_case(file).starts_with(folder)) {
                    candidates_.push_back(file.substr(std::char_traits<char>::length(folder)));
                }
            } else if (source == Choices::Emitter) {
                const auto key = vfs::fold_case(file);
                if (key.starts_with("emitters/") && key.ends_with(".xml")) {
                    candidates_.push_back(file.substr(9, file.size() - 13));
                }
            }
        }
    }
    sorted_unique(candidates_);
}

bool LightTools::model_selector(const char* label, std::string& value) {
    const auto index = workspace_->index;
    const std::string relative = vfs::parse(value).path;
    const std::size_t at = value.empty() ? index->size() : index->find(relative);
    const std::size_t slash = relative.find_last_of('/');
    const std::string name = value.empty() ? std::string("None") : relative.substr(slash + 1);
    const std::string folder = slash == std::string::npos ? std::string() : relative.substr(0, slash);
    bool changed = false;
    ImGui::PushID(label);
    if (std::string_view(label).substr(0, 2) != "##") { // "##...": the row has its name already
        ImGui::TextDisabled("%s", label);
    }
    if (asset_row(*workspace_->thumbnails, *index, at, name.c_str(), folder, true)) {
        ImGui::OpenPopup("models");
    }
    ui_mark(std::string("prototype.select.") + label);
    ImGui::SetItemTooltip("%s", value.empty() ? "Choose model" : value.c_str());
    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowSize({std::min(34 * em, screen.x * 0.9f), std::min(32 * em, screen.y * 0.8f)});
    if (ImGui::BeginPopup("models")) {
        const bool appearing = ImGui::IsWindowAppearing();
        if (appearing) {
            model_query_.fill(0);
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        const bool typed =
            ImGui::InputTextWithHint("##query", "Search models", model_query_.data(), model_query_.size());
        if (appearing || typed || model_index_ != index) {
            model_index_ = index;
            index->search(model_query_.data(), editor::asset_kind_bit(model::AssetKind::Model),
                          editor::AssetFrom::All, model_rows_);
        }
        if (ImGui::Selectable("None", value.empty())) {
            value.clear();
            changed = true;
        }
        if (ImGui::BeginChild("rows", ImVec2(0, 0), ImGuiChildFlags_Borders)) {
            if (!model_rows_.empty()) {
                const ImVec2 first = ImGui::GetCursorScreenPos();
                ui_mark_at("prototype.result", first.x + 20, first.y + 6);
            }
            const std::int64_t picked =
                asset_rows(*workspace_->thumbnails, *index, model_rows_, value, "prototype.model.");
            if (picked >= 0) {
                value = "mod:" + index->assets()[static_cast<std::size_t>(picked)].path;
                changed = true;
            }
        }
        ImGui::EndChild();
        if (changed) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool LightTools::selector(const char* label, std::string& value, Choices source) {
    if (source == Choices::Model && workspace_ && workspace_->index) {
        return model_selector(label, value);
    }
    bool changed = false;
    const auto short_name = value.substr(value.find_last_of("/\\:") + 1);
    ImGui::PushID(label);
    const bool open =
        ImGui::BeginCombo(prop(label), value.empty() ? "None" : short_name.c_str(), ImGuiComboFlags_HeightLarge);
    if (open) {
        const bool appearing = ImGui::IsWindowAppearing();
        if (appearing) {
            choices(source);
            part_search_.fill(0);
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Search", part_search_.data(), part_search_.size());
        const auto filter = vfs::fold_case(part_search_.data());
        if (source != Choices::Clip && filter.empty() && ImGui::Selectable("None", value.empty())) {
            value.clear();
            changed = true;
        }
        if (appearing || filter != last_filter_) {
            last_filter_ = filter;
            filtered_.clear();
            for (std::size_t i = 0; i < candidates_.size(); ++i) {
                if (filter.empty() || vfs::fold_case(candidates_[i]).find(filter) != std::string::npos) {
                    filtered_.push_back(i);
                }
            }
        }
        ImGuiListClipper rows;
        rows.Begin(static_cast<int>(filtered_.size()));
        while (rows.Step()) {
            for (int i = rows.DisplayStart; i < rows.DisplayEnd; ++i) {
                const auto& item = candidates_[filtered_[i]];
                if (i == 0)
                    ui_mark_at("prototype.result", ImGui::GetCursorScreenPos().x + 20,
                               ImGui::GetCursorScreenPos().y + 6);
                if (ImGui::Selectable(item.c_str(), item == value)) {
                    value = item;
                    changed = true;
                }
                ImGui::SetItemTooltip("%s", item.c_str());
            }
        }
        if (filtered_.empty())
            ImGui::TextDisabled("No matches");
        ImGui::EndCombo();
    } else {
        ui_mark(std::string("prototype.select.") + label);
        if (!value.empty())
            ImGui::SetItemTooltip("%s", value.c_str());
    }
    ImGui::PopID();
    return changed;
}

std::vector<std::string> script_commands(assets::AssetLoader& loader) {
    std::vector<std::string> names;
    for (const auto& file : loader.vfs().list()) {
        const auto path = vfs::fold_case(file);
        if (!path.starts_with("scripts/game/command/") || !path.ends_with(".script"))
            continue;
        const auto data = loader.read(file);
        if (!data || data->empty())
            continue;
        const std::string_view text(reinterpret_cast<const char*>(data->data()), data->size());
        auto script = script::read_preprocessed_legacy_script(text, file, 0);
        if (!script)
            script = script::preprocess_legacy_script(text, file, 0);
        for (const auto& object : script->objects) {
            if (object.base == "CommandScript")
                names.push_back(object.name);
        }
    }
    sorted_unique(names);
    return names;
}

void LightTools::load_commands() {
    if (!commands_loaded_) {
        commands_loaded_ = true;
        command_choices_ = script_commands(view_.loader());
    }
}

std::string LightTools::choose_command() {
    std::string chosen;
    load_commands();
    if (wide_button("Add command", nullptr, "vehicle.command"))
        ImGui::OpenPopup("commands");
    if (ImGui::BeginPopup("commands")) {
        if (ImGui::IsWindowAppearing()) {
            command_name_.fill(0);
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter =
            ImGui::InputTextWithHint("##search", "Search or enter custom command", command_name_.data(),
                                     command_name_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        const auto filter = vfs::fold_case(command_name_.data());
        if (enter && !filter.empty())
            chosen = command_name_.data();
        if (ImGui::BeginChild("choices", {300, 230})) {
            for (const auto& name : command_choices_) {
                if (vfs::fold_case(name).find(filter) != std::string::npos && ImGui::Selectable(name.c_str()))
                    chosen = name;
            }
        }
        ImGui::EndChild();
        if (!chosen.empty())
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return chosen;
}

double LightTools::animation_time(double dt) {
    move_doors(dt);
    const double duration = view_.scene().clip_duration();
    if (duration <= 0)
        return 0;
    int mode = 1;
    float speed = 1;
    const auto* root = document_->definition().tree.root.child("Prototype");
    if (const auto* group = root ? root->child("animations") : nullptr) {
        const auto clip = vfs::fold_case(view_.scene().clip_label());
        for (const auto& entry : group->children) {
            if (entry.name == "animation" && vfs::fold_case(entry.get_string("name").value_or("")) == clip) {
                mode = entry.get_int("mode").value_or(1);
                speed = entry.get_float("speed").value_or(1);
                break;
            }
        }
    }
    if (playing_) {
        const double step = dt * 1000 * playback_rate_ * (std::isfinite(speed) ? std::max(0.f, speed) : 1.f);
        if (mode == 2) {
            const double phase =
                std::fmod((backwards_ ? 2 * duration - elapsed_ms_ : elapsed_ms_) + step, 2 * duration);
            backwards_ = phase >= duration;
            elapsed_ms_ = backwards_ ? 2 * duration - phase : phase;
        } else {
            backwards_ = false;
            elapsed_ms_ += step;
            if (mode == 0 && elapsed_ms_ >= duration) {
                playing_ = false;
            } else {
                elapsed_ms_ = std::fmod(elapsed_ms_, duration);
            }
        }
    }
    elapsed_ms_ = std::clamp(elapsed_ms_, 0.0, std::max(0.0, duration - 0.001));
    return elapsed_ms_;
}

void LightTools::animation_fields(VehicleEdit& edit) {
    const bool open = ImGui::CollapsingHeader("Animations");
    ui_mark("prototype.animations");
    if (!open)
        return;
    auto& scene = view_.scene();
    if (const auto* clips = edit.list("animations")) {
        for (const auto& entry : clips->children) {
            if (entry.name != "Motion")
                continue;
            const auto name = entry.get_string("name").value_or("");
            if (ImGui::SliderFloat(prop(name.c_str()), &motion_preview_[vfs::fold_case(name)], 0.f, 1.f)) {
                shown_tree_.reset();
                preview_revision_ = ~std::uint64_t{0};
            }
            ui_mark("motion." + name);
        }
        if (!motion_preview_.empty() && wide_button("Reset motions")) {
            motion_preview_.clear();
            shown_tree_.reset();
            preview_revision_ = ~std::uint64_t{0};
        }
    }
    auto clip = scene.clip_label();
    const auto* def = edit.list("defanim");
    const auto initial = def ? def->get_string("name").value_or("none") : "none";
    prop("Default", initial == "none" ? 0 : remove_button_width());
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(initial.c_str());
    if (initial != "none" && remove_button("Clear default"))
        edit.list("defanim", true)->set("name", std::string("none"));
    if (!clip.empty()) {
        if (selector("Preview", clip, Choices::Clip) && !clip.empty()) {
            const auto names = scene.clip_names();
            const auto next = std::find(names.begin(), names.end(), clip);
            const auto current = std::find(names.begin(), names.end(), scene.clip_label());
            if (next != names.end())
                scene.next_clip(static_cast<int>(next - current));
            elapsed_ms_ = 0;
            backwards_ = false;
        }
        clip = scene.clip_label();
        switch (button_row({{playing_ ? "Pause" : "Play", nullptr, "prototype.play"},
                            {"Restart"},
                            {"Set default", nullptr, "prototype.default"}})) {
        case 0:
            if (!playing_ && elapsed_ms_ >= scene.clip_duration() - 0.001)
                elapsed_ms_ = 0;
            playing_ = !playing_;
            break;
        case 1:
            elapsed_ms_ = 0;
            backwards_ = false;
            playing_ = true;
            break;
        case 2:
            edit.list("defanim", true)->set("name", clip);
            break;
        default:
            break;
        }
        const auto seconds = static_cast<float>(scene.clip_duration() / 1000);
        float at = static_cast<float>(elapsed_ms_ / 1000);
        if (seconds > 0 && ImGui::SliderFloat(prop("Time"), &at, 0, seconds, "%.2f s")) {
            playing_ = false;
            elapsed_ms_ = std::min(double(at) * 1000, scene.clip_duration() - 0.001);
        }
        ImGui::SliderFloat(prop("Speed"), &playback_rate_, 0.05f, 3.0f, "%.2fx");
        if (wide_button("Add clip settings", nullptr, "prototype.add_clip")) {
            auto& group = *edit.list("animations", true);
            if (std::none_of(group.children.begin(), group.children.end(), [&](const auto& n) {
                    return vfs::fold_case(n.get_string("name").value_or("")) == vfs::fold_case(clip);
                })) {
                auto& node = VehicleEdit::append(group, "animation");
                node.set("name", clip);
                node.set("speed", 1.0f);
                node.set("mode", 1);
            }
        }
    } else {
        ImGui::TextDisabled("No compatible clips on this model");
    }
    if (auto* group = edit.list("animations")) {
        for (std::size_t i = 0; i < group->children.size(); ++i) {
            auto& node = group->children[i];
            if (node.name != "animation")
                continue;
            ImGui::PushID(static_cast<int>(i));
            const bool shown = ImGui::TreeNodeEx("clip", ImGuiTreeNodeFlags_AllowOverlap, "%s",
                                                 node.get_string("name").value_or("(unknown)").c_str());
            const bool remove = remove_button("Remove settings");
            if (shown) {
                number(node, "speed", "Speed", 1, 0, 1);
                option(node, "mode", "Mode");
                ImGui::TreePop();
            }
            ImGui::PopID();
            if (remove) {
                VehicleEdit::erase(*group, i);
                break;
            }
        }
    }
}

void LightTools::prototype_fields(VehicleEdit& edit, PrototypeKind kind) {
    auto& root = *edit.root();
    const auto pick = [&](PropertyNode& node, const char* key, const char* label, Choices source) {
        auto value = node.get_string(key).value_or("");
        if (selector(label, value, source))
            node.set(key, std::move(value));
    };
    if (kind == PrototypeKind::Particle) {
        pick(root, "ModelName", "Emitter", Choices::Emitter);
        ImGui::TextWrapped("Particle effects have no mesh preview.");
    } else {
        pick(root, "ModelName", "Model", Choices::Model);
        if (kind == PrototypeKind::Vehicle) {
            int task = root.get_int("TaskType").value_or(0);
            if (vehicle_type("Type", task))
                root.set("TaskType", task);
        }
        const bool person = kind == PrototypeKind::Person;
        if (std::string livery = root.get_string(codec::legacy::kLiveryKey).value_or("");
            liveries_ && (kind == PrototypeKind::Vehicle || !livery.empty() ||
                          (person && root.get_int("SquadType").value_or(0) > 0))) {
            constexpr std::string_view kNative = ".oeproto.toml";
            std::string unit = target_; // the game calls it by its .e4p name
            if (unit.ends_with(kNative)) {
                unit.replace(unit.size() - kNative.size(), kNative.size(), ".e4p");
            }
            if (liveries_->field(unit, root.get_string("Name").value_or(""), livery)) {
                if (livery.empty()) {
                    std::erase_if(root.properties, [](const auto& p) { return p.key == codec::legacy::kLiveryKey; });
                } else {
                    root.set(codec::legacy::kLiveryKey, std::move(livery));
                }
            }
        }
        if (kind == PrototypeKind::Person) {
            if (ImGui::CollapsingHeader("Person traits", ImGuiTreeNodeFlags_DefaultOpen)) {
                option(root, "Role", "Role");
                option(root, "SquadType", "Service");
                option(root, "Gender", "Gender");
                option(root, "Voice", "Voice");
                if (root.get_int("Role") == 5 || root.get_int("AnimalRole").value_or(0) != 0) {
                    option(root, "AnimalRole", "Animal role");
                }
                float vest = root.get_float("OEVest").value_or(0);
                if (ImGui::SliderFloat(prop("Vest"), &vest, 0, 1, "%.2f", ImGuiSliderFlags_AlwaysClamp))
                    root.set("OEVest", vest);
                ui_mark("prototype.vest");
                if (ImGui::TreeNode("Resistance")) {
                    constexpr const char* labels[] = {"Unknown",  "Fire",    "Shot",     "Energy",
                                                      "Drowning", "Nuclear", "Chemical", "Biological"};
                    for (int i = 0; i < 8; ++i) {
                        float value = 0;
                        if (const auto* group = edit.list("Resistance")) {
                            for (const auto& entry : group->children) {
                                if (entry.get_int("index") == i)
                                    value = entry.get_float("value").value_or(0);
                            }
                        }
                        if (ImGui::DragFloat(prop(labels[i]), &value, 1, 0, 1000000, "%.1f",
                                             ImGuiSliderFlags_AlwaysClamp))
                            edit.resistance(i, value);
                    }
                    ImGui::TreePop();
                }
            }
        }
        if (kind == PrototypeKind::OpenHouse && ImGui::CollapsingHeader("Jump pad target")) {
            bool used =
                edit.list("JumppadTarget") && edit.list("JumppadTarget")->get_int("IsUsed").value_or(0);
            if (ImGui::Checkbox(prop("Use target"), &used)) {
                auto& target = *edit.list("JumppadTarget", true);
                target.set("IsUsed", int(used));
                if (!target.find("m00")) {
                    for (int i = 0; i < 9; ++i)
                        target.set("m0" + std::to_string(i), i % 4 == 0 ? 1.0f : 0.0f);
                }
            }
            if (used)
                vector_field(*edit.list("JumppadTarget"), "Target (m)", "PosX", "PosY", "PosZ");
        }
        animation_fields(edit);
        physics_fields(edit);
        fire_fields(edit);
        if (ImGui::CollapsingHeader("Appearance")) {
            option(root, "ShadowCull", "Shadow culling");
            toggle(root, "CastShadow", "Cast shadow", true);
            toggle(root, "ReceiveShadow", "Receive shadow", true);
            toggle(root, "FakeShadow", "Fake shadow");
            toggle(root, "Lit", "Lit");
            toggle(root, "Ambient", "Ambient");
            toggle(root, "PureAmbient", "Pure ambient");
            toggle(root, "Reflection", "Reflection");
            toggle(root, "AlphaReflection", "Alpha reflection");
            toggle(root, "DirtSpot", "Dirt spot");
            if (root.get_int("DirtSpot") == 1)
                pick(root, "DirtSpotTexture", "Texture", Choices::Dirt);
        }
    }
    const bool connects = std::any_of(root.children.begin(), root.children.end(), [](const auto& group) {
        return std::any_of(group.children.begin(), group.children.end(), [](const auto& part) {
            return part.name == "Child" && !part.get_string("Name").value_or("").empty();
        });
    });
    if (connects && ImGui::CollapsingHeader("Water connectors")) {
        for (auto& group : root.children) {
            for (auto& part : group.children) {
                if (part.name != "Child") continue;
                const auto name = part.get_string("Name").value_or("");
                if (name.empty()) continue;
                ImGui::PushID(&part);
                if (ImGui::TreeNode(std::string(name).c_str())) {
                    const int previous = part.get_int("HoseSize").value_or(0);
                    option(part, "HoseSize", "Hose size");
                    if (part.get_int("HoseSize").value_or(0) > 0) {
                        if (!previous && !part.get_int("WaterDirection")) part.set("WaterDirection", 0);
                        option(part, "WaterDirection", "Direction");
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
        }
    }
    if (ImGui::CollapsingHeader("Placement and terrain")) {
        option(root, "Placement", "Placement");
        option(root, "TerrainClass", "Terrain class");
        ui_mark("prototype.terrain");
        pick(root, "TerrainNameN", "Normal", Choices::Terrain);
        pick(root, "TerrainNameHB", "Half burned", Choices::Terrain);
        pick(root, "TerrainNameFB", "Burned", Choices::Terrain);
    }
    const bool flags_open = ImGui::CollapsingHeader("Flags");
    ui_mark("prototype.flags");
    if (flags_open) {
        ImGui::PushID("prototype_flags");
        int flags = root.get_int("Flags").value_or(0);
        if (flag_fields(flags))
            root.set("Flags", flags);
        ImGui::PopID();
    }
}

void LightTools::physics_fields(VehicleEdit& edit) {
    const bool open = ImGui::CollapsingHeader("Physics");
    ui_mark("prototype.physics");
    if (!open)
        return;
    ImGui::Checkbox(prop("Show shapes"), &show_collision_);
    ui_mark("physics.show");
    if (ImGui::Checkbox(prop("Hide children"), &hide_children_)) {
        shown_tree_.reset();
        preview_revision_ = ~std::uint64_t{0};
    }
    if (edit.root()->get_int("Collision") == 0)
        ImGui::TextDisabled("Collision is switched off.");
    auto* physics = edit.list("PhysicsObject");
    if (physics && physics->find("FileRef")) {
        auto file = physics->get_string("FileRef").value_or("");
        if (selector("Reference", file, Choices::Prototype))
            physics->set("FileRef", file);
        if (!file.empty()) {
            toggle(*physics, "Enabled", "Physics enabled");
            toggle(*physics, "UseAlwayPhysicsGeometry", "Always geometry");
            ImGui::TextWrapped("Bodies belong to the referenced prototype.");
            return;
        }
    }
    if (wide_button("Add rigid body", nullptr, "physics.add")) {
        edit.add_body();
        physics = edit.list("PhysicsObject");
        show_collision_ = true;
    }
    if (!physics)
        return;
    toggle(*physics, "Enabled", "Physics enabled");
    ImGui::SetItemTooltip("Rigid body");
    toggle(*physics, "static", "Static");
    toggle(*physics, "freezed", "Freeze at startup");
    toggle(*physics, "UseAlwayPhysicsGeometry", "Always geometry");
    vector_field(*physics, "Offset (m)", "modelTransX", "modelTransY", "modelTransZ");
    int body_index = -1;
    for (auto& body : physics->children) {
        if (body.name != "RigidBody")
            continue;
        ++body_index;
        ImGui::PushID(body_index);
        const bool expanded =
            ImGui::TreeNodeEx("body", ImGuiTreeNodeFlags_DefaultOpen, "Body %d", body_index + 1);
        if (expanded) {
            vector_field(body, "Position (m)", "x", "y", "z");
            number(body, "rollfrict", "Rolling friction");
            const std::string mark = "physics.shape." + std::to_string(body_index);
            const int pressed = button_row({{"Add shape", nullptr, mark.c_str()},
                                            {"Remove body", nullptr, nullptr, true, true}});
            if (pressed == 0) {
                VehicleEdit::add_shape(body);
                show_collision_ = true;
                ImGui::TreePop(); // its children moved: the rest is drawn next frame
                ImGui::PopID();
                return;
            }
            if (pressed == 1) {
                if (!edit.remove_physics(body_index))
                    log_.add("Cannot remove bodies connected by joints.");
                ImGui::TreePop();
                ImGui::PopID();
                return;
            }
            int shape_index = -1;
            for (auto& shape : body.children) {
                if (shape.name != "Geom")
                    continue;
                ++shape_index;
                ImGui::PushID(shape_index);
                if (ImGui::TreeNodeEx("shape", ImGuiTreeNodeFlags_DefaultOpen, "Shape %d", shape_index + 1)) {
                    const auto previous = shape.get_int("class").value_or(1);
                    option(shape, "class", "Shape");
                    ImGui::SetItemTooltip(
                        "Physics shape");
                    const auto type = shape.get_int("class").value_or(1);
                    if (type != previous) {
                        for (const auto* key : {"width", "height", "length", "radius"}) {
                            if (!shape.find(key))
                                shape.set(key, model::kUnitsPerMetre *
                                                   (std::string_view(key) == "radius" ? 0.5f : 1.0f));
                        }
                    }
                    vector_field(shape, "Centre (m)", "x", "y", "z");
                    vector_field(shape, "XYZ (deg)", "Yaw", "Pitch", "Roll", std::numbers::pi_v<float> / 180);
                    constexpr float unit = model::kUnitsPerMetre;
                    if (type == 1) {
                        number(shape, "width", "X (m)", unit, 0.001f);
                        number(shape, "height", "Y (m)", unit, 0.001f);
                    } else {
                        number(shape, "radius", "Radius (m)", unit, 0.001f);
                    }
                    if (type != 2)
                        number(shape, "length", "Z (m)", unit, 0.001f);
                    number(shape, "mass", "Mass");
                    number(shape, "density", "Density");
                    number(shape, "friction", "Friction");
                    number(shape, "bounce", "Bounce");
                    number(shape, "bounceVel", "Bounce velocity");
                    PropertyNode* route = nullptr;
                    if (auto* routes = edit.list("RouterCollisions")) {
                        for (auto& item : routes->children) {
                            if (item.name == "Collision" && item.get_int("body") == body_index &&
                                item.get_int("geom") == shape_index)
                                route = &item;
                        }
                    }
                    bool blocks = route && route->get_int("collision").value_or(0);
                    if (ImGui::Checkbox(prop("Router collision"), &blocks)) {
                        if (!route) {
                            route = &VehicleEdit::append(*edit.list("RouterCollisions", true), "Collision");
                            route->set("body", body_index);
                            route->set("geom", shape_index);
                        }
                        route->set("collision", int(blocks));
                    }
                    const int pressed_shape =
                        button_row({{"Clone"}, {"Remove shape", nullptr, nullptr, true, true}});
                    if (pressed_shape >= 0) {
                        if (pressed_shape == 0) {
                            auto copy = shape;
                            VehicleEdit::append(body, "Geom") = std::move(copy);
                        } else
                            edit.remove_physics(body_index, shape_index);
                        ImGui::TreePop();
                        ImGui::PopID();
                        ImGui::TreePop();
                        ImGui::PopID();
                        return;
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

void LightTools::refresh_overlays() {
    const auto& tree = document_->definition().tree;
    collision_preview_ = codec::legacy::collision_shapes(tree);
    fire_preview_ = codec::legacy::fire_prototype(tree).children;
    const auto* root = tree.root.child("Prototype");
    const auto* physics = root ? root->child("PhysicsObject") : nullptr;
    if (!physics || root->get_int("Collision") == 0 || !collision_preview_.empty()) {
        return;
    }
    // Person prototypes often share one external set of bodies. Read it once per reference.
    const auto file = physics->get_string("FileRef").value_or("");
    if (file.empty()) {
        return;
    }
    if (file != physics_reference_) {
        physics_reference_ = file;
        referenced_shapes_.clear();
        const auto read = [this](const std::string& path) { return view_.loader().read(path); };
        if (auto source = codec::legacy::read_prototype_tree(read, file)) {
            referenced_shapes_ = codec::legacy::collision_shapes(*source);
        }
    }
    collision_preview_ = referenced_shapes_;
}

void LightTools::overlay_label(ImDrawList& draw, Vec2 from, const editor::PickView& view, Vec3 point,
                               const std::string& text, std::uint32_t color) {
    const auto p = editor::project(view, point);
    if (!p || !(p->x >= 0 && p->x <= view.size.x && p->y >= 0 && p->y <= view.size.y)) {
        return;
    }
    const ImVec2 center{from.x + p->x, from.y + p->y};
    draw.AddCircleFilled(center, 5, IM_COL32(0, 0, 0, 215));
    draw.AddCircleFilled(center, 3, color);
    // Many building parts have the same origin. Stack their names and cap dense clusters.
    if (label_positions_.size() >= 48) {
        return;
    }
    const float height = ImGui::GetTextLineHeight() + 6;
    const float width = ImGui::CalcTextSize(text.c_str()).x + 12;
    const float x = std::clamp(p->x + 10, 4.f, std::max(4.f, view.size.x - width - 4));
    float y = std::max(4.f, p->y - height * 0.5f);
    while (std::any_of(label_positions_.begin(), label_positions_.end(), [&](Vec2 pos) {
        return std::abs(pos.x - x) < std::max(180.f, width) && std::abs(pos.y - y) < height + 1;
    })) {
        y += height + 2;
    }
    if (y + height > view.size.y) {
        return;
    }
    label_positions_.push_back({x, y});
    const ImVec2 corner{from.x + x, from.y + y};
    draw.AddLine(center, {corner.x, corner.y + height * 0.5f}, color);
    draw.AddRectFilled(corner, {corner.x + width, corner.y + height}, IM_COL32(12, 19, 28, 230), 4);
    draw.AddText({corner.x + 6, corner.y + 3}, color, text.c_str());
}

void LightTools::draw_overlays(ImDrawList& draw, Vec2 from, const editor::PickView& view) {
    if (!show_collision_ && !show_fire_) {
        return;
    }
    constexpr auto green = IM_COL32(80, 255, 170, 255);
    constexpr auto orange = IM_COL32(255, 145, 66, 255);
    constexpr auto yellow = IM_COL32(255, 221, 80, 255);
    const auto line = [&](Vec3 a, Vec3 b, ImU32 color) {
        const auto p = editor::project(view, a);
        const auto q = editor::project(view, b);
        if (p && q) {
            const ImVec2 first{from.x + p->x, from.y + p->y}, last{from.x + q->x, from.y + q->y};
            draw.AddLine(first, last, IM_COL32(0, 0, 0, 155), 3.5f);
            draw.AddLine(first, last, color, 1.6f);
        }
    };
    float bottom = from.y + view.size.y;
    const auto notice = [&](const char* text) {
        bottom -= ImGui::GetTextLineHeight() + 10;
        draw.AddRectFilled({from.x + 5, bottom}, {from.x + ImGui::CalcTextSize(text).x + 17,
                           bottom + ImGui::GetTextLineHeight() + 6}, IM_COL32(12, 19, 28, 225), 4);
        draw.AddText({from.x + 11, bottom + 3}, IM_COL32_WHITE, text);
    };
    if (show_fire_) {
        const bool preview = placing_ == Placing::Fire && fire_hit_.has_value();
        if (fire_preview_.empty() && !preview) {
            notice("No fire sources");
        } else {
            notice("Fire   Orange = inner radius    Yellow = outer radius");
        }
        const auto radii = [&](Vec3 center, float inner, float outer) {
            const auto ring = [&](float radius, ImU32 color) {
                if (!(radius > 0 && radius < 100000)) {
                    return;
                }
                const auto at = [&](int j) {
                    const float angle = static_cast<float>(j) * std::numbers::pi_v<float> / 32;
                    return Vec3{center.x + radius * std::cos(angle), center.y + radius * std::sin(angle),
                                center.z};
                };
                auto previous = at(0);
                for (int j = 1; j <= 64; ++j) {
                    const auto next = at(j);
                    line(previous, next, color);
                    previous = next;
                }
            };
            ring(inner, orange);
            ring(outer, yellow);
        };
        for (std::size_t i = 0; i < std::min<std::size_t>(64, fire_preview_.size()); ++i) {
            const auto& fire = fire_preview_[i];
            radii(fire.position, fire.inner_radius, fire.outer_radius);
        }
        if (preview) {
            radii(*fire_hit_, fire_inner_, fire_outer_);
            overlay_label(draw, from, view, *fire_hit_, "Place here", green);
        }
    }
    if (show_collision_ && collision_preview_.empty()) {
        const auto* root = document_->definition().tree.root.child("Prototype");
        notice(root && root->get_int("Collision") == 0 ? "Collision is disabled" : "No collision shapes");
    }
    const auto shapes = show_collision_ ? std::span(collision_preview_) : std::span<model::CollisionShape>{};
    for (const auto& s : shapes) {
        const auto matrix = render::affine(s.rotation, s.centre);
        const auto edge = [&](Vec3 a, Vec3 b) {
            line(render::transform_point(matrix, a), render::transform_point(matrix, b), green);
        };
        const auto h = s.half;
        using Type = model::CollisionShape::Type;
        if (s.type == Type::Box) {
            for (float a : {-1.f, 1.f})
                for (float b : {-1.f, 1.f}) {
                    edge({-h.x, a * h.y, b * h.z}, {h.x, a * h.y, b * h.z});
                    edge({a * h.x, -h.y, b * h.z}, {a * h.x, h.y, b * h.z});
                    edge({a * h.x, b * h.y, -h.z}, {a * h.x, b * h.y, h.z});
                }
        } else {
            for (int i = 0; i < 32; ++i) {
                const auto point = [&](int j) {
                    const float angle = static_cast<float>(j) * std::numbers::pi_v<float> / 16;
                    return Vec2{h.x * std::cos(angle), h.y * std::sin(angle)};
                };
                const auto a = point(i), b = point(i + 1);
                if (s.type == Type::Sphere) {
                    edge({a.x, a.y, 0}, {b.x, b.y, 0});
                    edge({a.x, 0, a.y}, {b.x, 0, b.y});
                    edge({0, a.x, a.y}, {0, b.x, b.y});
                } else {
                    for (float z : {-h.z, h.z})
                        edge({a.x, a.y, z}, {b.x, b.y, z});
                    if (i % 8 == 0)
                        edge({a.x, a.y, -h.z}, {a.x, a.y, h.z});
                }
            }
        }
    }
    // Draw the labels last so edges never run through the text.
    int index = 0;
    for (const auto& shape : shapes) {
        using Type = model::CollisionShape::Type;
        const char* type = shape.type == Type::Box ? "Box" : shape.type == Type::Sphere ? "Sphere" : "Cylinder";
        overlay_label(draw, from, view, shape.centre, std::string(type) + " " + std::to_string(++index), green);
    }
    if (show_fire_) {
        for (std::size_t i = 0; i < std::min<std::size_t>(64, fire_preview_.size()); ++i) {
            const auto& fire = fire_preview_[i];
            overlay_label(draw, from, view, fire.position, "Fire #" + std::to_string(fire.id), orange);
        }
    }
}

void LightTools::fire_fields(VehicleEdit& edit) {
    const bool open = ImGui::CollapsingHeader("Fire and damage");
    ui_mark("prototype.fire");
    if (!open)
        return;
    auto& root = *edit.root();
    const auto pick = [&](PropertyNode& node, const char* key, const char* label, Choices source) {
        auto value = node.get_string(key).value_or("");
        if (selector(label, value, source))
            node.set(key, std::move(value));
    };
    pick(root, "Material", "Material", Choices::Material);
    pick(root, "HalfBurnedModelName", "Half burned", Choices::Model);
    pick(root, "FullBurnedModelName", "Burned", Choices::Model);
    if (ImGui::Combo(prop("Preview state"), &burn_preview_, "Normal\0Half burned\0Burned\0")) {
        shown_tree_.reset();
        preview_revision_ = ~std::uint64_t{0};
    }
    if (root.find("SmokeLevelDuration"))
        number(root, "SmokeLevelDuration", "Smoke (s)");
    if (ImGui::TreeNode("Explosion")) {
        auto* explosion = edit.list("Explosion");
        auto emitter = explosion ? explosion->get_string("Emitter").value_or("") : "";
        if (!emitter.empty()) {
            emitter = emitter.substr(emitter.find_last_of("/\\:") + 1);
            emitter = emitter.substr(0, emitter.find_last_of('.'));
        }
        if (selector("Emitter", emitter, Choices::Emitter)) {
            edit.list("Explosion", true)
                ->set("Emitter", emitter.empty() ? std::string{} : "mod:/Emitter/" + emitter + ".xml");
        }
        explosion = edit.list("Explosion");
        auto wreck = explosion ? explosion->get_string("Wreck").value_or("") : "";
        if (selector("Wreck", wreck, Choices::Prototype))
            edit.list("Explosion", true)->set("Wreck", wreck);
        ImGui::TreePop();
    }
    using Mode = editor::FirePlacement::Mode;
    const auto place = [&](Mode mode, bool under_root, std::size_t index, const PropertyNode* source) {
        fire_placement_ = {mode, document_->revision(), under_root, index};
        fire_inner_ = source ? source->get_float("InnerRadius").value_or(0) : model::kUnitsPerMetre;
        fire_outer_ = source ? std::max(fire_inner_, source->get_float("OuterRadius").value_or(0))
                             : model::kUnitsPerMetre * 2;
        fire_hit_.reset();
        if (!show_model_) {
            show_model_ = true;
            shown_tree_.reset();
            preview_revision_ = ~std::uint64_t{0};
        }
        show_fire_ = true;
        placing_ = Placing::Fire;
    };
    const bool placing = placing_ == Placing::Fire;
    switch (button_row({{"Add source", nullptr, "fire.add"},
                        {placing ? "Cancel" : "Place source", nullptr, "fire.place"}})) {
    case 0:
        edit.add_fire_source();
        return;
    case 1:
        if (placing) {
            placing_ = Placing::None;
        } else {
            place(Mode::Add, false, 0, nullptr);
        }
        break;
    default:
        break;
    }
    for (auto* parent : {&root, edit.list("Children")}) {
        if (!parent)
            continue;
        ImGui::PushID(parent == &root ? "root" : "children");
        for (std::size_t i = 0; i < parent->children.size(); ++i) {
            auto& fire = parent->children[i];
            if (fire.name != "FireChild")
                continue;
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::TreeNode("source", "%s #%d", fire.get_string("Name").value_or("Source").c_str(),
                                fire.get_int("ID").value_or(-1))) {
                const int pressed = button_row({{"Move"},
                                                {"Duplicate"},
                                                {"Remove", nullptr, nullptr, true, true}});
                if (pressed == 0) place(Mode::Move, parent == &root, i, &fire);
                if (pressed == 1) place(Mode::Duplicate, parent == &root, i, &fire);
                std::string name = fire.get_string("Name").value_or("");
                if (text_field("Name", name))
                    fire.set("Name", name);
                pick(fire, "Material", "Material", Choices::Material);
                vector_field(fire, "Source (m)", "PosX", "PosY", "PosZ");
                number(fire, "InnerRadius", "Inner (m)", model::kUnitsPerMetre);
                number(fire, "OuterRadius", "Outer (m)", model::kUnitsPerMetre);
                toggle(fire, "Inhouse", "Indoors");
                toggle(fire, "Unlink", "Unlink");
                for (auto key : {"SmallFire", "LargeFire", "Smutpatch"}) {
                    ImGui::PushID(key);
                    if (prototype_group(key, (std::string("fire.add.") + key).c_str()))
                        VehicleEdit::append(fire, key);
                    for (std::size_t j = 0; j < fire.children.size(); ++j) {
                        auto& effect = fire.children[j];
                        if (effect.name != key)
                            continue;
                        ImGui::PushID(static_cast<int>(j));
                        if (effect.name == "Smutpatch") {
                            pick(effect, "smuttex", "Texture", Choices::Smut);
                            for (auto dimension : {"width", "height"}) {
                                int size = effect.get_int(dimension).value_or(4);
                                if (ImGui::InputInt(prop(dimension), &size))
                                    effect.set(dimension, std::max(1, size));
                            }
                            vector_field(effect, "Centre (m)", "centerX", "centerY", "centerZ");
                            vector_field(effect, "Target (m)", "targetX", "targetY", "targetZ");
                            number(effect, "rayradius", "Radius (m)", model::kUnitsPerMetre);
                        } else {
                            pick(effect, "Effect", "Effect", Choices::Emitter);
                            vector_field(effect, "Offset (m)", "PosX", "PosY", "PosZ");
                            vector_field(effect, "Rotation", "RotX", "RotY", "RotZ", 1);
                        }
                        const bool remove = button_row({{"Remove", nullptr, nullptr, true, true}}) == 0;
                        ImGui::PopID();
                        if (remove) {
                            VehicleEdit::erase(fire, j);
                            break;
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
                if (pressed == 2) {
                    VehicleEdit::erase(*parent, i);
                    ImGui::PopID();
                    ImGui::PopID();
                    return;
                }
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
}

} // namespace oe::editor_app

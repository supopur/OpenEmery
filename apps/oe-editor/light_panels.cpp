// The light editor's panels: the lists, the fields of what is selected, the step sequencer and the
// preview's switches.

#include "light_tools.hpp"

#include "ui_script.hpp"

#include "oe/render/beacons.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>

namespace oe::editor_app {
namespace {

constexpr float kMetre = model::kUnitsPerMetre;
constexpr float kDegrees = std::numbers::pi_v<float> / 180;
constexpr const char* kShapes[] = {"Omni (all round)", "Round spot", "Wide flood", "Linear bar head"};
constexpr const char* kWigWags[] = {"No wig-wag", "Head left", "Head right", "Tail left", "Tail right"};
constexpr const char* kStandardGroups[] = {"stage1", "stage2", "stage3", "ta_left", "ta_right", "ta_center"};

bool contains(const std::vector<std::string>& list, const std::string& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

void set_member(std::vector<std::string>& list, const std::string& name, bool member) {
    if (member && !contains(list, name)) {
        list.push_back(name);
    } else if (!member) {
        std::erase(list, name);
    }
}

bool color_field(const char* label, model::Color8& color) {
    float v[3] = {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f};
    if (!ImGui::ColorEdit3(label, v)) {
        return false;
    }
    const auto byte = [](float x) {
        return static_cast<std::uint8_t>(std::clamp(x, 0.0f, 1.0f) * 255 + 0.5f);
    };
    color = {byte(v[0]), byte(v[1]), byte(v[2]), color.a};
    return true;
}

bool position_field(Vec3& position) {
    float v[3] = {position.x, position.y, position.z};
    if (!ImGui::DragFloat3("Position", v, 0.5f, 0, 0, "%.1f")) {
        return false;
    }
    position = {v[0], v[1], v[2]};
    return true;
}

// A value that may be left to the default: a checkbox, and the field when it is set.
template <class T, class Field>
bool optional_field(const char* label, std::optional<T>& value, T initial, Field field) {
    ImGui::PushID(label);
    bool set = value.has_value();
    bool changed = ImGui::Checkbox("##set", &set);
    if (changed) {
        value = set ? std::optional<T>(initial) : std::nullopt;
    }
    ImGui::SameLine();
    if (value) {
        changed = field(label, *value) || changed;
    } else {
        ImGui::TextDisabled("%s: default", label);
    }
    ImGui::PopID();
    return changed;
}

std::string joined(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& s : list) {
        out += out.empty() ? s : ", " + s;
    }
    return out;
}

const char* lamp_group_name(model::LightGroup group) {
    constexpr const char* kNames[] = {"standard",     "brake",         "blue",           "head",
                                      "special",      "traffic green", "traffic yellow", "traffic red",
                                      "left blinker", "right blinker"};
    return kNames[static_cast<std::size_t>(group)];
}

} // namespace

std::span<const BeaconPreset> beacon_presets() {
    // Starting points, to be changed: not measured on any product.
    static const std::array<BeaconPreset, 4> presets = [] {
        const auto make = [](float rpm, int beams, float cone, float metres, model::LightShape shape) {
            model::Beacon b;
            b.id = "beacon";
            b.rpm = rpm;
            b.beams = beams;
            b.cone = cone;
            b.range = metres * kMetre;
            b.shape = shape;
            return b;
        };
        using S = model::LightShape;
        return std::array<BeaconPreset, 4>{{{"Rotating mirror", make(150, 1, 16, 25, S::Round)},
                                            {"LED, two beams", make(200, 2, 14, 30, S::Round)},
                                            {"Bar corner, wide", make(120, 2, 30, 18, S::Wide)},
                                            {"Four beams, linear", make(90, 4, 12, 20, S::Linear)}}};
    }();
    return presets;
}

std::uint64_t LightTools::field_gesture() {
    if (field_ == 0) {
        field_ = edit_->new_gesture();
    }
    return field_;
}

void LightTools::end_field() {
    if (field_ != 0 && !ImGui::IsAnyItemActive()) {
        field_ = 0;
        history().seal();
    }
}

bool LightTools::text_field(const char* label, std::string& value) {
    const ImGuiID id = ImGui::GetID(label);
    std::array<char, 80> fresh{};
    std::snprintf(fresh.data(), fresh.size(), "%s", value.c_str());
    char* buffer = id == text_id_ ? text_.data() : fresh.data();
    ImGui::InputText(label, buffer, fresh.size());
    if (ImGui::IsItemActivated()) {
        text_id_ = id;
        text_ = fresh;
    }
    if (id != text_id_) {
        return false;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        text_id_ = 0;
        value = text_.data();
        return true;
    }
    if (ImGui::IsItemDeactivated()) {
        text_id_ = 0;
    }
    return false;
}

bool LightTools::group_checkboxes(std::vector<std::string>& names) {
    bool changed = false;
    for (const model::LightGroupDef& g : setup().groups) {
        bool member = contains(names, g.name);
        if (ImGui::Checkbox(g.name.c_str(), &member)) {
            set_member(names, g.name, member);
            changed = true;
        }
        ui_mark("member." + g.name);
    }
    return changed;
}

void LightTools::add_pattern() {
    if (const auto at = edit_->add_pattern()) {
        shown_pattern_ = setup().patterns[*at].id;
        select(Kind::Pattern, shown_pattern_);
    }
}

// --- The lists ---------------------------------------------------------------------------------

void LightTools::outliner() {
    ImGui::TextDisabled("%s%s", name_.c_str(), dirty() ? "*" : "");
    if (!reason_.empty()) {
        ImGui::TextWrapped("%s", reason_.c_str());
    }
    if (ImGui::Button("Add light")) {
        placing_ = Placing::Light;
    }
    ui_mark("lights.add");
    ImGui::SameLine();
    if (ImGui::Button("Add beacon")) {
        placing_ = Placing::Beacon;
    }
    ui_mark("lights.add_beacon");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##preset", beacon_presets()[preset_].name)) {
        for (std::size_t i = 0; i < beacon_presets().size(); ++i) {
            if (ImGui::Selectable(beacon_presets()[i].name, i == preset_)) {
                preset_ = i;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(lamps_.empty());
    if (ImGui::Button("Convert legacy")) {
        if (edit_->convert(lamps_)) {
            groups_on_.clear();
            for (const model::LightGroupDef& g : setup().groups) {
                groups_on_.push_back(g.name);
            }
            picked_ = {};
        } else {
            log_.add("the prototype has no blue or special lights to convert");
        }
    }
    ImGui::SetItemTooltip("Replaces lights, patterns and groups by the flashing lights of the prototype;\n"
                          "beacons stay");
    ui_mark("lights.convert");
    ImGui::SameLine();
    if (ImGui::Button("Take over all")) {
        edit_->take_over(lamps_);
    }
    ui_mark("lights.take_over");
    ImGui::EndDisabled();

    const auto row = [&](Kind kind, const std::string& name, const std::string& text,
                         const std::string& mark) {
        if (ImGui::Selectable(text.c_str(), picked_.kind == kind && picked_.name == name)) {
            select(kind, name);
            if (kind == Kind::Pattern) {
                shown_pattern_ = name;
            }
        }
        ui_mark(mark);
    };
    ImGui::SeparatorText("Lights");
    for (const model::SetupLight& l : setup().lights) {
        const model::Color8 c = l.color.value_or(model::Color8{40, 90, 255, 255});
        ImGui::PushID(l.id.c_str());
        ImGui::ColorButton("##color", ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1),
                           ImGuiColorEditFlags_NoTooltip,
                           ImVec2(ImGui::GetFontSize() * 0.8f, ImGui::GetFontSize() * 0.8f));
        ImGui::SameLine();
        std::string text = l.id;
        for (const std::uint32_t id : l.legacy) {
            text += "  (lamp " + std::to_string(id) + ")";
        }
        row(Kind::Light, l.id, text, "row.light." + l.id);
        ImGui::PopID();
    }
    std::vector<std::uint32_t> listed;
    for (std::size_t i = 0; i < lamps_.size(); ++i) {
        const model::Light& lamp = lamps_[i];
        if (taken(lamp.id) || std::find(listed.begin(), listed.end(), lamp.id) != listed.end()) {
            continue;
        }
        listed.push_back(lamp.id);
        char text[64];
        std::snprintf(text, sizeof text, "lamp %u, %s", lamp.id, lamp_group_name(lamp.group));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if (ImGui::Selectable(text, picked_.kind == Kind::Lamp && picked_.lamp == lamp.id,
                              ImGuiSelectableFlags_AllowDoubleClick)) {
            select_lamp(i);
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                take_over_lamp(lamp.id);
            }
        }
        ImGui::PopStyleColor();
        ui_mark("row.lamp." + std::to_string(lamp.id));
    }

    ImGui::SeparatorText("Beacons");
    for (const model::Beacon& b : setup().beacons) {
        row(Kind::Beacon, b.id, b.id, "row.beacon." + b.id);
    }

    ImGui::SeparatorText("Patterns");
    for (const model::StepPattern& p : setup().patterns) {
        row(Kind::Pattern, p.id, p.id, "row.pattern." + p.id);
    }
    if (ImGui::SmallButton("New pattern")) {
        add_pattern();
    }
    ui_mark("lights.add_pattern");

    ImGui::SeparatorText("Groups (checked: previewed)");
    for (const model::LightGroupDef& g : setup().groups) {
        ImGui::PushID(g.name.c_str());
        bool on = contains(groups_on_, g.name);
        if (ImGui::Checkbox("##on", &on)) {
            set_member(groups_on_, g.name, on);
        }
        ui_mark("preview." + g.name);
        ImGui::SameLine();
        row(Kind::Group, g.name, g.name + "  (priority " + std::to_string(g.priority) + ")",
            "row.group." + g.name);
        ImGui::PopID();
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##new_group", "Add group...")) {
        for (const char* name : kStandardGroups) {
            if (!group_index(name) && ImGui::Selectable(name)) {
                if (const auto at = edit_->add_group(name)) {
                    groups_on_.push_back(setup().groups[*at].name);
                    select(Kind::Group, setup().groups[*at].name);
                }
            }
        }
        if (ImGui::Selectable("group")) {
            if (const auto at = edit_->add_group("group")) {
                select(Kind::Group, setup().groups[*at].name);
            }
        }
        ImGui::EndCombo();
    }
    ui_mark("lights.add_group");
}

// --- What is selected --------------------------------------------------------------------------

void LightTools::inspector() {
    end_field();
    ImGui::PushID(static_cast<int>(picked_.kind));
    ImGui::PushID(picked_.name.c_str());
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 6);
    bool shown = false;
    switch (picked_.kind) {
    case Kind::Light:
    case Kind::Polygon:
    case Kind::Quad:
        if (const auto i = light_index(picked_.name)) {
            light_fields(*i);
            shown = true;
        }
        break;
    case Kind::Beacon:
        if (const auto i = beacon_index(picked_.name)) {
            beacon_fields(*i);
            shown = true;
        }
        break;
    case Kind::Pattern:
        if (const auto i = pattern_index(picked_.name)) {
            pattern_fields(*i);
            shown = true;
        }
        break;
    case Kind::Group:
        if (const auto i = group_index(picked_.name)) {
            group_fields(*i);
            shown = true;
        }
        break;
    case Kind::Lamp:
        if (picked_.at < lamps_.size()) {
            lamp_fields();
            shown = true;
        }
        break;
    case Kind::None:
        break;
    }
    if (!shown) {
        setup_fields();
    }
    ImGui::PopItemWidth();
    ImGui::PopID();
    ImGui::PopID();
}

void LightTools::lamp_fields() {
    const std::size_t at = picked_.at;
    const model::Light& lamp = lamps_[at];
    const std::uint32_t id = lamp.id, count = editor::lamp_count(lamps_, id);
    ImGui::Text("Legacy lamp %u, %s", id, lamp_group_name(lamp.group));
    if (count > 1) {
        ImGui::TextDisabled("%u of %u of this number", editor::lamp_instance(lamps_, at) + 1, count);
    }
    Vec3 position = editor::lamp_place(setup(), lamps_, at);
    if (position_field(position)) {
        set_position(position, field_gesture());
    }
    ui_mark("lamp.position");
    ImGui::SetItemTooltip("Moves the corona and the light it casts; lit polygons stay");
    ImGui::TextDisabled("%zu polygons%s%s", lamp.polygons.size(), lamp.corona ? ", corona" : "",
                        lamp.glow ? ", radiation quad" : "");
    ImGui::BeginDisabled(std::none_of(setup().moves.begin(), setup().moves.end(),
                                      [&](const model::LightMove& m) { return m.legacy == id; }));
    if (ImGui::Button("Put back")) {
        edit_->remove_moves(id);
    }
    ui_mark("lamp.put_back");
    ImGui::EndDisabled();
    if (!taken(id)) {
        ImGui::TextDisabled("It flashes as the prototype has it until a light takes it over.");
        if (ImGui::Button("Take over")) {
            take_over_lamp(id);
        }
        ui_mark("lamp.take_over");
        return;
    }
    for (const model::SetupLight& l : setup().lights) {
        if (std::find(l.legacy.begin(), l.legacy.end(), id) != l.legacy.end() &&
            ImGui::Button(("Back to light " + l.id).c_str())) {
            select(Kind::Light, l.id);
            break;
        }
    }
}

// The lit polygons and the radiation quad of a light, under its fields.
void LightTools::surface_fields(std::size_t i) {
    model::SetupLight l = setup().lights[i];
    const auto texture_field = [&](const char* label, std::string& name) {
        if (!text_field(label, name)) {
            return false;
        }
        if (name.find_first_of("/\\") != std::string::npos) {
            log_.add("a texture is a file name in Textures/Lightmaps/, without a folder");
            return false;
        }
        return true;
    };
    const auto color_and_alpha = [](model::Color8& c) {
        bool did = color_field("Colour", c);
        int alpha = c.a;
        if (ImGui::SliderInt("Opacity", &alpha, 0, 255)) {
            c.a = static_cast<std::uint8_t>(alpha);
            did = true;
        }
        return did;
    };
    std::uint32_t polygons = 0;
    bool quad = false;
    for (const model::Light& lamp : lamps_) {
        if (std::find(l.legacy.begin(), l.legacy.end(), lamp.id) != l.legacy.end()) {
            polygons += static_cast<std::uint32_t>(lamp.polygons.size());
            quad = quad || lamp.glow.has_value();
        }
    }
    bool changed = false;

    ImGui::SeparatorText("Lit polygons");
    if (l.polygons.empty() && polygons > 0) {
        ImGui::TextDisabled("%u of the lamp's own.", polygons);
        if (ImGui::Button("Edit them")) {
            edit_->own_surfaces(i, lamps_);
            return;
        }
        ui_mark("light.own_polygons");
    }
    for (std::size_t p = 0; p < l.polygons.size(); ++p) {
        const bool picked = picked_.kind == Kind::Polygon && picked_.at == p;
        const std::string name = "Polygon " + std::to_string(p + 1) + " (" +
                                 std::to_string(l.polygons[p].points.size()) + " corners)";
        if (ImGui::Selectable(name.c_str(), picked)) {
            picked_ = {Kind::Polygon, l.id, 0, p};
        }
        ui_mark("light.polygon." + std::to_string(p));
        if (!picked) {
            continue;
        }
        ImGui::Indent();
        model::LitPolygon& polygon = l.polygons[p];
        changed = color_and_alpha(polygon.color) || changed;
        int blend = static_cast<int>(polygon.blend);
        if (ImGui::Combo("Blend", &blend, "Brighten\0Glow\0Darken\0")) {
            polygon.blend = static_cast<model::PolygonBlend>(blend);
            changed = true;
        }
        changed = texture_field("Texture", polygon.texture) || changed;
        if (ImGui::Button("Remove polygon")) {
            remove_picked();
            ImGui::Unindent();
            return;
        }
        ImGui::Unindent();
    }
    if (ImGui::Button("Add polygon")) {
        placing_ = Placing::Polygon;
        points_.clear();
        points_light_ = l.id;
    }
    ImGui::SetItemTooltip("Click its corners on the model, Enter or right click to finish");
    ui_mark("light.add_polygon");

    ImGui::SeparatorText("Radiation on the ground");
    if (l.glow) {
        const bool picked = picked_.kind == Kind::Quad;
        if (ImGui::Selectable("Quad", picked)) {
            picked_ = {Kind::Quad, l.id};
        }
        ui_mark("light.quad");
        ImGui::Indent();
        changed = color_field("Quad colour", l.glow->color) || changed;
        changed = texture_field("Quad texture", l.glow->texture) || changed;
        if (ImGui::Button("Remove quad")) {
            l.glow.reset();
            changed = true;
            select(Kind::Light, l.id);
        }
        ImGui::Unindent();
    } else {
        if (quad) {
            ImGui::TextDisabled("The lamp's own.");
        }
        if (ImGui::Button(quad ? "Edit it" : "Add quad")) {
            add_quad(i);
            return;
        }
        ui_mark("light.add_quad");
    }
    if (!l.legacy.empty() && (!l.polygons.empty() || l.glow)) {
        ImGui::TextDisabled("These replace the lamp's; with all removed it has its own again.");
    }
    if (changed) {
        edit_->set_light(i, std::move(l), field_gesture());
    }
}

void LightTools::setup_fields() {
    editor::LightSettings next{setup().sync, setup().blue_switch};
    bool changed = ImGui::Checkbox("Synced with other vehicles", &next.sync);
    ImGui::SetItemTooltip("Patterns run from the world clock: all synced vehicles flash together");
    ImGui::SeparatorText("Blue light switch turns on");
    changed = group_checkboxes(next.blue_switch) || changed;
    if (setup().groups.empty()) {
        ImGui::TextDisabled("No groups yet.");
    }
    if (changed) {
        edit_->set_settings(std::move(next));
    }
    const std::vector<std::string> problems = editor::light_problems(setup(), lamps_);
    if (!problems.empty()) {
        ImGui::SeparatorText("To look at");
        for (const std::string& p : problems) {
            ImGui::Bullet();
            ImGui::TextWrapped("%s", p.c_str());
        }
    }
}

void LightTools::light_fields(std::size_t i) {
    model::SetupLight l = setup().lights[i];
    if (text_field("Id", l.id)) {
        if (l.id != setup().lights[i].id && edit_->set_light(i, l)) {
            select(Kind::Light, l.id);
        }
        return;
    }
    ui_mark("light.id");
    bool changed = false;
    if (!l.legacy.empty()) {
        std::string lamps = "Takes over lamp";
        for (const std::uint32_t id : l.legacy) {
            lamps += " " + std::to_string(id);
        }
        ImGui::TextDisabled("%s", lamps.c_str());
        changed = optional_field("Position", l.position, light_position(l).value_or(Vec3{}),
                                 [](const char*, Vec3& v) { return position_field(v); });
        ImGui::SetItemTooltip("Moves where the light comes from; the lamp's corona and polygons stay");
        for (std::size_t at = 0; at < lamps_.size(); ++at) {
            if (std::find(l.legacy.begin(), l.legacy.end(), lamps_[at].id) != l.legacy.end()) {
                ImGui::PushID(static_cast<int>(at));
                const std::string label = "Move corona of lamp " + std::to_string(lamps_[at].id);
                if (ImGui::Button(label.c_str())) {
                    select_lamp(at);
                }
                ui_mark("light.move_corona." + std::to_string(at));
                ImGui::PopID();
            }
        }
    } else if (l.position) {
        changed = position_field(*l.position);
    }
    changed = optional_field("Colour", l.color, model::Color8{40, 90, 255, 255},
                             [](const char* label, model::Color8& c) { return color_field(label, c); }) ||
              changed;
    changed = optional_field("Range", l.range, 15 * kMetre,
                             [](const char* label, float& v) {
                                 float metres = v / kMetre;
                                 const bool did = ImGui::DragFloat(label, &metres, 0.2f, 0.5f, 200, "%.1f m");
                                 v = metres * kMetre;
                                 return did;
                             }) ||
              changed;
    changed = optional_field("Intensity", l.intensity, 1.0f,
                             [](const char* label, float& v) {
                                 return ImGui::DragFloat(label, &v, 0.02f, 0, 16, "%.2f");
                             }) ||
              changed;
    changed = optional_field("Shape", l.shape, model::LightShape::Round,
                             [](const char* label, model::LightShape& v) {
                                 int at = static_cast<int>(v);
                                 const bool did = ImGui::Combo(label, &at, kShapes, IM_ARRAYSIZE(kShapes));
                                 v = static_cast<model::LightShape>(at);
                                 return did;
                             }) ||
              changed;
    changed = optional_field(
                  "Direction", l.direction, Vec3{1, 0, 0},
                  [](const char* label, Vec3& v) {
                      float a[2] = {std::atan2(v.y, v.x) / kDegrees,
                                    std::atan2(v.z, std::hypot(v.x, v.y)) / kDegrees};
                      if (!ImGui::DragFloat2(label, a, 1, -180, 180, "%.0f deg")) {
                          return false;
                      }
                      const float yaw = a[0] * kDegrees, pitch = std::clamp(a[1], -90.0f, 90.0f) * kDegrees;
                      v = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
                      return true;
                  }) ||
              changed;
    changed = optional_field("Cone", l.cone, 45.0f,
                             [](const char* label, float& v) {
                                 return ImGui::DragFloat(label, &v, 0.5f, 2, 89, "%.0f deg");
                             }) ||
              changed;
    int source = static_cast<int>(l.source);
    if (ImGui::Combo("Source", &source, "LED\0Halogen\0")) {
        l.source = static_cast<model::LightSource>(source);
        changed = true;
    }
    if (l.source == model::LightSource::Halogen) {
        changed = ImGui::DragFloat("Rise", &l.rise, 0.005f, 0, 2, "%.2f s") || changed;
        changed = ImGui::DragFloat("Fall", &l.fall, 0.005f, 0, 2, "%.2f s") || changed;
    }
    changed = optional_field("Flash", l.flash, model::Flash{2, 0, 0, true},
                             [](const char* label, model::Flash& f) {
                                 bool did = ImGui::DragFloat(label, &f.rate_hz, 0.05f, 0, 20, "%.2f Hz");
                                 ImGui::Indent();
                                 did = ImGui::DragFloat("Phase", &f.phase, 0.01f, 0, 1, "%.2f") || did;
                                 did = ImGui::DragFloat("Cut-off", &f.threshold, 0.01f, 0, 1, "%.2f") || did;
                                 did = ImGui::Checkbox("Full above the cut-off", &f.full) || did;
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;
    ImGui::SetItemTooltip("How it flashes in a group that has no pattern row for it");
    changed = optional_field("Corona", l.corona, model::Corona{"", 30},
                             [this](const char*, model::Corona& c) {
                                 bool did = ImGui::DragFloat("Corona size", &c.size, 0.5f, 0, 500, "%.0f");
                                 ImGui::Indent();
                                 did = text_field("Texture", c.texture) || did;
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;

    ImGui::SeparatorText("Groups");
    for (std::size_t g = 0; g < setup().groups.size(); ++g) {
        model::LightGroupDef group = setup().groups[g];
        bool member = contains(group.lights, l.id);
        if (ImGui::Checkbox(group.name.c_str(), &member)) {
            set_member(group.lights, l.id, member);
            edit_->set_group(g, std::move(group));
        }
        ui_mark("member." + setup().groups[g].name);
    }
    for (const model::StepPattern& p : setup().patterns) {
        for (std::size_t r = 0; r < p.rows.size(); ++r) {
            if (contains(p.rows[r].lights, l.id)) {
                ImGui::TextDisabled("Row %zu of pattern %s", r + 1, p.id.c_str());
            }
        }
    }
    if (changed) {
        edit_->set_light(i, std::move(l), field_gesture());
        return;
    }
    ImGui::Separator();
    const std::string id = l.id;
    if (ImGui::Button("Mirror to the other side")) {
        select(Kind::Light, id); // not the polygon or quad that may be picked
        mirror_picked();
        return;
    }
    ui_mark("light.mirror");
    ImGui::SameLine();
    if (ImGui::Button("Remove")) {
        select(Kind::Light, id);
        remove_picked();
        return;
    }
    ui_mark("light.remove");
    surface_fields(i);
}

void LightTools::beacon_fields(std::size_t i) {
    model::Beacon b = setup().beacons[i];
    if (text_field("Id", b.id)) {
        if (b.id != setup().beacons[i].id && edit_->set_beacon(i, b)) {
            select(Kind::Beacon, b.id);
        }
        return;
    }
    bool changed = position_field(b.position);
    changed = color_field("Colour", b.color) || changed;
    if (ImGui::BeginCombo("Preset", "Apply...")) {
        for (const BeaconPreset& preset : beacon_presets()) {
            if (ImGui::Selectable(preset.name)) {
                b.rpm = preset.beacon.rpm;
                b.beams = preset.beacon.beams;
                b.cone = preset.beacon.cone;
                b.range = preset.beacon.range;
                b.shape = preset.beacon.shape;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    changed = ImGui::DragFloat("Speed", &b.rpm, 1, -600, 600, "%.0f rpm") || changed;
    ui_mark("beacon.speed");
    ImGui::SetItemTooltip("Turns a minute; negative: clockwise");
    changed = ImGui::SliderInt("Beams", &b.beams, 1, model::kMaxBeams) || changed;
    changed = ImGui::DragFloat("Cone", &b.cone, 0.25f, 2, 89, "%.0f deg") || changed;
    float metres = b.range / kMetre;
    if (ImGui::DragFloat("Range", &metres, 0.2f, 0.5f, 200, "%.1f m")) {
        b.range = metres * kMetre;
        changed = true;
    }
    changed = ImGui::DragFloat("Intensity", &b.intensity, 0.02f, 0, 16, "%.2f") || changed;
    int shape = static_cast<int>(b.shape);
    if (ImGui::Combo("Shape", &shape, kShapes, IM_ARRAYSIZE(kShapes))) {
        b.shape = static_cast<model::LightShape>(shape);
        changed = true;
    }
    changed = ImGui::DragFloat("Start at", &b.start, 1, -360, 360, "%.0f deg") || changed;
    changed = optional_field("Sweep", b.sweep, std::array<float, 2>{-45, 45},
                             [](const char* label, std::array<float, 2>& v) {
                                 return ImGui::DragFloatRange2(label, &v[0], &v[1], 1, -180, 180, "%.0f deg");
                             }) ||
              changed;
    ui_mark("beacon.sweep");
    changed = optional_field("Freeze", b.angle, 0.0f,
                             [](const char* label, float& v) {
                                 return ImGui::DragFloat(label, &v, 1, -180, 180, "%.0f deg");
                             }) ||
              changed;
    ui_mark("beacon.freeze");
    changed = optional_field("Corona", b.corona, model::Corona{"", 40},
                             [this](const char*, model::Corona& c) {
                                 bool did = ImGui::DragFloat("Corona size", &c.size, 0.5f, 0, 500, "%.0f");
                                 ImGui::Indent();
                                 did = text_field("Texture", c.texture) || did;
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;
    ImGui::SeparatorText("Groups");
    changed = group_checkboxes(b.groups) || changed;
    std::vector<std::uint32_t> flashing;
    for (const model::Light& lamp : lamps_) {
        if ((lamp.group == model::LightGroup::Blue || lamp.group == model::LightGroup::Special) &&
            std::find(flashing.begin(), flashing.end(), lamp.id) == flashing.end()) {
            flashing.push_back(lamp.id);
        }
    }
    if (!flashing.empty() && ImGui::TreeNode("Hides legacy lamps")) {
        for (const std::uint32_t id : flashing) {
            bool hides = std::find(b.replaces.begin(), b.replaces.end(), id) != b.replaces.end();
            if (ImGui::Checkbox(("lamp " + std::to_string(id)).c_str(), &hides)) {
                if (hides) {
                    b.replaces.push_back(id);
                } else {
                    std::erase(b.replaces, id);
                }
                changed = true;
            }
        }
        ImGui::TreePop();
    }
    if (changed) {
        edit_->set_beacon(i, std::move(b), field_gesture());
        return;
    }
    ImGui::Separator();
    if (ImGui::Button("Mirror to the other side")) {
        mirror_picked();
    }
    ui_mark("beacon.mirror");
    ImGui::SameLine();
    if (ImGui::Button("Remove")) {
        remove_picked();
    }
    ui_mark("beacon.remove");
}

void LightTools::pattern_fields(std::size_t i) {
    model::StepPattern p = setup().patterns[i];
    if (text_field("Id", p.id)) {
        if (p.id != setup().patterns[i].id && edit_->set_pattern(i, p)) {
            select(Kind::Pattern, p.id);
            shown_pattern_ = p.id;
        }
        return;
    }
    ImGui::TextDisabled("Its rows are in the Sequencer panel.");
    ImGui::SeparatorText("Groups");
    for (std::size_t g = 0; g < setup().groups.size(); ++g) {
        model::LightGroupDef group = setup().groups[g];
        bool member = contains(group.patterns, p.id);
        if (ImGui::Checkbox(group.name.c_str(), &member)) {
            set_member(group.patterns, p.id, member);
            edit_->set_group(g, std::move(group));
        }
        ui_mark("member." + setup().groups[g].name);
    }
    ImGui::Separator();
    if (ImGui::Button("Remove pattern")) {
        remove_picked();
    }
}

void LightTools::group_fields(std::size_t i) {
    model::LightGroupDef g = setup().groups[i];
    if (text_field("Name", g.name)) {
        const std::string old = setup().groups[i].name;
        if (g.name != old && edit_->set_group(i, g)) {
            select(Kind::Group, g.name);
            std::replace(groups_on_.begin(), groups_on_.end(), old, g.name);
        }
        return;
    }
    bool changed = ImGui::DragInt("Priority", &g.priority, 0.1f, -100, 100);
    ImGui::SetItemTooltip("A light in several groups that are on follows the highest one");
    bool blue = contains(setup().blue_switch, g.name);
    if (ImGui::Checkbox("The blue light switch turns it on", &blue)) {
        editor::LightSettings next{setup().sync, setup().blue_switch};
        set_member(next.blue_switch, g.name, blue);
        edit_->set_settings(std::move(next));
    }
    ImGui::SeparatorText("Patterns");
    for (const model::StepPattern& p : setup().patterns) {
        bool member = contains(g.patterns, p.id);
        if (ImGui::Checkbox(p.id.c_str(), &member)) {
            set_member(g.patterns, p.id, member);
            changed = true;
        }
        ui_mark("member." + p.id);
    }
    ImGui::SeparatorText("Lights without a pattern row");
    for (const model::SetupLight& l : setup().lights) {
        bool member = contains(g.lights, l.id);
        if (ImGui::Checkbox(l.id.c_str(), &member)) {
            set_member(g.lights, l.id, member);
            changed = true;
        }
    }
    if (changed) {
        edit_->set_group(i, std::move(g), field_gesture());
        return;
    }
    ImGui::Separator();
    if (ImGui::Button("Remove group")) {
        remove_picked();
    }
    ui_mark("group.remove");
}

// --- The step sequencer ------------------------------------------------------------------------

void LightTools::sequencer(double time) {
    end_field();
    if (setup().patterns.empty()) {
        ImGui::TextDisabled("No pattern.");
        ImGui::SameLine();
        if (ImGui::SmallButton("New pattern")) {
            add_pattern();
        }
        ui_mark("sequencer.new");
        return;
    }
    const std::size_t i = pattern_index(shown_pattern_).value_or(0);
    shown_pattern_ = setup().patterns[i].id;
    const float em = ImGui::GetFontSize();

    ImGui::SetNextItemWidth(10 * em);
    if (ImGui::BeginCombo("##pattern", shown_pattern_.c_str())) {
        for (const model::StepPattern& p : setup().patterns) {
            if (ImGui::Selectable(p.id.c_str(), p.id == shown_pattern_)) {
                shown_pattern_ = p.id;
                select(Kind::Pattern, p.id);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (ImGui::Button("New")) {
        add_pattern();
        return;
    }
    ui_mark("sequencer.new");
    ImGui::SameLine();
    model::StepPattern p = setup().patterns[i];
    ImGui::SetNextItemWidth(7 * em);
    if (ImGui::DragFloat("steps a minute", &p.bpm, 2, 1, 6000, "%.0f")) {
        p.bpm = std::clamp(p.bpm, 1.0f, 60000.0f);
        edit_->set_pattern(i, p, field_gesture());
    }
    ui_mark("sequencer.bpm");
    ImGui::SameLine();
    int steps = static_cast<int>(p.steps);
    ImGui::SetNextItemWidth(6 * em);
    if (ImGui::InputInt("steps", &steps, 1, 4)) {
        edit_->set_steps(i, static_cast<std::uint32_t>(std::clamp(steps, 1, 64)));
    }
    ui_mark("sequencer.steps");
    ImGui::SameLine();
    if (ImGui::Button("Add row")) {
        ImGui::OpenPopup("add_row");
    }
    ui_mark("sequencer.add_row");
    if (ImGui::BeginPopup("add_row")) {
        for (const model::SetupLight& l : setup().lights) {
            if (ImGui::Selectable(l.id.c_str())) {
                edit_->add_row(i, {{l.id}, model::WigWag::None, 0});
            }
            ui_mark("row_for." + l.id);
        }
        if (setup().lights.empty()) {
            ImGui::TextDisabled("Add or take over a light first.");
        }
        ImGui::EndPopup();
    }
    for (const bool tail : {false, true}) {
        ImGui::SameLine();
        if (ImGui::Button(tail ? "Tail wig-wag" : "Head wig-wag")) {
            if (!edit_->add_wigwag(i, lamps_, tail)) {
                log_.add(std::string(tail ? "brake" : "head") +
                         " lamps cannot wig-wag: each side needs lamps with ids of its own");
            }
        }
        ui_mark(tail ? "sequencer.tail" : "sequencer.head");
    }

    p = setup().patterns[i];
    const float label = 14 * em, height = ImGui::GetFrameHeight();
    const float cell =
        std::max(0.9f * em, std::min(2.2f * em, (ImGui::GetContentRegionAvail().x - label - em) /
                                                    static_cast<float>(p.steps)));
    ImGui::BeginChild("grid", ImVec2(0, 0), 0, ImGuiWindowFlags_HorizontalScrollbar);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const std::uint32_t head = render::pattern_step(p.bpm, p.steps, time);
    for (std::size_t r = 0; r < p.rows.size(); ++r) {
        model::PatternRow row = p.rows[r];
        ImGui::PushID(static_cast<int>(r));
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<float>(r + 1) * height));
        std::string text = joined(row.lights);
        if (row.wigwag != model::WigWag::None) {
            text += std::string("  [") + kWigWags[static_cast<std::size_t>(row.wigwag)] + "]";
        }
        if (ImGui::Button((text + "##row").c_str(), ImVec2(label - 4, height - 2))) {
            ImGui::OpenPopup("row");
        }
        ui_mark("sequencer.row." + std::to_string(r));
        if (ImGui::BeginPopup("row")) {
            int wigwag = static_cast<int>(row.wigwag);
            bool changed = ImGui::Combo("Wig-wag", &wigwag, kWigWags, IM_ARRAYSIZE(kWigWags));
            row.wigwag = static_cast<model::WigWag>(wigwag);
            ImGui::SeparatorText("Lights of the row");
            for (const model::SetupLight& l : setup().lights) {
                bool member = contains(row.lights, l.id);
                if (ImGui::Checkbox(l.id.c_str(), &member)) {
                    set_member(row.lights, l.id, member);
                    changed = true;
                }
            }
            if (ImGui::Button("Remove row") || row.lights.empty()) {
                edit_->remove_row(i, r);
                ImGui::CloseCurrentPopup();
            } else if (changed) {
                model::StepPattern next = p;
                next.rows[r] = std::move(row);
                edit_->set_pattern(i, std::move(next));
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    p = setup().patterns[i]; // the popup may have changed it

    // The grid: one button, painted over by dragging.
    const ImVec2 grid(origin.x + label, origin.y + height);
    const float width = cell * static_cast<float>(p.steps);
    const float rows = static_cast<float>(p.rows.size()) * height;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    for (std::uint32_t s = 0; s < p.steps; s += 4) {
        char number[8];
        std::snprintf(number, sizeof number, "%u", s + 1);
        draw.AddText(ImVec2(grid.x + static_cast<float>(s) * cell + 2, origin.y),
                     ImGui::GetColorU32(ImGuiCol_TextDisabled), number);
    }
    ImGui::SetCursorScreenPos(grid);
    ImGui::InvisibleButton("cells", ImVec2(width, std::max(height, rows)));
    ui_mark("sequencer.grid");
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto step_at = static_cast<int>(std::floor((mouse.x - grid.x) / cell));
    const auto row_at = static_cast<int>(std::floor((mouse.y - grid.y) / height));
    const bool over = row_at >= 0 && row_at < static_cast<int>(p.rows.size()) && step_at >= 0 &&
                      step_at < static_cast<int>(p.steps);
    if (ImGui::IsItemActivated() && over) {
        painting_ = true;
        paint_on_ = (p.rows[static_cast<std::size_t>(row_at)].on >> step_at & 1) == 0;
        history().seal();
        paint_gesture_ = edit_->new_gesture();
    }
    if (painting_) {
        if (ImGui::IsItemActive() && over) {
            edit_->set_cell(i, static_cast<std::size_t>(row_at), static_cast<std::uint32_t>(step_at),
                            paint_on_, paint_gesture_);
        }
        if (!ImGui::IsItemActive()) {
            painting_ = false;
            history().seal();
        }
    }
    p = setup().patterns[i];
    for (std::size_t r = 0; r < p.rows.size(); ++r) {
        // A row's cells in its first light's colour.
        std::optional<model::Color8> color;
        if (const auto l = light_index(p.rows[r].lights.front())) {
            color = setup().lights[*l].color;
        }
        const model::Color8 c = color.value_or(model::Color8{40, 90, 255, 255});
        for (std::uint32_t s = 0; s < p.steps; ++s) {
            const ImVec2 a(grid.x + static_cast<float>(s) * cell + 1,
                           grid.y + static_cast<float>(r) * height + 1);
            const ImVec2 b(a.x + cell - 2, a.y + height - 3);
            const bool on = (p.rows[r].on >> s & 1) != 0;
            const int shade = (s / 4) % 2 == 0 ? 52 : 40;
            draw.AddRectFilled(a, b,
                               on ? IM_COL32(c.r, c.g, c.b, 255) : IM_COL32(shade, shade, shade + 4, 255), 2);
        }
    }
    const float x = grid.x + static_cast<float>(head) * cell;
    draw.AddRect(ImVec2(x, grid.y), ImVec2(x + cell, grid.y + std::max(height, rows)),
                 IM_COL32(255, 210, 40, 220), 2.0f, 2.0f);
    if (p.rows.empty()) {
        draw.AddText(ImVec2(grid.x + 4, grid.y + 3), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                     "No rows yet.");
    }
    ImGui::EndChild();
}

// --- The preview's switches --------------------------------------------------------------------

void LightTools::toolbar() {
    const auto box = [](const char* label, bool& value, const char* mark) {
        ImGui::Checkbox(label, &value);
        ui_mark(mark);
        ImGui::SameLine();
    };
    box("Blue switch", switch_blue_, "preview.blue");
    box("Head", head_, "preview.head");
    box("Brake", brake_, "preview.brake");
    box("Special", special_, "preview.special");
    box("Left", left_, "preview.left");
    box("Right", right_, "preview.right");
    box("Beacons", beacons_on_, "preview.beacons");
    box("Handles", handles_, "preview.handles");
}

} // namespace oe::editor_app

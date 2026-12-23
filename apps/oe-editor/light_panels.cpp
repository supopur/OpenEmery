// The light editor's panels: the lists, the fields of what is selected, the step sequencer and the
// preview's switches.

#include "light_tools.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/native/prototype.hpp"
#include "oe/render/beacons.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"
#include "imgui_internal.h" // a checkbox that shows "some"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>
#include <unordered_set>
#include <utility>

namespace oe::editor_app {
namespace {

constexpr float kMetre = model::kUnitsPerMetre;
constexpr float kDegrees = std::numbers::pi_v<float> / 180;
constexpr const char* kShapes[] = {"Omni", "Spot", "Wide", "Linear"};
constexpr const char* kWigWags[] = {"None", "Head left", "Head right", "Tail left", "Tail right"};
constexpr const char* kStandardGroups[] = {"stage1", "stage2", "stage3", "ta_left", "ta_right", "ta_center", "ta_closed"};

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
    if (!ImGui::ColorEdit3(label, v, ImGuiColorEditFlags_NoInputs)) {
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

// A checkbox that is ticked (all), empty (none) or mixed (some); true when clicked, and then
// `all` says what the click asks for.
bool some_checkbox(const char* label, std::size_t ticked, std::size_t of, bool& all) {
    const bool mixed = ticked != 0 && ticked != of;
    bool value = of != 0 && ticked == of;
    if (mixed) {
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
    }
    const bool clicked = ImGui::Checkbox(label, &value);
    if (mixed) {
        ImGui::PopItemFlag();
    }
    all = ticked != of;
    return clicked;
}

// One field of several lights: each one's value, or none where it is left to the default.
template <class T> struct Values {
    std::vector<std::optional<T>> each;
    std::size_t set() const {
        return static_cast<std::size_t>(
            std::count_if(each.begin(), each.end(), [](const auto& v) { return v.has_value(); }));
    }
    T first_or(T fallback) const {
        for (const auto& v : each) {
            if (v) {
                return *v;
            }
        }
        return fallback;
    }
    bool differ(const std::function<bool(const T&, const T&)>& same) const {
        std::optional<T> first;
        for (const auto& v : each) {
            if (v && first && !same(*first, *v)) {
                return true;
            }
            first = first ? first : v;
        }
        return set() != 0 && set() != each.size();
    }
};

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

void LightTools::context_menu() {
    if (!ImGui::BeginPopup("light_menu")) {
        return;
    }
    const auto item = [&](const char* label, Action action, const char* mark) {
        if (ImGui::MenuItem(label, key_text(binding(action).chord).c_str(), false, can(action))) {
            run(action);
        }
        ui_mark(mark);
    };
    const bool lamps_only = picked_.kind == Kind::Lamp && selected_ids().empty();
    if (!lamps_only) {
        item("Grab", Action::ModalGrab, "menu.grab");
        item("Rotate", Action::ModalRotate, "menu.rotate");
    }
    if (lamps_only) {
        if (!taken(picked_.lamp) && ImGui::MenuItem("Use in patterns")) {
            take_over_lamp(picked_.lamp);
        }
        item("Delete", Action::Delete, "menu.delete");
    } else {
        if (picked_.kind != Kind::Pattern && picked_.kind != Kind::Group) {
            item("Duplicate", Action::Duplicate, "menu.duplicate");
            item("Mirror", Action::Mirror, "menu.mirror");
            item("Copy", Action::Copy, "menu.copy");
            item("Paste", Action::Paste, "menu.paste");
            ImGui::Separator();
        }
        item("Delete", Action::Delete, "menu.delete");
    }
    ImGui::EndPopup();
}

namespace {

// A section of the outliner, its "Add" button on the header line.
bool section(const char* title, std::size_t count, const char* add_tip, const char* mark, bool open,
             bool& add, const char* button = "Add") {
    char text[64];
    std::snprintf(text, sizeof text, "%s %zu###%s", title, count, title);
    const bool shown = ImGui::CollapsingHeader(text, ImGuiTreeNodeFlags_AllowOverlap |
                                                         (open ? ImGuiTreeNodeFlags_DefaultOpen : 0));
    add = false;
    if (add_tip) {
        ImGui::SameLine();
        const float at = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - button_width(button);
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), at));
        ImGui::PushID(title);
        add = ImGui::SmallButton(button);
        ui_mark(mark);
        tip(add_tip);
        ImGui::PopID();
    }
    return shown;
}

} // namespace

void LightTools::outliner(const std::function<void()>& marker_group) {
    prune_selection();
    ImGui::TextDisabled("%s%s", name_.c_str(), dirty() ? "*" : "");
    tip(name_.c_str());
    if (!reason_.empty()) {
        ImGui::TextUnformatted("Read only");
        help(reason_.c_str());
    }
    if (vehicle_) {
        vehicle_outliner(marker_group);
        return;
    }
    ImGui::BeginDisabled(lamps().empty());
    if (ImGui::Button("Patterns")) {
        if (edit_->convert(lamps())) {
            groups_on_.clear();
            for (const model::LightGroupDef& g : setup().groups) {
                groups_on_.push_back(g.name);
            }
            clear_selection();
        } else {
            log_.add("the prototype has no blue or special lamps to make patterns from");
        }
    }
    ui_mark("lights.patterns");
    tip("Replace lights, patterns and groups by stage patterns made from the blue and special lamps. Beacons stay.");
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##search", "Search", search_.data(), search_.size());
    ui_mark("lights.search");

    ImGui::BeginChild("lists");
    list_rows();
    ImGui::EndChild();
    if (std::exchange(remove_after_, false)) { // after the lists: it changes what they show
        remove_picked();
    }
    if (std::exchange(open_menu_, false)) {
        ImGui::OpenPopup("light_menu");
    }
    context_menu();
}

void LightTools::list_rows() {
    const std::string query = vfs::fold_case(search_.data());
    const auto wanted = [&](const std::string& text) {
        return query.empty() || vfs::fold_case(text).find(query) != std::string::npos;
    };
    rows_.clear();
    // One row: the name, a menu on the right button and, where it can be removed, an "x".
    const auto row = [&](const Pick& pick, const std::string& text, const std::string& mark,
                         const std::string& about, bool removable, float reserve = 0) {
        const bool many = pick.kind == Kind::Light || pick.kind == Kind::Beacon || pick.kind == Kind::Lamp;
        const bool on = many ? selected(pick) : picked_.kind == pick.kind && picked_.name == pick.name;
        if (many) {
            rows_.push_back(pick);
        }
        ImGui::PushID(mark.c_str());
        const float width =
            ImGui::GetContentRegionAvail().x - (removable ? remove_button_width() : 0) - reserve;
        if (ImGui::Selectable(text.c_str(), on, ImGuiSelectableFlags_AllowDoubleClick,
                              ImVec2(std::max(1.0f, width), 0))) {
            const ImGuiIO& io = ImGui::GetIO();
            if (many) {
                click(pick, io.KeyCtrl, io.KeyShift);
            } else {
                select(pick.kind, pick.name);
            }
            if (pick.kind == Kind::Pattern) {
                shown_pattern_ = pick.name;
            }
            if (pick.kind == Kind::Lamp && !taken(pick.lamp) &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                take_over_lamp(pick.lamp);
            }
        }
        ui_mark(mark);
        if (!about.empty()) {
            tip(about.c_str());
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            if (!on) {
                many ? select_one(pick) : select(pick.kind, pick.name);
            }
            // Outside this row's and the list's ids, where context_menu() looks for it.
            open_menu_ = true;
        }
        if (removable && remove_button("Delete")) {
            many ? select_one(pick) : select(pick.kind, pick.name);
            remove_after_ = true;
        }
        if (removable) {
            ui_mark("delete." + mark);
        }
        ImGui::PopID();
    };
    bool add = false;

    // Groups first: their switches must not end up below a long list.
    if (section("Groups", setup().groups.size(), "Add a group", "lights.add_group", true, add)) {
        for (const model::LightGroupDef& g : setup().groups) {
            ImGui::PushID(g.name.c_str());
            bool on = contains(groups_on_, g.name);
            if (ImGui::Checkbox("##on", &on)) {
                set_member(groups_on_, g.name, on);
            }
            ui_mark("preview." + g.name);
            tip("Preview");
            ImGui::SameLine();
            row({Kind::Group, g.name}, g.name, "row.group." + g.name,
                "Priority " + std::to_string(g.priority) + ". Click selects its lights.", true);
            ImGui::PopID();
        }
    }
    if (add) {
        ImGui::OpenPopup("new_group");
    }
    if (ImGui::BeginPopup("new_group")) {
        const auto add_group = [&](const char* name) {
            if (const auto at = edit_->add_group(name)) {
                groups_on_.push_back(setup().groups[*at].name);
                select(Kind::Group, setup().groups[*at].name);
            }
        };
        for (const char* name : kStandardGroups) {
            if (!group_index(name) && ImGui::Selectable(name)) {
                add_group(name);
            }
            ui_mark(std::string("group.") + name);
        }
        if (ImGui::Selectable("group")) {
            add_group("group");
        }
        ImGui::EndPopup();
    }

    const bool searching = !query.empty();
    if (searching) {
        ImGui::SetNextItemOpen(true);
    }
    if (section("Lights", setup().lights.size(), "Add a light: then click on the model", "lights.add", true,
                add)) {
        for (const model::SetupLight& l : setup().lights) {
            std::string about;
            for (const std::uint32_t id : l.legacy) {
                about += (about.empty() ? "Lamp " : ", ") + std::to_string(id);
            }
            if (!wanted(l.id + " " + about)) {
                continue;
            }
            const model::Color8 c = l.color.value_or(model::Color8{40, 90, 255, 255});
            ImGui::PushID(l.id.c_str());
            const float side = ImGui::GetFontSize() * 0.8f;
            ImGui::ColorButton("##color", ImVec4(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, 1),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(side, side));
            ImGui::SameLine();
            row({Kind::Light, l.id}, l.id, "row.light." + l.id, about, true);
            ImGui::PopID();
        }
    }
    if (add) {
        placing_ = Placing::Light;
    }

    if (searching) {
        ImGui::SetNextItemOpen(true);
    }
    if (section("Beacons", setup().beacons.size(), "Add a beacon: then click on the model",
                "lights.add_beacon", true, add)) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##preset", beacon_presets()[preset_].name)) {
            for (std::size_t i = 0; i < beacon_presets().size(); ++i) {
                if (ImGui::Selectable(beacon_presets()[i].name, i == preset_)) {
                    preset_ = i;
                }
            }
            ImGui::EndCombo();
        }
        tip("What \"Add\" places");
        for (const model::Beacon& b : setup().beacons) {
            if (wanted(b.id)) {
                row({Kind::Beacon, b.id}, b.id, "row.beacon." + b.id, "", true);
            }
        }
    }
    if (add) {
        placing_ = Placing::Beacon;
    }

    if (section("Patterns", setup().patterns.size(), "Add a flash pattern", "lights.add_pattern", true,
                add)) {
        for (const model::StepPattern& p : setup().patterns) {
            row({Kind::Pattern, p.id}, p.id, "row.pattern." + p.id, "Its rows: the Sequencer", true);
        }
    }
    if (add) {
        add_pattern();
    }

    // The prototype's lamps (those no light has taken over; a taken one is under its light).
    std::vector<std::size_t> own;
    for (std::size_t i = 0; i < lamps().size(); ++i) {
        if (!taken(lamps()[i].id)) {
            own.push_back(i);
        }
    }
    if (searching) {
        ImGui::SetNextItemOpen(true);
    }
    if (section("Lamps", own.size(), nullptr, "", setup().lights.empty(), add)) {
        for (const std::size_t i : own) {
            const model::Light& lamp = lamps()[i];
            const std::uint32_t count = editor::lamp_count(lamps(), lamp.id);
            std::string text = std::to_string(lamp.id) + "  " + lamp_group_name(lamp.group);
            if (count > 1) {
                text += "  " + std::to_string(editor::lamp_instance(lamps(), i) + 1) + "/" + std::to_string(count);
            }
            if (wanted("lamp " + text)) {
                row(lamp_pick(i), text, "row.lamp." + std::to_string(i),
                    "Lamps of one number switch together. Double click: use it in patterns", true);
            }
        }
    }
}

// --- What is selected --------------------------------------------------------------------------

void LightTools::inspector() {
    end_field();
    if (vehicle_) {
        vehicle_inspector();
        return;
    }
    prune_selection();
    ImGui::PushID(static_cast<int>(picked_.kind));
    ImGui::PushID(picked_.name.c_str());
    ImGui::PushItemWidth(-ImGui::GetFontSize() * 5);
    bool shown = false;
    const bool several = selection_.size() > 1 && picked_.kind != Kind::Group;
    if (several) {
        selection_fields();
        shown = true;
    }
    switch (several ? Kind::None : picked_.kind) {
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
            if (const auto ids = selected_ids(); !ids.empty()) {
                ImGui::SeparatorText((std::to_string(ids.size()) + " lights in it").c_str());
                shared_fields(ids);
            }
        }
        break;
    case Kind::Lamp:
        if (picked_.at < lamps().size()) {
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

void LightTools::selection_fields() {
    std::vector<std::uint32_t> lamp_ids;
    for (const Pick& pick : selection_) {
        if (pick.kind == Kind::Lamp) {
            lamp_ids.push_back(pick.lamp);
        }
    }
    const std::vector<std::string> ids = selected_ids();
    ImGui::Text("%zu selected", selection_.size());
    help("A change here is made to all of them, as one undo step. \"mixed\": they differ.");
    if (!ids.empty() && selection_buttons("selection")) {
        return;
    }
    if (!lamp_ids.empty()) {
        ImGui::TextDisabled("%zu lamps", lamp_ids.size());
        ImGui::SameLine();
        if (ImGui::SmallButton("Use in patterns")) {
            std::vector<model::Light> these;
            for (const std::uint32_t id : lamp_ids) {
                for (const model::Light& lamp : lamps()) {
                    if (lamp.id == id) {
                        these.push_back(lamp);
                    }
                }
            }
            edit_->take_over(these);
            std::vector<std::string> made = ids;
            for (const model::SetupLight& l : setup().lights) {
                if (std::any_of(l.legacy.begin(), l.legacy.end(), [&](std::uint32_t id) {
                        return std::find(lamp_ids.begin(), lamp_ids.end(), id) != lamp_ids.end();
                    })) {
                    made.push_back(l.id);
                }
            }
            select_ids(made);
            return;
        }
        ui_mark("selection.take_over");
        tip("Lets groups and patterns switch them; they keep looking the same");
        ImGui::SameLine();
        if (ImGui::SmallButton("Delete")) {
            remove_picked();
            return;
        }
        ui_mark("selection.delete_lamps");
        tip("Take them out (X, Delete or Backspace)");
    }
    if (ids.empty()) {
        return;
    }
    ImGui::Separator();
    shared_fields(ids);
    membership_fields(ids);
}

bool LightTools::selection_buttons(const char* mark) {
    bool pressed = false;
    const auto button = [&](const char* label, Action action, const char* about, const char* name) {
        if (std::string_view(name) != "duplicate") {
            same_line_if_fits(button_width(label));
        }
        const bool now = ImGui::Button(label);
        ui_mark(std::string(mark) + "." + name);
        tip(about);
        if (now) {
            if (picked_.kind == Kind::Polygon || picked_.kind == Kind::Quad) {
                select(Kind::Light, picked_.name); // the light, not the shape picked on it
            }
            placing_ = Placing::None;
            points_.clear();
            run(action);
            pressed = true;
        }
    };
    button("Duplicate", Action::Duplicate, "A copy beside it (Ctrl+D). Shift+D: and grab it", "duplicate");
    button("Mirror", Action::Mirror, "A copy on the other side (Ctrl+Shift+D)", "mirror");
    button("Delete", Action::Delete, "Remove (X, Delete or Backspace)", "remove");
    return pressed;
}

void LightTools::shared_fields(const std::vector<std::string>& ids) {
    std::vector<std::size_t> lights, beacons;
    for (const std::string& id : ids) {
        if (const auto i = light_index(id)) {
            lights.push_back(*i);
        } else if (const auto b = beacon_index(id)) {
            beacons.push_back(*b);
        }
    }
    if (lights.empty() && beacons.empty()) {
        return;
    }
    const auto values = [&](auto of_light, auto of_beacon) {
        using T = std::decay_t<decltype(*of_light(setup().lights[0]))>;
        Values<T> v;
        for (const std::size_t i : lights) {
            v.each.push_back(of_light(setup().lights[i]));
        }
        for (const std::size_t b : beacons) {
            v.each.push_back(of_beacon(setup().beacons[b]));
        }
        return v;
    };
    const auto apply = [&](const char* label, const std::function<void(model::SetupLight&)>& light,
                           const std::function<void(model::Beacon&)>& beacon) {
        edit_->change(ids, light, beacon, label, field_gesture());
    };
    // One row of a field: a box that sets it or leaves it to the default, then the value.
    const auto optional_row = [&](const char* label, auto& v, auto initial, auto same, auto write,
                                  auto field) {
        ImGui::PushID(label);
        const std::size_t set = v.set(), of = v.each.size();
        bool all = false;
        // Beacons always have a value: the box is the lights'.
        if (!lights.empty()) {
            if (some_checkbox("##set", set, of, all)) {
                if (all) {
                    write(std::optional(v.first_or(initial)));
                } else {
                    write(decltype(std::optional(initial))());
                }
            }
            tip("Off: the default");
            ImGui::SameLine();
        }
        if (set != 0) {
            auto value = v.first_or(initial);
            if (field(label, value, v.differ(same))) {
                write(std::optional(value));
            }
        } else {
            ImGui::TextDisabled("%s", label);
        }
        ImGui::PopID();
    };

    auto colours = values([](const model::SetupLight& l) { return l.color; },
                          [](const model::Beacon& b) { return std::optional(b.color); });
    optional_row(
        "Colour", colours, model::Color8{40, 90, 255, 255},
        [](const model::Color8& x, const model::Color8& y) { return x == y; },
        [&](std::optional<model::Color8> c) {
            apply(
                "Set colour", [&](model::SetupLight& l) { l.color = c; },
                [&](model::Beacon& b) { b.color = c.value_or(b.color); });
        },
        [](const char* label, model::Color8& c, bool mixed) {
            const bool changed = color_field(label, c);
            if (mixed) {
                ImGui::SameLine();
                ImGui::TextDisabled("mixed");
            }
            return changed;
        });

    auto ranges = values([](const model::SetupLight& l) { return l.range; },
                         [](const model::Beacon& b) { return std::optional(b.range); });
    const auto same_number = [](float x, float y) { return std::abs(x - y) < 1e-4f; };
    optional_row(
        "Range", ranges, 15 * kMetre, same_number,
        [&](std::optional<float> v) {
            apply(
                "Set range", [&](model::SetupLight& l) { l.range = v; },
                [&](model::Beacon& b) { b.range = v.value_or(b.range); });
        },
        [](const char* label, float& v, bool mixed) {
            float metres = v / kMetre;
            const bool changed =
                ImGui::DragFloat(label, &metres, 0.2f, 0.5f, 200, mixed ? "mixed" : "%.1f m");
            v = metres * kMetre;
            return changed;
        });

    auto intensities = values([](const model::SetupLight& l) { return l.intensity; },
                              [](const model::Beacon& b) { return std::optional(b.intensity); });
    optional_row(
        "Intensity", intensities, 1.0f, same_number,
        [&](std::optional<float> v) {
            apply(
                "Set intensity", [&](model::SetupLight& l) { l.intensity = v; },
                [&](model::Beacon& b) { b.intensity = v.value_or(b.intensity); });
        },
        [](const char* label, float& v, bool mixed) {
            return ImGui::DragFloat(label, &v, 0.02f, 0, 16, mixed ? "mixed" : "%.2f");
        });

    auto shapes = values([](const model::SetupLight& l) { return l.shape; },
                         [](const model::Beacon& b) { return std::optional(b.shape); });
    optional_row(
        "Shape", shapes, model::LightShape::Round,
        [](model::LightShape x, model::LightShape y) { return x == y; },
        [&](std::optional<model::LightShape> v) {
            apply(
                "Set shape", [&](model::SetupLight& l) { l.shape = v; },
                [&](model::Beacon& b) { b.shape = v.value_or(b.shape); });
        },
        [](const char* label, model::LightShape& v, bool mixed) {
            bool changed = false;
            if (ImGui::BeginCombo(label, mixed ? "mixed" : kShapes[static_cast<std::size_t>(v)])) {
                for (std::size_t k = 0; k < IM_ARRAYSIZE(kShapes); ++k) {
                    if (ImGui::Selectable(kShapes[k], !mixed && static_cast<std::size_t>(v) == k)) {
                        v = static_cast<model::LightShape>(k);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
            return changed;
        });

    auto cones = values([](const model::SetupLight& l) { return l.cone; },
                        [](const model::Beacon& b) { return std::optional(b.cone); });
    optional_row(
        "Cone", cones, 45.0f, same_number,
        [&](std::optional<float> v) {
            apply(
                "Set cone", [&](model::SetupLight& l) { l.cone = v; },
                [&](model::Beacon& b) { b.cone = v.value_or(b.cone); });
        },
        [](const char* label, float& v, bool mixed) {
            return ImGui::DragFloat(label, &v, 0.5f, 2, 89, mixed ? "mixed" : "%.0f deg");
        });
    tip("Half angle of a spot");

    if (lights.empty()) {
        return;
    }
    // LED or halogen: the lights'.
    const model::SetupLight& first = setup().lights[lights.front()];
    bool mixed = false, halogen = false;
    for (const std::size_t i : lights) {
        mixed = mixed || setup().lights[i].source != first.source;
        halogen = halogen || setup().lights[i].source == model::LightSource::Halogen;
    }
    constexpr const char* kSources[] = {"LED", "Halogen"};
    if (ImGui::BeginCombo("Source", mixed ? "mixed" : kSources[static_cast<std::size_t>(first.source)])) {
        for (std::size_t k = 0; k < 2; ++k) {
            if (ImGui::Selectable(kSources[k], !mixed && static_cast<std::size_t>(first.source) == k)) {
                const auto source = static_cast<model::LightSource>(k);
                edit_->change(ids, [&](model::SetupLight& l) { l.source = source; }, {}, "Set source");
            }
        }
        ImGui::EndCombo();
    }
    ui_mark("light.source");
    if (!halogen) {
        return;
    }
    const auto seconds = [&](const char* label, float model::SetupLight::* member, const char* about) {
        const model::SetupLight& one = setup().lights[lights.front()];
        bool differ = false;
        for (const std::size_t i : lights) {
            differ = differ || !same_number(setup().lights[i].*member, one.*member);
        }
        float v = one.*member;
        if (ImGui::DragFloat(label, &v, 0.005f, 0, 2, differ ? "mixed" : "%.2f s")) {
            apply(label, [&](model::SetupLight& l) { l.*member = v; }, {});
        }
        tip(about);
    };
    seconds("Rise", &model::SetupLight::rise, "How long it takes to light up");
    seconds("Fall", &model::SetupLight::fall, "How long it takes to go out");
}

void LightTools::membership_fields(const std::vector<std::string>& ids) {
    if (!setup().groups.empty()) {
        ImGui::SeparatorText("Groups");
    }
    for (std::size_t g = 0; g < setup().groups.size(); ++g) {
        const model::LightGroupDef& group = setup().groups[g];
        const std::string name = group.name;
        std::size_t in = 0;
        for (const std::string& id : ids) {
            const auto b = beacon_index(id);
            in += contains(group.lights, id) || (b && contains(setup().beacons[*b].groups, name)) ? 1u : 0u;
        }
        bool all = false;
        if (some_checkbox(name.c_str(), in, ids.size(), all)) {
            edit_->set_group_member(g, ids, all);
        }
        ui_mark("member." + name);
    }
    std::size_t lights = 0;
    for (const std::string& id : ids) {
        lights += light_index(id) ? 1u : 0u;
    }
    bool headed = false;
    for (std::size_t p = 0; lights != 0 && p < setup().patterns.size(); ++p) {
        for (std::size_t r = 0; r < setup().patterns[p].rows.size(); ++r) {
            if (!std::exchange(headed, true)) {
                ImGui::SeparatorText("Pattern rows");
            }
            const model::PatternRow& row = setup().patterns[p].rows[r];
            std::size_t in = 0;
            for (const std::string& id : ids) {
                in += contains(row.lights, id) ? 1u : 0u;
            }
            const std::string label = setup().patterns[p].id + " " + std::to_string(r + 1);
            const std::string about = "With " + joined(row.lights);
            const std::string mark = "row_member." + setup().patterns[p].id + "." + std::to_string(r);
            bool all = false;
            if (some_checkbox(label.c_str(), in, lights, all)) {
                edit_->set_row_member(p, r, ids, all);
                return; // the row may be gone
            }
            ui_mark(mark);
            tip(about.c_str());
        }
    }
}

void LightTools::lamp_fields() {
    const std::size_t at = picked_.at;
    const model::Light lamp = lamps()[at];
    const std::uint32_t id = lamp.id, count = editor::lamp_count(lamps(), id);
    ImGui::Text("Lamp %u", id);
    if (count > 1) {
        ImGui::SameLine();
        ImGui::TextDisabled("%u/%u", editor::lamp_instance(lamps(), at) + 1, count);
    }
    help("Lamps of one number switch together.");
    const std::size_t index = at;
    const auto change = [&](const std::function<void(model::Light&)>& edit, const char* label) {
        edit_->change_lamps(std::span(&index, 1), edit, label, field_gesture());
    };
    static constexpr const char* kGroups[] = {"Always",      "Brake",       "Blue light", "Head",
                                              "Special",     "Green",       "Yellow",     "Red",
                                              "Blinker left", "Blinker right"};
    int group = static_cast<int>(lamp.group);
    if (ImGui::BeginCombo("Switch", kGroups[group])) {
        for (int g = 0; g < static_cast<int>(model::kLightGroupCount); ++g) {
            if (ImGui::Selectable(kGroups[g], g == group)) {
                change([&](model::Light& l) { l.group = static_cast<model::LightGroup>(g); }, "Change lamp");
            }
        }
        ImGui::EndCombo();
    }
    ui_mark("lamp.group");
    tip("What turns it on: the vehicle's switches, or the clock");
    if (lamp.group == model::LightGroup::Standard) {
        int schedule = static_cast<int>(lamp.schedule);
        if (ImGui::Combo("When", &schedule, "Always\0Night\0Random night\0")) {
            change([&](model::Light& l) { l.schedule = static_cast<model::LightSchedule>(schedule); }, "Change lamp");
        }
        ui_mark("lamp.schedule");
    }
    Vec3 position = editor::lamp_place(setup(), lamps(), at);
    if (position_field(position)) {
        set_position(position, field_gesture());
    }
    ui_mark("lamp.position");
    tip("Moves the corona, the lit polygons and the glow");
    float hz = lamp.flash.rate_hz;
    if (ImGui::DragFloat("Flash", &hz, 0.05f, 0, 20, "%.2f Hz")) {
        change([&](model::Light& l) { l.flash.rate_hz = hz; }, "Change lamp");
    }
    ui_mark("lamp.flash");
    tip("0: steady");
    if (lamp.corona) {
        float size = lamp.corona->size;
        if (ImGui::DragFloat("Corona", &size, 0.5f, 0, 500, "%.0f")) {
            change([&](model::Light& l) { l.corona->size = size; }, "Change lamp");
        }
        ui_mark("lamp.corona");
    }
    ImGui::TextDisabled("%zu polygons%s", lamp.polygons.size(), lamp.glow ? ", glow" : "");
    if (ImGui::Button("Duplicate")) {
        edit_->duplicate_lamps(std::span(&index, 1));
    }
    ui_mark("lamp.duplicate");
    same_line_if_fits(button_width("Delete"));
    if (ImGui::Button("Delete")) {
        remove_after_ = true;
    }
    ui_mark("lamp.delete");
    if (!taken(id)) {
        same_line_if_fits(button_width("Use in patterns"));
        if (ImGui::Button("Use in patterns")) {
            take_over_lamp(id);
        }
        ui_mark("lamp.take_over");
        tip("Lets groups and patterns switch it; it keeps looking the same");
        return;
    }
    for (const model::SetupLight& l : setup().lights) {
        if (std::find(l.legacy.begin(), l.legacy.end(), id) != l.legacy.end()) {
            same_line_if_fits(button_width("Back"));
            if (ImGui::Button("Back")) {
                select(Kind::Light, l.id);
            }
            tip(("To the light " + l.id).c_str());
            break;
        }
    }
}

// The lit polygons and the radiation quad of a light, under its fields.
void LightTools::surface_fields(std::size_t i) {
    model::SetupLight l = setup().lights[i];
    const auto texture_field = [&](const char* label, std::string& name) {
        return selector(label, name, Choices::Lightmap);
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
    for (const model::Light& lamp : lamps()) {
        if (std::find(l.legacy.begin(), l.legacy.end(), lamp.id) != l.legacy.end()) {
            polygons += static_cast<std::uint32_t>(lamp.polygons.size());
            quad = quad || lamp.glow.has_value();
        }
    }
    bool changed = false;
    constexpr const char* kReplaces = "Own polygons and glow replace the lamp's; remove all to get it back.";

    ImGui::SeparatorText("Lit polygons");
    if (l.polygons.empty() && polygons > 0) {
        ImGui::TextDisabled("%u from lamp", polygons);
        ImGui::SameLine();
        if (ImGui::SmallButton("Edit##polygons")) {
            edit_->own_surfaces(i, lamps());
            return;
        }
        ui_mark("light.own_polygons");
        tip(kReplaces);
    }
    for (std::size_t p = 0; p < l.polygons.size(); ++p) {
        const bool picked = picked_.kind == Kind::Polygon && picked_.at == p;
        const std::string name = "Polygon " + std::to_string(p + 1);
        if (ImGui::Selectable(name.c_str(), picked)) {
            select_one({Kind::Polygon, l.id, 0, p});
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
        if (ImGui::Button("Delete")) {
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
    tip("Click its corners on the model, then Enter or right click");
    ui_mark("light.add_polygon");

    ImGui::SeparatorText("Ground glow");
    if (l.glow) {
        const bool picked = picked_.kind == Kind::Quad;
        if (ImGui::Selectable("Quad", picked)) {
            select_one({Kind::Quad, l.id});
        }
        ui_mark("light.quad");
        ImGui::Indent();
        changed = color_field("Colour", l.glow->color) || changed;
        changed = texture_field("Texture##quad", l.glow->texture) || changed;
        if (ImGui::Button("Delete##quad")) {
            l.glow.reset();
            changed = true;
            select(Kind::Light, l.id);
        }
        ImGui::Unindent();
    } else {
        if (ImGui::Button(quad ? "Edit##quad" : "Add glow")) {
            add_quad(i);
            return;
        }
        ui_mark("light.add_quad");
        tip(quad ? "The lamp has its own glow: edit a copy of it" : "Light on the ground under it");
    }
    if (!l.legacy.empty() && (!l.polygons.empty() || l.glow)) {
        help(kReplaces);
    }
    if (changed) {
        edit_->set_light(i, std::move(l), field_gesture());
    }
}

void LightTools::setup_fields() {
    editor::LightSettings next{setup().sync, setup().blue_switch, setup().hidden};
    bool changed = ImGui::Checkbox("Synced", &next.sync);
    tip("Patterns run from the world clock: all synced vehicles flash together");
    ImGui::SeparatorText("Blue switch");
    changed = group_checkboxes(next.blue_switch) || changed;
    if (setup().groups.empty()) {
        ImGui::TextDisabled("No groups");
    }
    if (changed) {
        edit_->set_settings(std::move(next));
    }
    const std::vector<std::string> problems = editor::light_problems(setup(), lamps());
    if (!problems.empty()) {
        ImGui::SeparatorText("Problems");
        for (const std::string& p : problems) {
            ImGui::Bullet();
            ImGui::TextWrapped("%s", p.c_str());
        }
    }
    property_fields();
}

void LightTools::property_fields() {
    ImGui::SeparatorText("Properties");
    const bool variant = !document_->extends().empty();
    if (variant) {
        ImGui::TextDisabled("Variant of %s", document_->extends().c_str());
        help("What is not its own comes from the base and changes with it. Reset gives a value back.");
    }
    if (!variant) {
        const float space = ImGui::GetContentRegionAvail().x;
        const float button = button_width("Create variant");
        ImGui::SetNextItemWidth(std::max(space * 0.45f, space - button - ImGui::GetFontSize() * 3));
        ImGui::InputTextWithHint("##variant_name", "Variant name", variant_.data(), variant_.size());
        help("A new prototype next to this one that extends it: it holds only what you change in it, so a "
             "later change here reaches it too. Save this prototype first.");
        same_line_if_fits(button);
        if (ImGui::Button("Create variant")) {
            const auto made = create_variant(variant_.data());
            if (made) {
                variant_.fill('\0');
            } else {
                log_.add(made.error().message);
            }
        }
        ui_mark("lights.create_variant");
    }
    const std::vector<std::string>& own_list = document_->own_properties();
    const std::unordered_set<std::string> own(own_list.begin(), own_list.end());
    std::vector<std::uint32_t> path;
    std::function<void(const model::PropertyNode&, const std::string&, bool)> draw;
    draw = [&](const model::PropertyNode& node, const std::string& label, bool top) {
        const std::vector<std::string> keys = codec::native::child_keys(node, top);
        for (std::size_t i = 0; i < node.children.size() && i < keys.size(); ++i) {
            const model::PropertyNode& child = node.children[i];
            const std::string here = label.empty() ? keys[i] : label + "/" + keys[i];
            ImGui::PushID(static_cast<int>(i));
            path.push_back(static_cast<std::uint32_t>(i));
            const bool expanded = ImGui::TreeNodeEx(child.name.empty() ? "(node)" : child.name.c_str(),
                                                     ImGuiTreeNodeFlags_SpanAvailWidth);
            if (top) {
                ui_mark("properties.prototype");
            }
            if (expanded) {
                // ImGui places a widget's visible label after its width. Reserve a column for the
                // key, or stack it above the value in a narrow or deeply nested inspector.
                const float available = ImGui::GetContentRegionAvail().x;
                const float key_width = std::min(available * 0.5f, ImGui::GetFontSize() * 14);
                const bool stacked = available < ImGui::GetFontSize() * 17;
                for (std::size_t p = 0; p < child.properties.size(); ++p) {
                    const model::Property& property = child.properties[p];
                    const std::string full = here + "/" + property.key;
                    const bool mine = !variant || own.count(full) != 0;
                    ImGui::PushID(static_cast<int>(p));
                    model::PropertyValue value = property.value;
                    bool changed = false;
                    const float start = ImGui::GetCursorPosX();
                    ImGui::AlignTextToFramePadding();
                    ImGui::PushTextWrapPos(start + available);
                    ImGui::TextUnformatted(property.key.c_str());
                    ImGui::PopTextWrapPos();
                    if (!stacked && ImGui::CalcTextSize(property.key.c_str()).x <= key_width) {
                        ImGui::SameLine(start + key_width + ImGui::GetStyle().ItemInnerSpacing.x);
                    }
                    constexpr auto field = "##value";
                    ImGui::SetNextItemWidth(-1);
                    if (const auto result = property_control(child, property.key, value)) {
                        changed = *result;
                    } else if (auto* n = std::get_if<std::int32_t>(&value)) {
                        changed = ImGui::DragInt(field, n);
                    } else if (auto* f = std::get_if<float>(&value)) {
                        changed = ImGui::DragFloat(field, f, 0.01f, 0, 0, "%.4g");
                    } else if (auto* t = std::get_if<std::string>(&value)) {
                        const auto& key = property.key;
                        if (key == "ModelName" && child.get_int("isparticle") == 1) {
                            changed = selector(field, *t, Choices::Emitter);
                        } else if (key == "ModelName" || key == "HalfBurnedModelName" || key == "FullBurnedModelName") {
                            changed = selector(field, *t, Choices::Model);
                        } else if (key == "Filename" || key == "FileRef" || key == "Wreck") {
                            changed = selector(field, *t, Choices::Prototype);
                        } else if (key == "Material") {
                            changed = selector(field, *t, Choices::Material);
                        } else if (key.starts_with("TerrainName")) {
                            changed = selector(field, *t, Choices::Terrain);
                        } else if (key == "Effect") {
                            changed = selector(field, *t, Choices::Emitter);
                        } else if (key == "smuttex" || key == "DirtSpotTexture") {
                            changed = selector(field, *t, key == "smuttex" ? Choices::Smut : Choices::Dirt);
                        } else if (key == "name" && (child.name=="animation" || child.name=="defanim")) {
                            changed = selector(field, *t, Choices::Clip);
                        } else if (t->size() < 79) {
                            changed = text_field(field, *t);
                        } else {
                            ImGui::TextWrapped("%s", t->c_str());
                        }
                    }
                    if (changed) {
                        edit_->set_property(path, p, std::move(value), field_gesture());
                    }
                    if (variant) {
                        ImGui::TextDisabled(mine ? "own" : "base");
                        if (mine && document_->base()) {
                            if (const auto original = codec::native::property_at(*document_->base(), full)) {
                                ImGui::SameLine();
                                if (ImGui::SmallButton("Reset")) {
                                    edit_->set_property(path, p, *original);
                                }
                                tip("Back to the base's value");
                            }
                        }
                    }
                    ImGui::PopID();
                }
                draw(child, here, false);
                ImGui::TreePop();
            }
            path.pop_back();
            ImGui::PopID();
        }
    };
    draw(document_->definition().tree.root, "", true);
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
    if (selection_buttons("light")) {
        return;
    }
    bool changed = false;
    if (!l.legacy.empty()) {
        std::string names = "Lamp";
        for (const std::uint32_t id : l.legacy) {
            names += " " + std::to_string(id);
        }
        ImGui::TextDisabled("%s", names.c_str());
        help("It takes these legacy lamps over: they flash as this light says.");
        changed = optional_field("Position", l.position, light_position(l).value_or(Vec3{}),
                                 [](const char*, Vec3& v) { return position_field(v); });
        tip("Moves where the light comes from; the lamp's corona and polygons stay");
        for (std::size_t at = 0; at < lamps().size(); ++at) {
            if (std::find(l.legacy.begin(), l.legacy.end(), lamps()[at].id) != l.legacy.end()) {
                ImGui::PushID(static_cast<int>(at));
                const std::string label = "Move corona " + std::to_string(lamps()[at].id);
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
    changed = optional_field("Flash", l.flash, model::Flash{2, 0, 0, true},
                             [](const char* label, model::Flash& f) {
                                 bool did = ImGui::DragFloat(label, &f.rate_hz, 0.05f, 0, 20, "%.2f Hz");
                                 ImGui::Indent();
                                 did = ImGui::DragFloat("Phase", &f.phase, 0.01f, 0, 1, "%.2f") || did;
                                 did = ImGui::DragFloat("Cut-off", &f.threshold, 0.01f, 0, 1, "%.2f") || did;
                                 did = ImGui::Checkbox("Full on", &f.full) || did;
                                 tip("Full brightness above the cut-off");
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;
    tip("How it flashes in a group with no pattern row for it");
    changed = optional_field("Corona", l.corona, model::Corona{"", 30},
                             [this](const char*, model::Corona& c) {
                                 bool did = ImGui::DragFloat("Size", &c.size, 0.5f, 0, 500, "%.0f");
                                 ImGui::Indent();
                                 did = selector("Texture", c.texture, Choices::Corona) || did;
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;
    if (changed) {
        edit_->set_light(i, std::move(l), field_gesture());
        return;
    }
    const std::vector<std::string> one{l.id};
    shared_fields(one);
    membership_fields(one);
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
    if (selection_buttons("beacon")) {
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
                                 did = selector("Texture", c.texture, Choices::Corona) || did;
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;
    ImGui::SeparatorText("Groups");
    changed = group_checkboxes(b.groups) || changed;
    std::vector<std::uint32_t> flashing;
    for (const model::Light& lamp : lamps()) {
        if ((lamp.group == model::LightGroup::Blue || lamp.group == model::LightGroup::Special) &&
            std::find(flashing.begin(), flashing.end(), lamp.id) == flashing.end()) {
            flashing.push_back(lamp.id);
        }
    }
    if (!flashing.empty() && ImGui::TreeNode("Hides lamps")) {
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
    if (ImGui::Button("Delete")) {
        remove_picked();
        return;
    }
    ui_mark("pattern.remove");
    help("Its rows are in the Sequencer.");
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
    if (ImGui::Button("Delete")) {
        remove_picked();
        return;
    }
    ui_mark("group.remove");
    tip("Delete the group; its lights stay");
    bool changed = ImGui::DragInt("Priority", &g.priority, 0.1f, -100, 100);
    tip("A light in several groups that are on follows the highest one");
    bool blue = contains(setup().blue_switch, g.name);
    const bool blue_changed = ImGui::Checkbox("Blue switch", &blue);
    tip("The blue light switch turns this group on");
    if (blue_changed) {
        editor::LightSettings next{setup().sync, setup().blue_switch, setup().hidden};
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
    const bool steady = ImGui::TreeNode("Steady lights");
    tip("Lights of the group that no pattern row drives");
    if (steady) {
        for (const model::SetupLight& l : setup().lights) {
            bool member = contains(g.lights, l.id);
            if (ImGui::Checkbox(l.id.c_str(), &member)) {
                set_member(g.lights, l.id, member);
                changed = true;
            }
        }
        ImGui::TreePop();
    }
    if (changed) {
        edit_->set_group(i, std::move(g), field_gesture());
        return;
    }
}

// --- The step sequencer ------------------------------------------------------------------------

void LightTools::sequencer(double time) {
    if (vehicle_) {
        ImGui::TextWrapped("Choose Edit lights to work on flash patterns. Prototype and light edits share one history.");
        return;
    }
    end_field();
    if (setup().patterns.empty()) {
        ImGui::TextDisabled("No pattern");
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
    same_line_if_fits(button_width("New"));
    if (ImGui::Button("New")) {
        add_pattern();
        return;
    }
    ui_mark("sequencer.new");
    tip("New pattern");
    same_line_if_fits(7 * em + ImGui::CalcTextSize("Speed").x);
    model::StepPattern p = setup().patterns[i];
    ImGui::SetNextItemWidth(6 * em);
    if (ImGui::DragFloat("Speed", &p.bpm, 2, 1, 6000, "%.0f")) {
        p.bpm = std::clamp(p.bpm, 1.0f, 60000.0f);
        edit_->set_pattern(i, p, field_gesture());
    }
    ui_mark("sequencer.bpm");
    tip("Steps a minute");
    same_line_if_fits(7 * em + ImGui::CalcTextSize("Steps").x);
    int steps = static_cast<int>(p.steps);
    ImGui::SetNextItemWidth(6 * em);
    if (ImGui::InputInt("Steps", &steps, 1, 4)) {
        edit_->set_steps(i, static_cast<std::uint32_t>(std::clamp(steps, 1, 64)));
    }
    ui_mark("sequencer.steps");
    same_line_if_fits(button_width("Add row"));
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
            ImGui::TextDisabled("No lights");
        }
        ImGui::EndPopup();
    }
    for (const bool tail : {false, true}) {
        same_line_if_fits(button_width(tail ? "Tail wig-wag" : "Head wig-wag"));
        if (ImGui::Button(tail ? "Tail wig-wag" : "Head wig-wag")) {
            if (!edit_->add_wigwag(i, lamps(), tail)) {
                log_.add(std::string(tail ? "brake" : "head") +
                         " lamps cannot wig-wag: each side needs lamps with ids of its own");
            }
        }
        ui_mark(tail ? "sequencer.tail" : "sequencer.head");
        tip(tail ? "Brake lamps of the two sides in turn" : "Head lamps of the two sides in turn");
    }

    p = setup().patterns[i];
    const float label = std::min(10 * em, ImGui::GetContentRegionAvail().x * 0.3f);
    const float height = ImGui::GetFrameHeight();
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
        tip(text.c_str());
        if (ImGui::BeginPopup("row")) {
            int wigwag = static_cast<int>(row.wigwag);
            bool changed = ImGui::Combo("Wig-wag", &wigwag, kWigWags, IM_ARRAYSIZE(kWigWags));
            row.wigwag = static_cast<model::WigWag>(wigwag);
            ImGui::SeparatorText("Lights");
            for (const model::SetupLight& l : setup().lights) {
                bool member = contains(row.lights, l.id);
                if (ImGui::Checkbox(l.id.c_str(), &member)) {
                    set_member(row.lights, l.id, member);
                    changed = true;
                }
            }
            if (ImGui::Button("Delete row") || row.lights.empty()) {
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
        char number[12];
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
        draw.AddText(ImVec2(grid.x + 4, grid.y + 3), ImGui::GetColorU32(ImGuiCol_TextDisabled), "No rows");
    }
    ImGui::EndChild();
}

// --- The preview's switches --------------------------------------------------------------------

void LightTools::shelf(float size) {
    if (vehicle_) {
        transform_shelf(part_tool_, size);
    }
}

void LightTools::header() {
    if (vehicle_) {
        space_combo(part_local_);
        if (!door_names().empty()) {
            const bool open = doors_open();
            same_line_if_fits(button_width("Doors"));
            if (toggle_button("Doors", open)) {
                set_doors(!open);
            }
            ui_mark("preview.doors");
            tip("Open or close every door in the preview. For one door, select it and drag Preview open.");
        }
    }
    // They follow the button before them, on as many lines as the viewport needs.
    const auto box = [](const char* label, bool& value, const char* mark, const char* about) {
        same_line_if_fits(button_width(label));
        if (toggle_button(label, value)) {
            value = !value;
        }
        ui_mark(mark);
        tip(about);
    };
    if (vehicle_) {
        const bool previous = show_model_;
        box("Model", show_model_, "preview.model", "Hide the mesh to inspect the overlays in isolation");
        if (previous != show_model_) {
            shown_tree_.reset();
            preview_revision_ = ~std::uint64_t{0};
        }
        box("Collisions", show_collision_, "preview.collisions", "Show the collision shapes through the model");
        box("Fire radii", show_fire_, "preview.fire", "Orange: flame radius. Yellow: heat radius.");
        box("Part names", show_parts_, "preview.parts", "Label attached prototypes at their origins");
    }
    box("Blue", switch_blue_, "preview.blue", "The blue light switch");
    box("Head", head_, "preview.head", "Headlights");
    box("Brake", brake_, "preview.brake", "Brake lights");
    box("Special", special_, "preview.special", "Special lights");
    box("Left", left_, "preview.left", "Left blinker");
    box("Right", right_, "preview.right", "Right blinker");
    box("Beacons", beacons_on_, "preview.beacons", "Rotating beacons");
    box("Handles", handles_, "preview.handles", "Dots to pick and drag");
    help("Drag: box select. Ctrl or Shift: add. Middle or Alt drag: orbit, with Shift pan, with Ctrl "
         "zoom. Two fingers: the same. Wheel or pinch: zoom.");
}

} // namespace oe::editor_app

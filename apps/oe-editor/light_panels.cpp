// The light editor's panels: the lists, the fields of what is selected and the preview's switches.
// The step sequencer is light_sequencer.cpp, edit mode light_shape_mode.cpp.

#include "light_tools.hpp"

#include "light_widgets.hpp"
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
constexpr const char* kStandardGroups[] = {"stage1", "stage2", "stage3", "ta_left", "ta_right", "ta_center", "ta_closed"};

// A value that may be left to the default: a checkbox, and the field when it is set.
template <class T, class Field>
bool optional_field(const char* label, std::optional<T>& value, T initial, Field field) {
    ImGui::PushID(label);
    bool set = value.has_value();
    prop(label);
    bool changed = ImGui::Checkbox("##set", &set);
    tip("Override default");
    if (changed) {
        value = set ? std::optional<T>(initial) : std::nullopt;
    }
    ImGui::SameLine();
    if (value) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        changed = field("##value", *value) || changed;
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("default");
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

std::span<const LampPreset> lamp_presets() {
    static const std::array<LampPreset, 12> presets = [] {
        const auto make = [](model::LightGroup group, model::LightSchedule schedule = model::LightSchedule::Always,
                             float corona_size = 25.0f, float flash_hz = 0.0f) {
            model::Light l;
            l.group = group;
            l.schedule = schedule;
            l.flash.rate_hz = flash_hz;
            l.corona = model::Corona{"__glow", corona_size};
            return l;
        };
        using G = model::LightGroup;
        using S = model::LightSchedule;
        return std::array<LampPreset, 12>{{
            {"Headlight", make(G::Head, S::Always, 25)},
            {"Brake light", make(G::Brake, S::Always, 20)},
            {"Left turn signal", make(G::BlinkerLeft, S::Always, 20, 1.5f)},
            {"Right turn signal", make(G::BlinkerRight, S::Always, 20, 1.5f)},
            {"Blue light", make(G::Blue, S::Always, 25)},
            {"Special light", make(G::Special, S::Always, 25)},
            {"Always on", make(G::Standard, S::Always, 25)},
            {"Night light", make(G::Standard, S::Night, 25)},
            {"Random night", make(G::Standard, S::RandomNight, 25)},
            {"Traffic green", make(G::TrafficGreen, S::Always, 20)},
            {"Traffic yellow", make(G::TrafficYellow, S::Always, 20)},
            {"Traffic red", make(G::TrafficRed, S::Always, 20)},
        }};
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
    ImGui::InputText(prop(label), buffer, fresh.size());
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

void LightTools::pattern_menu() {
    const std::vector<std::string> ids = pattern_lights();
    const std::size_t lamps = selected_lamps().size();
    const std::size_t count = ids.size() + lamps;
    ImGui::TextDisabled(count == 1 ? "%zu light" : "%zu lights", count);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
    const std::string group = new_pattern_group();
    if (ImGui::BeginCombo("Group", group.empty() ? "None" : group.c_str())) {
        const auto choice = [&](const std::string& name) {
            if (ImGui::Selectable(name.c_str(), name == group)) {
                pattern_group_ = name;
            }
        };
        for (const model::LightGroupDef& g : setup().groups) {
            choice(g.name);
        }
        for (const char* name : kStandardGroups) {
            if (!group_index(name)) {
                choice(name);
            }
        }
        ImGui::Separator();
        if (ImGui::Selectable("None", group.empty())) {
            pattern_group_ = "-";
        }
        ImGui::EndCombo();
    }
    ui_mark("pattern.group");
    ImGui::Separator();
    static constexpr const char* kMarks[] = {"pattern.blank", "pattern.flash", "pattern.alternate",
                                             "pattern.double", "pattern.triple", "pattern.chase"};
    static_assert(std::size(kMarks) == editor::kPatternPresetCount);
    for (std::size_t p = 0; p < editor::kPatternPresetCount; ++p) {
        const auto preset = static_cast<editor::PatternPreset>(p);
        if (ImGui::MenuItem(editor::pattern_preset_name(preset))) {
            add_pattern(preset);
        }
        ui_mark(kMarks[p]);
    }
}

void LightTools::group_menu() {
    const std::size_t chosen = selected_ids().size();
    ImGui::TextDisabled("%zu selected", chosen);
    for (const char* name : kStandardGroups) {
        if (!group_index(name) && ImGui::MenuItem(name)) {
            add_group(name);
        }
        ui_mark(std::string("group.") + name);
    }
    if (ImGui::MenuItem("Custom")) {
        add_group("group");
    }
    ui_mark("group.custom");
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
    const std::vector<std::string> ids = selected_ids();
    if (picked_.kind == Kind::Pattern || picked_.kind == Kind::Group) {
        if (picked_.kind == Kind::Pattern && ImGui::MenuItem("Duplicate")) {
            if (const auto i = pattern_index(picked_.name)) {
                if (const auto made = edit_->duplicate_pattern(*i)) {
                    shown_pattern_ = setup().patterns[*made].id;
                    select(Kind::Pattern, shown_pattern_);
                }
            }
        }
        if (ImGui::BeginMenu("New pattern")) {
            pattern_menu();
            ImGui::EndMenu();
        }
        ImGui::Separator();
        item("Delete", Action::Delete, "menu.delete");
        ImGui::EndPopup();
        return;
    }
    item("Edit shapes", Action::EditShapes, "menu.shapes");
    item("Grab", Action::ModalGrab, "menu.grab");
    item("Rotate", Action::ModalRotate, "menu.rotate");
    ImGui::Separator();
    if (ids.empty()) {
        if (picked_.kind == Kind::Lamp && !taken(picked_.lamp) && ImGui::MenuItem("Use in patterns")) {
            take_over_lamp(picked_.lamp);
        }
    } else {
        const bool add_to = ImGui::BeginMenu("Add to group");
        ui_mark("menu.add_to_group");
        if (add_to) {
            for (std::size_t g = 0; g < setup().groups.size(); ++g) {
                const std::string name = setup().groups[g].name;
                if (ImGui::MenuItem(name.c_str())) {
                    edit_->set_group_member(g, ids, true);
                    if (!contains(groups_on_, name)) {
                        groups_on_.push_back(name);
                    }
                }
            }
            if (!setup().groups.empty()) {
                ImGui::Separator();
            }
            if (ImGui::BeginMenu("New")) {
                group_menu();
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
    }
    const bool pattern = ImGui::BeginMenu("New pattern");
    ui_mark("menu.new_pattern");
    if (pattern) {
        pattern_menu();
        ImGui::EndMenu();
    }
    ImGui::Separator();
    item("Duplicate", Action::Duplicate, "menu.duplicate");
    if (!ids.empty()) {
        item("Mirror", Action::Mirror, "menu.mirror");
        item("Copy", Action::Copy, "menu.copy");
    }
    item("Paste", Action::Paste, "menu.paste");
    ImGui::Separator();
    item("Delete", Action::Delete, "menu.delete");
    ImGui::EndPopup();
}

namespace {

// A section of the outliner, its "Add" button on the header line.
bool list_section(const char* title, std::size_t count, const char* add_tip, const char* mark, bool open,
                  bool& add, const char* button = "Add") {
    char text[64];
    std::snprintf(text, sizeof text, "%s %zu###%s", title, count, title);
    add = false;
    return add_tip ? section(text, open, button, add_tip, mark, add) : section(text, open);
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
    tip("Replaces patterns");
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
        if (ImGui::Selectable((text + "###row").c_str(), on, ImGuiSelectableFlags_AllowDoubleClick,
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
    if (list_section("Groups", setup().groups.size(), "Add a group", "lights.add_group", true, add)) {
        for (const model::LightGroupDef& g : setup().groups) {
            ImGui::PushID(g.name.c_str());
            bool on = contains(groups_on_, g.name);
            if (ImGui::Checkbox("##on", &on)) {
                set_member(groups_on_, g.name, on);
            }
            ui_mark("preview." + g.name);
            tip("Preview");
            ImGui::SameLine();
            std::size_t beacons = 0;
            for (const model::Beacon& b : setup().beacons) {
                beacons += contains(b.groups, g.name) ? 1u : 0u;
            }
            std::string text = g.name;
            auto part = [&, first = true](std::size_t n, const char* what) mutable {
                if (n != 0) {
                    text += (std::exchange(first, false) ? "   " : " · ") + std::to_string(n) + " " + what;
                }
            };
            part(g.patterns.size(), g.patterns.size() == 1 ? "pattern" : "patterns");
            part(g.lights.size(), "steady");
            part(beacons, beacons == 1 ? "beacon" : "beacons");
            row({Kind::Group, g.name}, text.size() == g.name.size() ? text + "   empty" : text,
                "row.group." + g.name, "", true);
            ImGui::PopID();
        }
    }
    if (add) {
        ImGui::OpenPopup("new_group");
    }
    if (ImGui::BeginPopup("new_group")) {
        group_menu();
        ImGui::EndPopup();
    }

    const bool searching = !query.empty();
    if (searching) {
        ImGui::SetNextItemOpen(true);
    }
    if (list_section("Lights", setup().lights.size(), "Add a light: then click on the model", "lights.add", true,
                add)) {
        for (const model::SetupLight& l : setup().lights) {
            std::string about;
            for (const std::uint32_t id : l.legacy) {
                about += (about.empty() ? "Lamp " : ", ") + std::to_string(id);
            }
            if (!wanted(l.id + " " + about)) {
                continue;
            }
            ImGui::PushID(l.id.c_str());
            color_swatch(l.color.value_or(kDefaultLightColor));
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
    if (list_section("Beacons", setup().beacons.size(), "Add a beacon: then click on the model",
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
        tip("New light");
        for (const model::Beacon& b : setup().beacons) {
            if (wanted(b.id)) {
                row({Kind::Beacon, b.id}, b.id, "row.beacon." + b.id, "", true);
            }
        }
    }
    if (add) {
        placing_ = Placing::Beacon;
    }

    if (list_section("Patterns", setup().patterns.size(), "Add a flash pattern", "lights.add_pattern", true,
                add)) {
        for (const model::StepPattern& p : setup().patterns) {
            std::vector<std::string> in;
            for (const model::LightGroupDef& g : setup().groups) {
                if (contains(g.patterns, p.id)) {
                    in.push_back(g.name);
                }
            }
            row({Kind::Pattern, p.id}, p.id + "   " + (in.empty() ? "no group" : joined(in)),
                "row.pattern." + p.id, "", true);
        }
    }
    if (add) {
        ImGui::OpenPopup("new_pattern");
    }
    if (ImGui::BeginPopup("new_pattern")) {
        pattern_menu();
        ImGui::EndPopup();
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
    if (list_section("Lamps", own.size(), "Add a lamp: then click on the model", "lights.add_lamp",
                     setup().lights.empty(), add)) {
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
    if (add) {
        ImGui::OpenPopup("new_lamp");
    }
    if (ImGui::BeginPopup("new_lamp")) {
        const auto presets = lamp_presets();
        for (std::size_t i = 0; i < presets.size(); ++i) {
            if (i == 6 || i == 9) {
                ImGui::Separator();
            }
            if (ImGui::MenuItem(presets[i].name)) {
                lamp_preset_ = i;
                placing_ = Placing::Lamp;
            }
        }
        ImGui::EndPopup();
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
    if (editing()) {
        ImGui::PushID("edit_mode");
        shape_fields();
        ImGui::PopID();
        return;
    }
    ImGui::PushID(static_cast<int>(picked_.kind));
    ImGui::PushID(picked_.name.c_str());
    bool shown = false;
    const bool several = selection_.size() > 1 && picked_.kind != Kind::Group && picked_.kind != Kind::Pattern;
    if (several) {
        selection_fields();
        shown = true;
    }
    switch (several ? Kind::None : picked_.kind) {
    case Kind::Light:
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
        const int pressed = button_row(
            {{"Use in patterns", nullptr, "selection.take_over"},
             {"Delete", nullptr, "selection.delete_lamps", true, true}});
        if (pressed == 0) {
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
        if (pressed == 1) {
            remove_picked();
            return;
        }
    }
    if (ids.empty()) {
        return;
    }
    ImGui::Separator();
    shared_fields(ids);
    membership_fields(ids);
}

bool LightTools::selection_buttons(const char* mark) {
    const std::string name(mark);
    const std::string copy = name + ".duplicate", mirror = name + ".mirror", remove = name + ".remove";
    const int pressed =
        button_row({{"Duplicate", nullptr, copy.c_str()},
                    {"Mirror", nullptr, mirror.c_str()},
                    {"Delete", nullptr, remove.c_str(), true, true}});
    if (pressed < 0) {
        return false;
    }
    placing_ = Placing::None;
    points_.clear();
    constexpr Action kActions[] = {Action::Duplicate, Action::Mirror, Action::Delete};
    run(kActions[pressed]);
    return true;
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
        prop(label);
        // Beacons always have a value: the box is the lights'.
        if (!lights.empty()) {
            if (some_checkbox("##set", set, of, all)) {
                if (all) {
                    write(std::optional(v.first_or(initial)));
                } else {
                    write(decltype(std::optional(initial))());
                }
            }
            tip("Override default");
            ImGui::SameLine();
        }
        if (set != 0) {
            auto value = v.first_or(initial);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (field("##value", value, v.differ(same))) {
                write(std::optional(value));
            }
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("default");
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
                "Set colour", [&](model::SetupLight& l) { editor::set_light_color(l, c); },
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
                ImGui::DragFloat(prop(label), &metres, 0.2f, 0.5f, 200, mixed ? "mixed" : "%.1f m");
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
            return ImGui::DragFloat(prop(label), &v, 0.02f, 0, 16, mixed ? "mixed" : "%.2f");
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
            if (ImGui::BeginCombo(prop(label), mixed ? "mixed" : kShapes[static_cast<std::size_t>(v)])) {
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
            return ImGui::DragFloat(prop(label), &v, 0.5f, 2, 89, mixed ? "mixed" : "%.0f deg");
        });
    tip("Half angle");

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
    if (ImGui::BeginCombo(prop("Source"), mixed ? "mixed" : kSources[static_cast<std::size_t>(first.source)])) {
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
        if (ImGui::DragFloat(prop(label), &v, 0.005f, 0, 2, differ ? "mixed" : "%.2f s")) {
            apply(label, [&](model::SetupLight& l) { l.*member = v; }, {});
        }
        tip(about);
    };
    seconds("Rise", &model::SetupLight::rise, "");
    seconds("Fall", &model::SetupLight::fall, "");
}

void LightTools::membership_fields(const std::vector<std::string>& ids) {
    if (!setup().groups.empty()) {
        ImGui::SeparatorText("Steady in group");
    }
    for (std::size_t g = 0; g < setup().groups.size(); ++g) {
        const model::LightGroupDef& group = setup().groups[g];
        const std::string name = group.name;
        std::size_t in = 0;
        bool flashes = false; // a pattern of the group drives one of them
        for (const model::StepPattern& p : setup().patterns) {
            for (const model::PatternRow& row : p.rows) {
                flashes = flashes || (contains(group.patterns, p.id) &&
                                      std::any_of(ids.begin(), ids.end(),
                                                  [&](const std::string& id) { return contains(row.lights, id); }));
            }
        }
        for (const std::string& id : ids) {
            const auto b = beacon_index(id);
            in += contains(group.lights, id) || (b && contains(setup().beacons[*b].groups, name)) ? 1u : 0u;
        }
        bool all = false;
        if (some_checkbox(name.c_str(), in, ids.size(), all)) {
            edit_->set_group_member(g, ids, all);
        }
        ui_mark("member." + name);
        if (flashes) {
            ImGui::SameLine();
            ImGui::TextDisabled(in == 0 ? "by pattern" : "+ pattern");
        }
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
            const std::string label = setup().patterns[p].id + " · row " + std::to_string(r + 1);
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
    if (ImGui::BeginCombo(prop("Switch"), kGroups[group])) {
        for (int g = 0; g < static_cast<int>(model::kLightGroupCount); ++g) {
            if (ImGui::Selectable(kGroups[g], g == group)) {
                change([&](model::Light& l) { l.group = static_cast<model::LightGroup>(g); }, "Change lamp");
            }
        }
        ImGui::EndCombo();
    }
    ui_mark("lamp.group");
    tip("Switched by");
    if (lamp.group == model::LightGroup::Standard) {
        int schedule = static_cast<int>(lamp.schedule);
        if (ImGui::Combo(prop("When"), &schedule, "Always\0Night\0Random night\0")) {
            change([&](model::Light& l) { l.schedule = static_cast<model::LightSchedule>(schedule); }, "Change lamp");
        }
        ui_mark("lamp.schedule");
    }
    Vec3 position = editor::lamp_place(setup(), lamps(), at);
    if (position_field(position)) {
        set_position(position, field_gesture());
    }
    ui_mark("lamp.position");
    float hz = lamp.flash.rate_hz;
    if (ImGui::DragFloat(prop("Flash"), &hz, 0.05f, 0, 20, "%.2f Hz")) {
        change([&](model::Light& l) { l.flash.rate_hz = hz; }, "Change lamp");
    }
    ui_mark("lamp.flash");
    tip("0: steady");
    if (lamp.flash.rate_hz > 0) {
        model::Flash flash = lamp.flash;
        ImGui::Indent();
        bool fchanged = ImGui::DragFloat(prop("Phase"), &flash.phase, 0.01f, 0, 1, "%.2f");
        fchanged = ImGui::DragFloat(prop("Cut-off"), &flash.threshold, 0.01f, 0, 1, "%.2f") || fchanged;
        fchanged = ImGui::Checkbox(prop("Full on"), &flash.full) || fchanged;
        ImGui::Unindent();
        if (fchanged) {
            change([&](model::Light& l) { l.flash = flash; }, "Change lamp");
        }
    }
    std::optional<model::Corona> corona = lamp.corona;
    if (optional_field("Corona", corona, model::Corona{"__glow", 25},
                       [this](const char*, model::Corona& c) {
                           bool did = ImGui::DragFloat("##size", &c.size, 0.5f, 0, 500, "%.0f");
                           ImGui::Indent();
                           did = selector("Texture", c.texture, Choices::Corona) || did;
                           ImGui::Unindent();
                           return did;
                       })) {
        change([&](model::Light& l) { l.corona = corona; }, "Change lamp");
    }
    ui_mark("lamp.corona");
    const int pressed = button_row({{"Duplicate", nullptr, "lamp.duplicate"},
                                    {"Delete", nullptr, "lamp.delete", true, true}});
    if (pressed == 0) {
        run(Action::Duplicate);
        return;
    }
    if (pressed == 1) {
        remove_picked();
        return;
    }
    const Pick owner = picked_;
    if (!taken(id)) {
        if (wide_button("Use in patterns", nullptr, "lamp.take_over")) {
            take_over_lamp(id);
            return;
        }
        shape_rows(owner);
        return;
    }
    for (const model::SetupLight& l : setup().lights) {
        if (std::find(l.legacy.begin(), l.legacy.end(), id) != l.legacy.end()) {
            same_line_if_fits(button_width("Back"));
            if (ImGui::Button("Back")) {
                select(Kind::Light, l.id);
            }
            tip("Open light");
            break;
        }
    }
    shape_rows(owner);
}

void LightTools::setup_fields() {
    editor::LightSettings next{setup().sync, setup().blue_switch, setup().hidden};
    bool changed = ImGui::Checkbox(prop("Synced"), &next.sync);
    tip("World clock");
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
    const bool variant = !document_->extends().empty();
    if (variant) {
        ImGui::TextDisabled("Variant of %s", document_->extends().c_str());
        help("What is not its own comes from the base and changes with it. Reset gives a value back.");
    }
    if (!variant) {
        const bool typed = variant_[0] != '\0';
        ImGui::InputTextWithHint(prop("Variant", button_width("Create") + ImGui::GetStyle().ItemSpacing.x), "New name",
                                 variant_.data(), variant_.size());
        tip("Save first");
        ImGui::SameLine();
        ImGui::BeginDisabled(!typed);
        const bool create = ImGui::Button("Create");
        ui_mark("lights.create_variant");
        ImGui::EndDisabled();
        if (create) {
            const auto made = create_variant(variant_.data());
            if (made) {
                variant_.fill('\0');
            } else {
                log_.add(made.error().message);
            }
        }
    }
    // Every value of the file by its own name; the ones people use have fields above.
    if (!section("All values", false, "properties.all")) {
        return;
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
                        changed = ImGui::DragInt(prop(field), n);
                    } else if (auto* f = std::get_if<float>(&value)) {
                        changed = ImGui::DragFloat(prop(field), f, 0.01f, 0, 0, "%.4g");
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
                                tip("Reset");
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

void LightTools::mesh_light_picker(const std::string& mesh) {
    const auto& s = setup();
    const auto it = std::ranges::find_if(
        s.surfaces, [&](const auto& link) { return link.mesh == mesh && link.model.empty(); });
    const bool linked = it != s.surfaces.end();
    const std::string current = linked ? it->light : "";
    float intensity = linked ? it->intensity : 1;
    ImGui::PushID(mesh.c_str());
    const bool opened = ImGui::BeginCombo("##light", linked ? current.c_str() : "No light");
    ui_mark("mesh.light." + mesh);
    if (opened) {
        if (ImGui::IsWindowAppearing())
            link_filter_.Clear();
        if (s.lights.size() + s.beacons.size() > 10)
            link_filter_.Draw("##filter", -1);
        if (ImGui::Selectable("No light", !linked))
            edit_->set_mesh_light(mesh, "", 0);
        ui_mark("mesh.unlink");
        const auto choice = [&](const std::string& id) {
            if (!link_filter_.PassFilter(id.c_str()))
                return;
            if (ImGui::Selectable(id.c_str(), current == id))
                edit_->set_mesh_light(mesh, id, intensity);
            ui_mark("mesh.choose." + id);
        };
        for (const auto& light : s.lights)
            choice(light.id);
        for (const auto& beacon : s.beacons)
            choice(beacon.id);
        if (s.lights.empty() && s.beacons.empty())
            ImGui::TextDisabled("Add a light in Lights");
        ImGui::EndCombo();
    }
    if (linked) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragFloat("##emission", &intensity, 0.05f, 0, 20, "Glow %.2f",
                             ImGuiSliderFlags_AlwaysClamp)) {
            edit_->set_mesh_light(mesh, current, intensity, field_gesture());
        }
        ui_mark("mesh.glow." + mesh);
        ImGui::SetItemTooltip("Emission strength");
    }
    ImGui::PopID();
}

void LightTools::linked_meshes(const std::string& id) {
    const auto& parts = (assembled_ ? assembled_ : prototype_)->parts;
    if (parts.empty())
        return;
    if (ImGui::BeginCombo(prop("Link object"), "Choose mesh or attachment")) {
        if (ImGui::IsWindowAppearing())
            link_filter_.Clear();
        link_filter_.Draw("##filter", -1);
        ui_mark("light.link.filter");
        std::unordered_set<std::string> seen;
        const auto choice = [&](const std::string& name) {
            if (name.empty() || !seen.insert(name).second || !link_filter_.PassFilter(name.c_str()))
                return;
            const auto& links = setup().surfaces;
            const auto it = std::ranges::find_if(
                links, [&](const auto& link) { return link.model.empty() && link.mesh == name; });
            const bool active = it != links.end() && it->light == id;
            if (ImGui::Selectable(name.c_str(), active)) {
                edit_->set_mesh_light(name, active ? "" : id, it == links.end() ? 1 : it->intensity);
            }
            ui_mark("light.link." + name);
        };
        for (const auto& part : parts) {
            choice(part.attachment);
            if (part.own_mesh_child())
                choice(part.mesh_child.name);
        }
        ImGui::EndCombo();
    }
    ui_mark("light.link");
    for (const auto& link : setup().surfaces) {
        if (link.light != id || link.mesh.empty() || !link.model.empty())
            continue;
        float intensity = link.intensity;
        if (ImGui::DragFloat(prop(link.mesh.c_str()), &intensity, 0.05f, 0, 20, "Glow %.2f",
                             ImGuiSliderFlags_AlwaysClamp)) {
            edit_->set_mesh_light(link.mesh, id, intensity, field_gesture());
            return;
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
    if (selection_buttons("light")) {
        return;
    }
    bool changed = false;
    if (!l.legacy.empty()) {
        ImGui::TextDisabled("Stands for lamps");
        help("It takes these legacy lamps over: they flash as this light says, and move with it.");
    }
    if (const auto at = light_position(l)) {
        Vec3 to = *at;
        if (position_field(to)) { // with its shapes, unless "Origin only"
            set_position(to, field_gesture());
            return;
        }
        ui_mark("light.position");
    }
    if (!l.legacy.empty()) {
        std::size_t shown = 0;
        for (std::size_t at = 0; at < lamps().size(); ++at) {
            if (std::find(l.legacy.begin(), l.legacy.end(), lamps()[at].id) == l.legacy.end()) {
                continue;
            }
            const std::string label = "Lamp " + std::to_string(lamps()[at].id);
            if (shown++ != 0) {
                same_line_if_fits(button_width(label.c_str()));
            }
            ImGui::PushID(static_cast<int>(at));
            const bool open = ImGui::Button(label.c_str());
            ui_mark("light.move_corona." + std::to_string(at));
            ImGui::PopID();
            if (open) {
                select_lamp(at);
                return;
            }
        }
        if (l.position) {
            same_line_if_fits(button_width("Reset origin"));
            if (ImGui::Button("Reset origin")) {
                l.position.reset();
                changed = true;
            }
            ui_mark("light.reset_origin");
        }
    }
    changed = optional_field(
                  "Direction", l.direction, Vec3{1, 0, 0},
                  [](const char* label, Vec3& v) {
                      float a[2] = {std::atan2(v.y, v.x) / kDegrees,
                                    std::atan2(v.z, std::hypot(v.x, v.y)) / kDegrees};
                      if (!ImGui::DragFloat2(prop(label), a, 1, -180, 180, "%.0f deg")) {
                          return false;
                      }
                      const float yaw = a[0] * kDegrees, pitch = std::clamp(a[1], -90.0f, 90.0f) * kDegrees;
                      v = {std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch)};
                      return true;
                  }) ||
              changed;
    changed = optional_field("Flash", l.flash, model::Flash{2, 0, 0, true},
                             [](const char* label, model::Flash& f) {
                                 bool did = ImGui::DragFloat(prop(label), &f.rate_hz, 0.05f, 0, 20, "%.2f Hz");
                                 ImGui::Indent();
                                 did = ImGui::DragFloat(prop("Phase"), &f.phase, 0.01f, 0, 1, "%.2f") || did;
                                 did = ImGui::DragFloat(prop("Cut-off"), &f.threshold, 0.01f, 0, 1, "%.2f") || did;
                                 did = ImGui::Checkbox(prop("Full on"), &f.full) || did;
                                 ImGui::Unindent();
                                 return did;
                             }) ||
              changed;
    tip("Default flash");
    changed = optional_field("Corona", l.corona, model::Corona{"", 30},
                             [this](const char*, model::Corona& c) {
                                 bool did = ImGui::DragFloat("##size", &c.size, 0.5f, 0, 500, "%.0f");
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
    linked_meshes(l.id);
    const std::vector<std::string> one{l.id};
    shared_fields(one);
    membership_fields(one);
    shape_rows(picked_);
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
    if (ImGui::BeginCombo(prop("Preset"), "Apply...")) {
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
    changed = ImGui::DragFloat(prop("Speed"), &b.rpm, 1, -600, 600, "%.0f rpm") || changed;
    ui_mark("beacon.speed");
    ImGui::SetItemTooltip("Turns/minute");
    changed = ImGui::SliderInt(prop("Beams"), &b.beams, 1, model::kMaxBeams) || changed;
    changed = ImGui::DragFloat(prop("Cone"), &b.cone, 0.25f, 2, 89, "%.0f deg") || changed;
    float metres = b.range / kMetre;
    if (ImGui::DragFloat(prop("Range"), &metres, 0.2f, 0.5f, 200, "%.1f m")) {
        b.range = metres * kMetre;
        changed = true;
    }
    changed = ImGui::DragFloat(prop("Intensity"), &b.intensity, 0.02f, 0, 16, "%.2f") || changed;
    int shape = static_cast<int>(b.shape);
    if (ImGui::Combo(prop("Shape"), &shape, kShapes, IM_ARRAYSIZE(kShapes))) {
        b.shape = static_cast<model::LightShape>(shape);
        changed = true;
    }
    changed = ImGui::DragFloat(prop("Start at"), &b.start, 1, -360, 360, "%.0f deg") || changed;
    changed = optional_field("Sweep", b.sweep, std::array<float, 2>{-45, 45},
                             [](const char* label, std::array<float, 2>& v) {
                                 return ImGui::DragFloatRange2(prop(label), &v[0], &v[1], 1, -180, 180, "%.0f deg");
                             }) ||
              changed;
    ui_mark("beacon.sweep");
    changed = optional_field("Freeze", b.angle, 0.0f,
                             [](const char* label, float& v) {
                                 return ImGui::DragFloat(prop(label), &v, 1, -180, 180, "%.0f deg");
                             }) ||
              changed;
    ui_mark("beacon.freeze");
    changed = optional_field("Corona", b.corona, model::Corona{"", 40},
                             [this](const char*, model::Corona& c) {
                                 bool did = ImGui::DragFloat("##size", &c.size, 0.5f, 0, 500, "%.0f");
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
    linked_meshes(b.id);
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
    const int pressed = button_row(
        {{"Duplicate", nullptr, "pattern.duplicate"}, {"Delete", nullptr, "pattern.remove", true, true}});
    if (pressed == 0) {
        if (const auto made = edit_->duplicate_pattern(i)) {
            shown_pattern_ = setup().patterns[*made].id;
            select(Kind::Pattern, shown_pattern_);
        }
        return;
    }
    if (pressed == 1) {
        remove_picked();
        return;
    }
    ImGui::SeparatorText("Played by");
    if (setup().groups.empty()) {
        ImGui::TextDisabled("No groups");
    }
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
    if (button_row({{"Delete", nullptr, "group.remove", true, true}}) == 0) {
        remove_picked();
        return;
    }
    tip("Delete group");
    bool changed = ImGui::DragInt(prop("Priority"), &g.priority, 0.1f, -100, 100);
    tip("Highest wins");
    bool blue = contains(setup().blue_switch, g.name);
    const bool blue_changed = ImGui::Checkbox(prop("Blue switch"), &blue);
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
    tip("Without pattern");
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

// --- The preview's switches --------------------------------------------------------------------

void LightTools::shelf(float size) {
    if (vehicle_) {
        transform_shelf(part_tool_, size);
        return;
    }
    transform_shelf(light_tool_, size);
    const auto tool = [&](const char* id, Icon icon, bool on, bool enabled, const char* hint, const char* mark) {
        ImGui::BeginDisabled(!enabled);
        const bool pressed = icon_button(id, icon, on, size);
        ui_mark(mark);
        tip(hint);
        ImGui::EndDisabled();
        return pressed && !modal_;
    };
    const Pick owner = editing() ? editing_ : shape_owner();
    const bool any = owner.kind != Kind::None;
    if (tool("edit", Icon::ShapeEdit, editing(), any, "Edit shapes", "shelf.edit_shapes")) {
        placing_ = Placing::None;
        run(Action::EditShapes);
    }
    if (tool("polygon", Icon::ShapeAdd, placing_ == Placing::Polygon, any, "Add polygon", "shelf.add_polygon")) {
        start_polygon(owner);
    }
    if (editing()) {
        if (tool("extrude", Icon::Extrude, false, can(Action::Extrude), "Extrude", "shelf.extrude")) {
            run(Action::Extrude);
        }
        if (tool("subdivide", Icon::Subdivide, false, can(Action::Subdivide), "Subdivide", "shelf.subdivide")) {
            run(Action::Subdivide);
        }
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
            tip("All doors");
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
        box("Model", show_model_, "preview.model", "");
        if (previous != show_model_) {
            shown_tree_.reset();
            preview_revision_ = ~std::uint64_t{0};
        }
        box("Collisions", show_collision_, "preview.collisions", "");
        box("Fire radii", show_fire_, "preview.fire", "");
        box("Part names", show_parts_, "preview.parts", "");
    }
    if (!vehicle_) {
        if (editing()) {
            box("Local axes", shape_local_, "tool.Local", ""); // a button: as high as the others
        } else {
            box("Origin only", origin_only_, "lights.origin_only", "Leave polygons");
        }
    }
    box("Blue", switch_blue_, "preview.blue", "Blue lights");
    box("Head", head_, "preview.head", "Headlights");
    box("Brake", brake_, "preview.brake", "Brake lights");
    box("Special", special_, "preview.special", "Special lights");
    box("Left", left_, "preview.left", "Left blinker");
    box("Right", right_, "preview.right", "Right blinker");
    const bool any_traffic = std::any_of(lamps().begin(), lamps().end(), [](const model::Light& l) {
        return l.group == model::LightGroup::TrafficGreen || l.group == model::LightGroup::TrafficYellow ||
               l.group == model::LightGroup::TrafficRed;
    });
    if (any_traffic) {
        box("Green", traffic_green_, "preview.traffic_green", "Traffic green");
        box("Yellow", traffic_yellow_, "preview.traffic_yellow", "Traffic yellow");
        box("Red", traffic_red_, "preview.traffic_red", "Traffic red");
    }
    box("Beacons", beacons_on_, "preview.beacons", "Rotating beacons");
    box("Handles", handles_, "preview.handles", "");
    help("Drag: box select. Ctrl or Shift: add. Tab: edit the polygons. A light moves with its polygons, "
         "unless Origin only is on. Middle or Alt drag: orbit, with Shift pan, with Ctrl "
         "zoom. Two fingers: the same. Wheel or pinch: zoom.");
}

} // namespace oe::editor_app

// EditorApp's panels and popups of an open map: the outliner, the inspector, the environment
// preview and the quick search.

#include "editor_app.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/legacy/units.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace oe::editor_app {
namespace {

using editor::ElementId;

constexpr std::size_t kPaletteRows = 200; // of each kind

std::string without_prefix(const std::string& path) {
    return path.starts_with("mod:") ? path.substr(4) : path.starts_with("base:") ? path.substr(5) : path;
}

// Whether `text` holds every word of `query` (both lower case).
bool matches(const std::string& text, const std::vector<std::string>& words) {
    return std::all_of(words.begin(), words.end(),
                       [&](const std::string& w) { return text.find(w) != std::string::npos; });
}

std::vector<std::string> words_of(const char* query) {
    std::istringstream in(vfs::fold_case(query));
    std::vector<std::string> out;
    for (std::string w; in >> w;) {
        out.push_back(std::move(w));
    }
    return out;
}

bool same_commands(std::vector<std::string> a, std::vector<std::string> b) {
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    return a == b;
}

} // namespace

void EditorApp::select(ElementId id, bool toggle) {
    editor::MapDocument* d = view_ ? view_->document() : nullptr;
    if (!d) {
        return;
    }
    if (tools_) { // from a list: the one element, not its group
        tools_->select(id, toggle, true);
    } else if (toggle) {
        d->selection().toggle(id);
    } else {
        d->selection().set(id);
    }
}

// Everything placed, in groups; only the rows in view are made.
void EditorApp::map_outliner(editor::MapDocument& document) {
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##search", "Search", outliner_query_.data(), outliner_query_.size())) {
        outliner_dirty_ = true;
    }
    ui_mark("outliner.search");
    tip("By name, prototype or id");
    if (outliner_revision_ != document.list_revision()) {
        outliner_revision_ = document.list_revision();
        outliner_dirty_ = true;
    }
    // A selection made elsewhere is opened and scrolled to.
    const ElementId primary = document.selection().primary();
    const bool follow = primary != outliner_shows_;
    outliner_shows_ = primary;
    const editor::MapElement* selected = follow ? document.find(primary) : nullptr;
    if (selected && outliner_query_[0]) {
        // A search that would hide it is dropped.
        const std::uint32_t slot = *document.slot(primary);
        if (std::find(outliner_found_.begin(), outliner_found_.end(), slot) == outliner_found_.end()) {
            outliner_query_[0] = 0;
            outliner_dirty_ = true;
        }
    }
    const bool searching = outliner_query_[0] != 0;
    if (selected && !outliner_open_[static_cast<std::size_t>(selected->layer)]) {
        outliner_open_[static_cast<std::size_t>(selected->layer)] = true;
        outliner_dirty_ = true;
    }

    if (std::exchange(outliner_dirty_, false)) {
        document.search(outliner_query_.data(), outliner_found_);
        std::array<std::size_t, editor::kMapLayers> found{};
        for (const std::uint32_t i : outliner_found_) {
            ++found[static_cast<std::size_t>(document.elements()[i].layer)];
        }
        outliner_rows_.clear();
        std::size_t at = 0; // outliner_found_ is in the order of the layers
        for (std::size_t l = 0; l < editor::kMapLayers; ++l) {
            if (found[l] == 0) {
                continue;
            }
            const auto layer = static_cast<editor::MapLayer>(l);
            outliner_rows_.push_back({layer, -1});
            if (searching || outliner_open_[l]) {
                for (std::size_t i = 0; i < found[l]; ++i) {
                    outliner_rows_.push_back({layer, static_cast<std::int32_t>(outliner_found_[at + i])});
                }
            }
            at += found[l];
        }
    }

    ImGui::TextDisabled("%zu of %zu", outliner_found_.size(), document.live_count());
    ImGui::BeginChild("rows");
    int target = -1;
    if (selected) {
        const auto slot = static_cast<std::int32_t>(*document.slot(primary));
        for (std::size_t i = 0; i < outliner_rows_.size(); ++i) {
            if (outliner_rows_[i].element == slot) {
                target = static_cast<int>(i);
            }
        }
    }
    const float height = ImGui::GetFrameHeight();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(outliner_rows_.size()), height + ImGui::GetStyle().ItemSpacing.y);
    if (target >= 0) {
        clipper.IncludeItemByIndex(target);
    }
    bool rows_change = false;
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const OutlinerRow r = outliner_rows_[static_cast<std::size_t>(row)];
            const auto l = static_cast<std::size_t>(r.layer);
            ImGui::PushID(row);
            if (r.element < 0) {
                const bool open = searching || outliner_open_[l];
                if (ImGui::ArrowButton("open", open ? ImGuiDir_Down : ImGuiDir_Right) && !searching) {
                    outliner_open_[l] = !outliner_open_[l];
                    rows_change = true;
                }
                ui_mark(std::string("outliner.layer.") + editor::layer_name(r.layer));
                ImGui::SameLine();
                bool shown = view_->shown(r.layer);
                if (ImGui::Checkbox("##shown", &shown)) {
                    view_->set_shown(r.layer, shown);
                }
                ui_mark(std::string("outliner.shown.") + editor::layer_name(r.layer));
                ImGui::SetItemTooltip(
                    r.layer == editor::MapLayer::Liquids ? "Outlines and picking; water is always drawn"
                    : r.layer == editor::MapLayer::Decals || r.layer == editor::MapLayer::DetailPolygons
                        ? "Decals and detail polygons are shown together"
                        : "Show in the viewport");
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s (%zu)", editor::layer_name(r.layer), document.count(r.layer));
            } else {
                const editor::MapElement& e = document.elements()[static_cast<std::size_t>(r.element)];
                const bool object = editor::is_object_layer(e.layer);
                ImGui::Indent();
                if (object) { // its own visibility and lock
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1, 1));
                    bool shown = !e.hidden, locked = e.locked;
                    ImGui::BeginDisabled(!tools_);
                    if (ImGui::Checkbox("##visible", &shown)) {
                        tools_->edit().set_flag(e.id, !shown, locked);
                    }
                    ImGui::SetItemTooltip("Visible");
                    ImGui::SameLine(0, 2);
                    if (ImGui::Checkbox("##locked", &locked)) {
                        tools_->edit().set_flag(e.id, !shown, locked);
                    }
                    ImGui::SetItemTooltip("Locked");
                    if (e.id == primary) {
                        ui_mark("outliner.locked");
                    }
                    ImGui::EndDisabled();
                    ImGui::PopStyleVar();
                    ImGui::SameLine();
                }
                if (e.hidden) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                }
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const float right = at.x + ImGui::GetContentRegionAvail().x;
                if (ImGui::Selectable("##row", document.selection().contains(e.id),
                                      ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, height))) {
                    select(e.id, ImGui::GetIO().KeyCtrl);
                    outliner_shows_ = document.selection().primary(); // already in view
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                        gliding([&] { view_->frame_element(e.id); });
                    }
                }
                ui_mark("outliner.row." + std::to_string(row));
                if (e.id == document.selection().primary()) {
                    ui_mark("outliner.selected");
                }
                ImGui::SetItemTooltip("%s\n%s\n#%u", e.label.c_str(), e.source.c_str(), e.legacy_id);
                ellipsis_text(at.x, at.y + (height - ImGui::GetTextLineHeight()) / 2, right, e.label.c_str());
                if (e.hidden) {
                    ImGui::PopStyleColor();
                }
                ImGui::Unindent();
            }
            if (row == target) {
                ImGui::SetScrollHereY();
            }
            ImGui::PopID();
        }
    }
    outliner_dirty_ = outliner_dirty_ || rows_change;
    ImGui::EndChild();
    view_->sync();
}

// The fields of one object, or of several at once.
void EditorApp::map_inspector(editor::MapDocument& document) {
    const ElementId primary = document.selection().primary();
    // A text being typed is finished even when the click that ends it selects something else.
    if (text_field_ != 0 && text_target_ != primary) {
        apply_text();
    }
    const editor::MapElement* element = document.find(primary);
    if (!element) {
        ImGui::TextDisabled("No selection");
        return;
    }
    const bool several = document.selection().size() > 1;
    if (several) {
        ImGui::TextDisabled("%zu selected", document.selection().size());
        help("The name and record below are the last one's.");
    }
    ImGui::TextWrapped("%s", element->label.c_str());
    if (ImGui::Button("Frame")) {
        gliding([&] { view_->frame_elements(document.selection().ids()); });
    }
    if (editor::is_object_layer(element->layer) && tools_) {
        object_fields(document, primary, several);
        view_->sync();
        element = document.find(primary);
        if (!element) {
            return;
        }
    }
    if (ImGui::CollapsingHeader(
            "Record", editor::is_object_layer(element->layer) ? 0 : ImGuiTreeNodeFlags_DefaultOpen) &&
        ImGui::BeginTable("properties", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch);
        for (const editor::MapProperty& p : document.properties(primary)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", p.name.c_str());
            ImGui::TableNextColumn();
            ImGui::TextWrapped("%s", p.value.c_str());
        }
        ImGui::EndTable();
    }
}

void EditorApp::apply_text() {
    const int field = std::exchange(text_field_, 0);
    editor::MapDocument* d = view_ ? view_->document() : nullptr;
    const model::MapObject* object = d ? d->map_object(text_target_) : nullptr;
    if (!tools_ || !object) {
        return;
    }
    const std::string value = text_edit_.data();
    std::vector<ElementId> ids{text_target_};
    const auto set = [&](std::string model::MapObject::* member, const char* label) {
        if (object->*member != value) {
            tools_->edit().set_objects(ids, [&](model::MapObject& o) { o.*member = value; }, label);
        }
    };
    if (field == 1) {
        set(&model::MapObject::name, "Rename");
    } else if (field == 2) {
        set(&model::MapObject::category, "Set category");
    } else if (field == 3) {
        set(&model::MapObject::animation, "Set animation");
    } else if (field == 4) {
        set(&model::MapObject::path, "Set path");
    }
}

void EditorApp::object_fields(editor::MapDocument& document, ElementId primary, bool several) {
    editor::MapEdit& edit = tools_->edit();
    const editor::MapElement& element = *document.find(primary);
    const auto placement = document.placement(primary);
    if (element.locked) {
        ImGui::TextDisabled("Locked");
        help("L unlocks it.");
    }
    if (element.group != 0) {
        ImGui::TextDisabled("Grouped");
    }

    // --- Where it is ---------------------------------------------------------------------------
    ImGui::SeparatorText("Transform");
    ImGui::BeginDisabled(element.locked);
    const auto began = [&] {
        if (ImGui::IsItemActivated()) {
            field_gesture_ = edit.new_gesture();
        }
    };
    const auto ended = [&] {
        if (ImGui::IsItemDeactivated()) {
            edit.history().seal();
        }
    };
    if (!several && placement) {
        editor::Placement p = *placement;
        float position[3] = {p.position.x, p.position.y, p.position.z};
        bool changed = ImGui::DragFloat3("Position", position, 1, 0, 0, "%.1f");
        ui_mark("inspector.position");
        tip("In game units: 50 are a metre. Double-click to type.");
        began();
        if (changed) {
            const Vec3 delta{position[0] - p.position.x, position[1] - p.position.y,
                             position[2] - p.position.z};
            p.position = {position[0], position[1], position[2]};
            p.bounds = {{p.bounds.min.x + delta.x, p.bounds.min.y + delta.y, p.bounds.min.z + delta.z},
                        {p.bounds.max.x + delta.x, p.bounds.max.y + delta.y, p.bounds.max.z + delta.z}};
            edit.set_placement(primary, p, field_gesture_);
        }
        ended();

        // The angles are kept while one is dragged: recomputed ones can jump to another reading.
        if (!euler_active_) {
            const Vec3 degrees = editor::euler_degrees(p.rotation);
            euler_edit_ = {degrees.x, degrees.y, degrees.z};
        }
        changed = ImGui::DragFloat3("Rotation", euler_edit_.data(), 0.5f, 0, 0, "%.1f");
        ui_mark("inspector.rotation");
        ImGui::SetItemTooltip("Degrees about X, Y and Z (the heading)");
        euler_active_ = ImGui::IsItemActive();
        began();
        float scale[3] = {p.scale.x, p.scale.y, p.scale.z};
        const auto rebound = [&] {
            const auto local = view_->local_box(primary);
            if (local) {
                p.bounds = editor::moved_box(*local, editor::object_matrix(p));
            }
        };
        if (changed) {
            p.rotation = editor::from_euler_degrees({euler_edit_[0], euler_edit_[1], euler_edit_[2]});
            rebound();
            edit.set_placement(primary, p, field_gesture_);
        }
        ended();
        changed = ImGui::DragFloat3("Scale", scale, 0.01f, 0.01f, 100, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        ui_mark("inspector.scale");
        tip("Kept with the map once it can be saved; the original game has no scale");
        began();
        if (changed) {
            p.scale = {scale[0], scale[1], scale[2]};
            rebound();
            edit.set_placement(primary, p, field_gesture_);
        }
        ended();
    } else if (const auto pivot = edit.pivot()) {
        float position[3] = {pivot->x, pivot->y, pivot->z};
        bool changed = ImGui::DragFloat3("Position", position, 1, 0, 0, "%.1f");
        began();
        if (changed) {
            editor::Motion m;
            m.move = {position[0] - pivot->x, position[1] - pivot->y, position[2] - pivot->z};
            edit.transform(m, "Move " + std::to_string(document.selection().size()) + " objects",
                           field_gesture_);
        }
        ended();
        // Turning and scaling a group have no value of their own: the fields start anew each time.
        float turn = turn_edit_;
        changed = ImGui::DragFloat("Turn by", &turn, 0.5f, 0, 0, "%.1f deg");
        began();
        if (changed) {
            editor::Motion m;
            m.angle = (turn - turn_edit_) * 3.14159265f / 180;
            turn_edit_ = turn;
            edit.transform(m, "Rotate objects", field_gesture_);
        }
        if (!ImGui::IsItemActive()) {
            turn_edit_ = 0;
        }
        ended();
    }
    ImGui::EndDisabled();

    // --- What it is here -----------------------------------------------------------------------
    const model::MapObject* object = document.map_object(primary);
    if (!object) {
        return;
    }
    ImGui::SeparatorText("This object");
    ImGui::TextWrapped("Prototype %s", object->prototype.c_str());
    if (ImGui::SmallButton("Edit")) {
        show_model(object->prototype);
    }
    ui_mark("inspector.edit");
    tip("Open the prototype on its own, to edit its lights");
    ImGui::SameLine();
    if (ImGui::SmallButton("Show")) {
        assets().select(without_prefix(object->prototype));
        show_assets();
    }
    tip("Show the prototype in the asset browser");
    ImGui::SameLine();
    if (ImGui::SmallButton("Place more")) {
        tools_->place(object->prototype);
    }
    ui_mark("inspector.place");

    ImGui::BeginDisabled(element.locked);
    const auto text = [&](int field, const char* label, const std::string& now) {
        std::array<char, 128> local{};
        std::snprintf(local.data(), local.size(), "%s", now.c_str());
        const bool mine = text_field_ == field && text_target_ == primary;
        ImGui::InputText(label, mine ? text_edit_.data() : local.data(), local.size());
        ui_mark(std::string("inspector.") + label);
        if (ImGui::IsItemActivated()) {
            text_field_ = field;
            text_target_ = primary;
            text_edit_ = local;
        }
        if (ImGui::IsItemDeactivatedAfterEdit() && text_field_ == field) {
            apply_text();
        } else if (ImGui::IsItemDeactivated() && text_field_ == field) {
            text_field_ = 0;
        }
    };
    text(1, "Name", object->name);
    object = document.map_object(primary);
    text(2, "Category", object->category);
    object = document.map_object(primary);
    text(3, "Animation", object->animation);
    object = document.map_object(primary);
    text(4, "Path", object->path);
    object = document.map_object(primary);

    // Commands: the prototype's unless the map says otherwise. Added and removed for all selected.
    const std::string key = vfs::fold_case(object->prototype);
    auto defaults = prototype_commands_.find(key);
    if (defaults == prototype_commands_.end()) {
        defaults = prototype_commands_.emplace(key, view_->prototype_commands(object->prototype)).first;
    }
    const bool own = !same_commands(object->commands, defaults->second);
    ImGui::SeparatorText(own ? "Commands*" : "Commands");
    tip(own ? "Changed on this map" : "As the prototype has them");
    std::string remove;
    for (std::size_t i = 0; i < object->commands.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton("x")) {
            remove = object->commands[i];
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(object->commands[i].c_str());
        ImGui::PopID();
    }
    if (!remove.empty()) {
        edit.set_objects(
            edit.movable(), [&](model::MapObject& o) { std::erase(o.commands, remove); },
            "Remove command " + remove);
    }
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##command", "Add command", command_edit_.data(), command_edit_.size(),
                                 ImGuiInputTextFlags_EnterReturnsTrue) &&
        command_edit_[0]) {
        const std::string add = command_edit_.data();
        edit.set_objects(
            edit.movable(),
            [&](model::MapObject& o) {
                if (std::find(o.commands.begin(), o.commands.end(), add) == o.commands.end()) {
                    o.commands.push_back(add);
                }
            },
            "Add command " + add);
        command_edit_ = {};
    }
    ui_mark("inspector.command");
    object = document.map_object(primary);
    const bool reset = own && ImGui::Button("Reset");
    if (own) {
        tip("Back to the prototype's commands");
    }
    if (reset) {
        const std::vector<std::string> commands = defaults->second;
        edit.set_objects(
            edit.movable(), [&](model::MapObject& o) { o.commands = commands; }, "Reset commands");
    }
    ImGui::EndDisabled();

    if (const auto traits = codec::legacy::person_traits(*document.map_object(primary))) {
        ImGui::SeparatorText("Person");
        ImGui::Text("Health %.0f, life %.0f", traits->health, traits->life);
    }
}

// Day, night and weather in the viewport: a preview, nothing of it is part of the map.
void EditorApp::environment_popup() {
    if (!ImGui::BeginPopup("environment")) {
        return;
    }
    Environment& e = environment_;
    const viewer::Scene& scene = view_->scene();
    ImGui::PushItemWidth(ImGui::GetFontSize() * 14);
    ImGui::BeginDisabled(!scene.time_gradient);
    float hours = static_cast<float>(e.time_of_day.value_or(scene.day_seconds) / 3600);
    char label[32];
    const int minutes = static_cast<int>(hours * 60 + 0.5f);
    std::snprintf(label, sizeof label, "%02d:%02d", minutes / 60 % 24, minutes % 60);
    if (ImGui::SliderFloat("Time", &hours, 0, 24, label)) {
        e.time_of_day = hours * 3600.0;
    }
    ui_mark("environment.time");
    const auto preset = [&](const char* name, std::optional<double> time) {
        if (ImGui::Button(name)) {
            e.time_of_day = time;
        }
        ui_mark(std::string("environment.") + name);
        ImGui::SameLine();
    };
    preset("Map's", std::nullopt);
    preset("Noon", 12 * 3600.0);
    preset("Evening", 19.5 * 3600);
    preset("Night", 23 * 3600.0);
    ImGui::NewLine();
    ImGui::EndDisabled();
    if (!scene.time_gradient) {
        ImGui::TextDisabled("No time gradient");
        help("The map has none: only the sun below changes.");
    }
    ImGui::SliderFloat("Sun from", &e.sun_azimuth, 0, 360, "%.0f deg");
    ImGui::SliderFloat("Sun height", &e.sun_elevation, 0, 90, "%.0f deg");
    ImGui::SliderFloat("Rain", &e.rain, 0, 1);
    ui_mark("environment.rain");
    tip("Wet ground and mist; falling drops are not drawn yet");
    ImGui::SliderFloat("Fog", &e.fog, 0, 2);
    if (!view_->document()) { // a model: its lights are the light editor's
        if (ImGui::Button("Reset")) {
            e = {};
        }
        ImGui::PopItemWidth();
        ImGui::EndPopup();
        return;
    }
    ImGui::Checkbox("Map lights", &e.lights);
    ImGui::BeginDisabled(!e.lights);
    ImGui::Checkbox("Headlights", &e.headlights);
    ui_mark("environment.headlights");
    ImGui::SameLine();
    ImGui::Checkbox("Blue lights", &e.blue_lights);
    ImGui::EndDisabled();
    if (ImGui::Button("Reset")) {
        e = {};
    }
    ImGui::PopItemWidth();
    ImGui::EndPopup();
}

// Actions, maps, prototypes to place and objects to go to, by typing a few words.
void EditorApp::palette_popup() {
    constexpr const char* kTitle = "Search and run";
    if (!palette_open_) {
        return;
    }
    const bool appearing = !ImGui::IsPopupOpen(kTitle);
    if (appearing) {
        ImGui::OpenPopup(kTitle);
    }
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(36 * em, 28 * em));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize)) {
        return;
    }
    if (appearing || !ImGui::IsAnyItemActive()) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(-1);
    const bool enter = ImGui::InputTextWithHint("##query", "Search", palette_query_.data(),
                                                palette_query_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
    ui_mark("palette.query");
    if (ImGui::IsItemEdited()) {
        palette_row_ = 0;
    }

    struct Entry {
        std::string text;
        std::function<void()> run;
    };
    std::vector<Entry> entries;
    const std::vector<std::string> words = words_of(palette_query_.data());
    const auto add = [&](std::string text, std::function<void()> run) {
        if (matches(vfs::fold_case(text), words)) {
            entries.push_back({std::move(text), std::move(run)});
        }
    };
    const bool map = view_ && view_->document();
    Action last = Action::Palette;
    for (const KeyBinding& b : kModernKeys) {
        if (b.action != last && b.action != Action::Palette && b.action != Action::Mirror &&
            b.action != Action::Deselect) { // those two are the light editor's
            const std::string key = key_text(b.chord);
            add(key.empty() ? std::string(b.label) : std::string(b.label) + "  (" + key + ")",
                [this, action = b.action] { run(action); });
        }
        last = b.action;
    }
    if (map) {
        add("Time of day: map's", [this] { environment_.time_of_day.reset(); });
        add("Time of day: noon", [this] { environment_.time_of_day = 12 * 3600.0; });
        add("Time of day: night", [this] { environment_.time_of_day = 23 * 3600.0; });
        add("Weather: rain", [this] { environment_.rain = environment_.rain > 0 ? 0.0f : 0.7f; });
    }
    for (const std::string& path : map_paths()) {
        add("Open map " + path, [this, path] { open_map(path); });
    }
    if (!words.empty() && tools_ && assets_listed()) {
        std::size_t n = 0;
        for (const editor::Asset& a : workspace_->index->assets()) {
            if (a.kind != model::AssetKind::Prototype) {
                continue;
            }
            const std::string text = "Place " + a.path;
            if (matches(vfs::fold_case(text), words)) {
                entries.push_back({text, [this, path = editor::asset_vfs_path(a)] { tools_->place(path); }});
                if (++n == kPaletteRows) {
                    break;
                }
            }
        }
        editor::MapDocument& d = *view_->document();
        std::vector<std::uint32_t> found;
        d.search(palette_query_.data(), found);
        for (std::size_t i = 0; i < std::min(found.size(), kPaletteRows); ++i) {
            const editor::MapElement& e = d.elements()[found[i]];
            entries.push_back(
                {"Go to " + std::string(editor::layer_name(e.layer)) + " " + e.label, [this, id = e.id] {
                     select(id, false);
                     view_->sync();
                     gliding([&] { view_->frame_element(id); });
                 }});
        }
    }

    const int count = static_cast<int>(entries.size());
    bool moved = false;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        ++palette_row_;
        moved = true;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) {
        --palette_row_;
        moved = true;
    }
    palette_row_ = count ? std::clamp(palette_row_, 0, count - 1) : 0;

    std::function<void()> chosen;
    if (ImGui::BeginChild("entries")) {
        ImGuiListClipper clipper;
        clipper.Begin(count);
        if (count) {
            clipper.IncludeItemByIndex(palette_row_);
        }
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                ImGui::PushID(i);
                if (ImGui::Selectable(entries[static_cast<std::size_t>(i)].text.c_str(), i == palette_row_)) {
                    chosen = entries[static_cast<std::size_t>(i)].run;
                }
                if (moved && i == palette_row_) {
                    ImGui::SetScrollHereY();
                }
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
    if (enter && count) {
        chosen = entries[static_cast<std::size_t>(palette_row_)].run;
    }
    if (chosen || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        palette_open_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (chosen) {
        chosen();
        if (view_) {
            view_->sync();
        }
    }
}

} // namespace oe::editor_app

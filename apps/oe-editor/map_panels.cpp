// EditorApp's panels and popups of an open map: the outliner, the inspector, the environment
// preview and the quick search.

#include "editor_app.hpp"
#include "picture_picker.hpp"

#include "oe/codec/native/material.hpp"
#include "oe/editor/material_document.hpp"

#include "area_tool.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/codec/legacy/units.hpp"
#include "oe/editor/entity_edit.hpp"
#include "oe/render/camera.hpp"
#include "oe/vfs/path.hpp"

#include "imgui.h"
#include "imgui_internal.h" // the active item of a text field

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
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

    const auto* markers = marker_draft();
    const auto query = vfs::fold_case(outliner_query_.data());
    const auto total = markers ? markers->list.size() : 0;
    const auto matches = !markers || query.empty() ? total : static_cast<std::size_t>(
        std::count_if(markers->list.begin(), markers->list.end(), [&](const auto& m) {
            return vfs::fold_case(m.name).find(query) != std::string::npos;
        }));
    ImGui::TextDisabled("%zu of %zu", outliner_found_.size() + matches, document.live_count() + total);
    ImGui::BeginChild("rows");
    if (matches || (markers && !markers->error.empty())) marker_outliner();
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
                bool shown = view_->shown(r.layer);
                if (map_layer_header(editor::layer_name(r.layer), document.count(r.layer), open, shown,
                                     "Show in the viewport")
                    && !searching) {
                    outliner_open_[l] = !open;
                    rows_change = true;
                }
                if (shown != view_->shown(r.layer)) view_->set_shown(r.layer, shown);
                if (!editor::is_object_layer(r.layer) && r.layer != editor::MapLayer::Regions) {
                    ImGui::SameLine();
                    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() +
                                                      ImGui::GetContentRegionAvail().x - button_width("Select")));
                    if (ImGui::Button("Select")) { // the whole section, to move, delete or change at once
                        std::vector<ElementId> all;
                        for (const editor::MapElement& e : document.elements()) {
                            if (e.layer == r.layer && !e.removed) {
                                all.push_back(e.id);
                            }
                        }
                        document.selection().assign(std::move(all));
                    }
                    ui_mark(std::string("outliner.select.") + editor::layer_name(r.layer));
                    tip("Select all");
                }
            } else {
                const editor::MapElement& e = document.elements()[static_cast<std::size_t>(r.element)];
                const bool object = editor::is_object_layer(e.layer);
                ImGui::Indent();
                if (object) {
                    bool shown = !e.hidden, locked = e.locked;
                    ImGui::BeginDisabled(!tools_);
                    if (object_flags(shown, locked, e.id == primary)) tools_->edit().set_flag(e.id, !shown, locked);
                    ImGui::EndDisabled();
                }
                if (map_row(e.label.c_str(), document.selection().contains(e.id), e.hidden)) {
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
    if (tools_ && tools_->terrain_panel(workspace_->index.get())) return;
    if (tools_ && tools_->roads().active()) {
        tools_->roads().panel(workspace_ ? workspace_->index.get() : nullptr);
        return;
    }
    const editor::MapElement* element = document.find(primary);
    if (!element) {
        ImGui::TextDisabled("No selection");
        return;
    }
    const bool several = document.selection().size() > 1;
    if (several) {
        ImGui::TextDisabled("%zu selected", document.selection().size());
        help("A change goes to all of them. \"mixed\": they differ.");
    }
    const auto frame = [&] { gliding([&] { view_->frame_elements(document.selection().ids()); }); };
    if (!editor::is_object_layer(element->layer) || !document.map_object(primary)) {
        ImGui::TextWrapped("%s", element->label.c_str());
        if (wide_button("Frame", nullptr, "inspector.frame")) {
            frame();
        }
    } else {
        // What it is, on two short lines: the whole path is in the tooltip.
        const std::string prototype = document.map_object(primary)->prototype;
        const std::size_t cut = prototype.find_last_of("/\\:");
        ImGui::TextWrapped("%s", element->label.c_str());
        ImGui::TextDisabled("%s", prototype.c_str() + (cut == std::string::npos ? 0 : cut + 1));
        tip(prototype.c_str());
        switch (button_row({{"Frame", nullptr, "inspector.frame"},
                            {"Edit", "Edit prototype", "inspector.edit"},
                            {"Find", "Find prototype", "inspector.show"},
                            {"Place more", nullptr, "inspector.place", tools_ != nullptr}})) {
        case 0:
            frame();
            break;
        case 1:
            show_model(prototype);
            return;
        case 2:
            assets().select(without_prefix(prototype));
            show_assets();
            break;
        case 3:
            tools_->place(prototype);
            break;
        default:
            break;
        }
    }
    if (editor::is_object_layer(element->layer) && tools_) {
        object_fields(document, primary, several);
        view_->sync();
        element = document.find(primary);
        if (!element) {
            return;
        }
    } else if (tools_ && (element->layer == editor::MapLayer::EntryPoints ||
                          element->layer == editor::MapLayer::Cameras)) {
        header_fields(document, primary, several);
        view_->sync();
        element = document.find(primary);
        if (!element) {
            return;
        }
    } else if (tools_ && document.map_entity(primary)) {
        entity_fields(document, primary, several);
        view_->sync();
        element = document.find(primary);
        if (!element) {
            return;
        }
    }
    if (section("Advanced", false, "inspector.advanced") &&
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
    if (value == text_before_) {
        return;
    }
    const auto set = [&](std::string model::MapObject::* member, const char* label) {
        tools_->edit().set_objects(text_ids_, [&](model::MapObject& o) { o.*member = value; }, label);
    };
    if (field == 1) {
        set(&model::MapObject::name, "Rename");
    } else if (field == 2) {
        set(&model::MapObject::category, "Set category");
    } else if (field == 3) {
        set(&model::MapObject::animation, "Set animation");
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
    const bool transform = section("Transform");
    constexpr float per_metre = editor::kUnitsPerMetre;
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
    if (transform && !several && placement) {
        editor::Placement p = *placement;
        float position[3] = {p.position.x / per_metre, p.position.y / per_metre, p.position.z / per_metre};
        bool changed = ImGui::DragFloat3(prop("Position"), position, 0.02f, 0, 0, "%.2f");
        ui_mark("inspector.position");
        tip("In metres");
        began();
        if (changed) {
            const Vec3 to{position[0] * per_metre, position[1] * per_metre, position[2] * per_metre};
            const Vec3 delta{to.x - p.position.x, to.y - p.position.y, to.z - p.position.z};
            p.position = to;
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
        changed = ImGui::DragFloat3(prop("Rotation"), euler_edit_.data(), 0.5f, 0, 0, "%.1f");
        ui_mark("inspector.rotation");
        tip("In degrees");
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
        changed = ImGui::DragFloat3(prop("Scale"), scale, 0.01f, 0.01f, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ui_mark("inspector.scale");
        began();
        if (changed) {
            p.scale = {scale[0], scale[1], scale[2]};
            rebound();
            edit.set_placement(primary, p, field_gesture_);
        }
        ended();
    } else if (const auto pivot = transform ? edit.pivot() : std::nullopt) {
        float position[3] = {pivot->x / per_metre, pivot->y / per_metre, pivot->z / per_metre};
        bool changed = ImGui::DragFloat3(prop("Middle"), position, 0.02f, 0, 0, "%.2f");
        tip("In metres");
        began();
        if (changed) {
            editor::Motion m;
            m.move = {position[0] * per_metre - pivot->x, position[1] * per_metre - pivot->y,
                      position[2] * per_metre - pivot->z};
            edit.transform(m, "Move " + std::to_string(document.selection().size()) + " objects",
                           field_gesture_);
        }
        ended();
        // Turning and scaling a group have no value of their own: the fields start anew each time.
        float turn = turn_edit_;
        changed = ImGui::DragFloat(prop("Turn by"), &turn, 0.5f, 0, 0, "%.1f deg");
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
    const std::vector<ElementId> all = several ? edit.movable() : std::vector<ElementId>{primary};
    ImGui::BeginDisabled(element.locked);
    if (section("Object")) {
        const auto text = [&](int field, const char* label, std::string model::MapObject::* member,
                              const char* about) {
            const std::string& now = document.map_object(primary)->*member;
            bool mixed = false;
            for (const ElementId id : all) {
                const model::MapObject* other = document.map_object(id);
                mixed = mixed || (other && other->*member != now);
            }
            std::array<char, 128> local{};
            std::snprintf(local.data(), local.size(), "%s", mixed ? "" : now.c_str());
            const bool mine = text_field_ == field && text_target_ == primary;
            ImGui::InputTextWithHint(prop(label), mixed ? "mixed" : "", mine ? text_edit_.data() : local.data(),
                                     local.size());
            ui_mark(std::string("inspector.") + label);
            tip(about);
            if (ImGui::IsItemActivated()) {
                text_field_ = field;
                text_target_ = primary;
                text_ids_ = all;
                text_edit_ = local;
                text_before_ = local.data();
            }
            if (ImGui::IsItemDeactivatedAfterEdit() && text_field_ == field) {
                apply_text();
            } else if (ImGui::IsItemDeactivated() && text_field_ == field) {
                text_field_ = 0;
            }
        };
        if (!several) { // one name for many would lose theirs
            text(1, "Name", &model::MapObject::name, "What scripts and lists call it");
        }
        text(2, "Category", &model::MapObject::category, "A group of the map's own, such as Street");
        text(3, "Animation", &model::MapObject::animation, "The clip it plays from the start; none: the prototype's");
        const std::string& path = document.map_object(primary)->path;
        std::string chosen;
        if (search_combo("Path", path.empty() ? "None" : path.c_str(),
                         [&]() -> std::span<const std::string> {
                             if (path_names_revision_ != document.list_revision()) {
                                 path_names_revision_ = document.list_revision();
                                 path_names_.clear();
                                 for (const editor::MapElement& e : document.elements()) {
                                     const model::MapEntity* entity =
                                         e.layer == editor::MapLayer::Paths && !e.removed ? document.map_entity(e.id)
                                                                                          : nullptr;
                                     if (entity && !entity->name.empty()) {
                                         path_names_.push_back(entity->name);
                                     }
                                 }
                                 std::sort(path_names_.begin(), path_names_.end());
                             }
                             return path_names_;
                         },
                         chosen, "None")) {
            edit.set_objects(all, [&](model::MapObject& o) { o.path = chosen; }, "Set path");
        }
        ui_mark("inspector.Path");
    }

    // Optional parts, where all selected are of one prototype.
    const std::string shared = vfs::fold_case(document.map_object(primary)->prototype);
    const bool alike = std::all_of(all.begin(), all.end(), [&](ElementId id) {
        const model::MapObject* o = document.map_object(id);
        return o && vfs::fold_case(o->prototype) == shared;
    });
    if (alike) {
        auto parts = optional_parts_.find(shared);
        if (parts == optional_parts_.end()) {
            parts = optional_parts_
                        .emplace(shared, view_->optional_parts(document.map_object(primary)->prototype))
                        .first;
        }
        if (!parts->second.empty() && section("Parts")) {
            const auto set = [&](std::span<const MapView::OptionalPart> changed, bool on, const std::string& label) {
                edit.set_objects(
                    all,
                    [&](model::MapObject& o) {
                        for (const MapView::OptionalPart& part : changed) {
                            const auto at = std::find(o.children.begin(), o.children.end(), part.id);
                            if (on && at == o.children.end()) {
                                o.children.push_back(part.id);
                            } else if (!on && at != o.children.end()) {
                                o.children.erase(at);
                            }
                        }
                    },
                    label);
            };
            if (ImGui::SmallButton("All")) {
                set(parts->second, true, "Show all parts");
            }
            tip("Show all");
            ImGui::SameLine();
            if (ImGui::SmallButton("None")) {
                set(parts->second, false, "Hide all parts");
            }
            tip("Hide all");
            // A house lists hundreds: scrolled, and only the rows in sight drawn.
            const float row = ImGui::GetFrameHeightWithSpacing();
            const float height = row * std::min(static_cast<float>(parts->second.size()), 10.0f);
            if (ImGui::BeginChild("parts", {0, height})) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(parts->second.size()), row);
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        const MapView::OptionalPart& part = parts->second[static_cast<std::size_t>(i)];
                        std::size_t on = 0;
                        for (const ElementId id : all) {
                            const model::MapObject* o = document.map_object(id);
                            on += o && std::find(o->children.begin(), o->children.end(), part.id) != o->children.end();
                        }
                        int state = (on > 0 ? 1 : 0) | (on == all.size() ? 2 : 0); // 1 alone: mixed
                        ImGui::PushID(i);
                        if (ImGui::CheckboxFlags(part.name.c_str(), &state, 3)) {
                            const bool show = state == 3;
                            set({&part, 1}, show, (show ? "Show " : "Hide ") + part.name);
                        }
                        ui_mark("inspector.part." + part.name);
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndChild();
        }
    }

    // Commands: the prototype's unless the map says otherwise. Added and removed for all selected.
    const std::string key = vfs::fold_case(document.map_object(primary)->prototype);
    auto defaults = prototype_commands_.find(key);
    if (defaults == prototype_commands_.end()) {
        defaults = prototype_commands_
                       .emplace(key, view_->prototype_commands(document.map_object(primary)->prototype))
                       .first;
    }
    const bool own = !same_commands(document.map_object(primary)->commands, defaults->second);
    bool reset = false;
    const bool commands_open =
        own ? section("Commands*###commands", true, "Reset", "Reset commands",
                      "inspector.commands.reset", reset)
            : section("Commands###commands");
    if (reset) {
        // Each one's own prototype's, not those of the last one selected.
        for (const ElementId id : all) {
            if (const model::MapObject* o = document.map_object(id)) {
                const std::string folded = vfs::fold_case(o->prototype);
                if (!prototype_commands_.contains(folded)) {
                    prototype_commands_.emplace(folded, view_->prototype_commands(o->prototype));
                }
            }
        }
        edit.set_objects(
            all,
            [&](model::MapObject& o) { o.commands = prototype_commands_.at(vfs::fold_case(o.prototype)); },
            "Reset commands");
    } else if (commands_open) {
        std::string remove;
        const std::vector<std::string>& commands = document.map_object(primary)->commands;
        for (std::size_t i = 0; i < commands.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(commands[i].c_str());
            if (remove_button("Remove command")) {
                remove = commands[i];
            }
            ImGui::PopID();
        }
        if (!remove.empty()) {
            edit.set_objects(
                all, [&](model::MapObject& o) { std::erase(o.commands, remove); }, "Remove command " + remove);
        }
        std::string add;
        if (search_combo("Add", "Choose...",
                         [&]() -> std::span<const std::string> {
                             if (command_names_.empty()) {
                                 command_names_ = script_commands(view_->loader());
                             }
                             return command_names_;
                         },
                         add) &&
            !add.empty()) {
            edit.set_objects(
                all,
                [&](model::MapObject& o) {
                    if (std::find(o.commands.begin(), o.commands.end(), add) == o.commands.end()) {
                        o.commands.push_back(add);
                    }
                },
                "Add command " + add);
        }
        ui_mark("inspector.command");
        tip("Command scripts");
    }
    ImGui::EndDisabled();

    if (const auto traits = codec::legacy::person_traits(*document.map_object(primary))) {
        if (section("Person")) {
            char value[32];
            std::snprintf(value, sizeof value, "%.0f", traits->health);
            prop_text("Health", value);
            std::snprintf(value, sizeof value, "%.0f", traits->life);
            prop_text("Life", value);
        }
    }
}

// Day, night and weather in the viewport: a preview, nothing of it is part of the map.
// The fields of an area, line or point, from the table of its kind. With several of one kind
// selected a change goes to all of them.
void EditorApp::entity_fields(editor::MapDocument& document, ElementId primary, bool several) {
    editor::MapEdit& edit = tools_->edit();
    AreaTool& areas = tools_->areas();
    const model::MapEntity& entity = *document.map_entity(primary);
    const editor::EntityKindInfo* info = editor::entity_info(entity.kind);
    if (!info) {
        return;
    }
    std::vector<ElementId> ids;
    for (const ElementId id : edit.selected_entities()) {
        if (document.map_entity(id)->kind == entity.kind) {
            ids.push_back(id);
        }
    }
    ImGui::TextDisabled("%s", info->name);
    tip(info->tip);
    if (const std::string problem = editor::entity_problem(entity); !problem.empty()) {
        warning(problem.c_str());
    }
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

    if (section("Fields")) {
        for (const editor::EntityField& f : editor::entity_fields(entity.kind)) {
            // A surface's picture can be a material of the editor, which has a size of its own and no blending.
            bool material = false;
            if (entity.kind == model::MapEntityKind::DetailPolygon) {
                const editor::EntityField* texture = editor::find_field(entity.kind, "texture");
                material = texture && codec::native::is_material_path(texture->text(entity));
                if (material && std::string_view(f.id) == "blend") {
                    continue;
                }
                if (std::string_view(f.id) == "texture") {
                    ImGui::PushID(f.id);
                    std::string value = f.text(entity);
                    const editor::AssetIndex* assets = workspace_ ? workspace_->index.get() : nullptr;
                    Thumbnails* thumbnails = workspace_ ? workspace_->thumbnails.get() : nullptr;
                    bool changed = picture_picker(prop("Material"), assets, thumbnails, PickSet::Surface, value);
                    ui_mark("inspector.field.texture");
                    if (auto dropped = accept_picture_drop(PickSet::Surface)) {
                        value = std::move(*dropped);
                        changed = true;
                    }
                    ImGui::PopID();
                    if (changed) {
                        edit.edit_entities(ids, [&](model::MapEntity& e) { editor::set_surface_texture(e, value); },
                                           "Set material");
                        break; // `entity` is read again next frame
                    }
                    continue;
                }
            }
            ImGui::PushID(f.id);
            prop(material && std::string_view(f.id) == "repeat" ? "Scale" : f.label);
            const std::string label = std::string("Set ") + f.label;
            const std::string mark = std::string("inspector.field.") + f.id;
            switch (f.type) {
            case editor::FieldType::Text: {
                const ImGuiID item = ImGui::GetID("##text");
                if (ImGui::GetActiveID() != item) {
                    std::snprintf(entity_text_.data(), entity_text_.size(), "%s", f.text(entity).c_str());
                }
                ImGui::InputText("##text", entity_text_.data(), entity_text_.size());
                ui_mark(mark);
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const std::string value = entity_text_.data();
                    edit.edit_entities(ids, [&](model::MapEntity& e) { f.set_text(e, value); }, label);
                }
                break;
            }
            case editor::FieldType::Number:
            case editor::FieldType::Count: {
                double value = f.number(entity);
                const bool whole = f.type == editor::FieldType::Count;
                const bool changed = ImGui::DragScalar("##n", ImGuiDataType_Double, &value,
                                                       whole ? 1.0f : 0.05f, &f.min, &f.max,
                                                       whole ? "%.0f" : "%.2f", ImGuiSliderFlags_AlwaysClamp);
                ui_mark(mark);
                began();
                if (changed) {
                    edit.edit_entities(ids, [&](model::MapEntity& e) { f.set_number(e, value); }, label,
                                       field_gesture_);
                }
                ended();
                break;
            }
            case editor::FieldType::Flag: {
                bool value = f.number(entity) != 0;
                if (ImGui::Checkbox("##f", &value)) {
                    edit.edit_entities(ids, [&](model::MapEntity& e) { f.set_number(e, value ? 1 : 0); }, label);
                }
                ui_mark(mark);
                break;
            }
            case editor::FieldType::Choice: {
                const auto current = static_cast<std::size_t>(std::max(0.0, f.number(entity)));
                const char* shown = current < f.choices.size() ? f.choices[current].c_str() : "?";
                if (ImGui::BeginCombo("##c", shown)) {
                    for (std::size_t i = 0; i < f.choices.size(); ++i) {
                        if (ImGui::Selectable(f.choices[i].c_str(), i == current)) {
                            edit.edit_entities(ids, [&](model::MapEntity& e) { f.set_number(e, static_cast<double>(i)); },
                                               label);
                        }
                    }
                    ImGui::EndCombo();
                }
                ui_mark(mark);
                break;
            }
            }
            tip(f.tip);
            ImGui::PopID();
        }
    }

    // --- Where it is ---------------------------------------------------------------------------
    const bool place_open = section(info->shape == editor::EntityShape::Point ? "Position" : "Points");
    const auto metres = [](Vec3 v) { return std::array<float, 3>{v.x / editor::kUnitsPerMetre, v.y / editor::kUnitsPerMetre, v.z / editor::kUnitsPerMetre}; };
    if (!place_open) {
        if (!several && entity.kind == model::MapEntityKind::Street) {
            tools_->road_panel(primary, workspace_->index.get());
        }
        return;
    }
    if (info->shape == editor::EntityShape::Point && !several) {
        std::array<float, 3> at = metres(editor::entity_place(entity));
        const bool changed = ImGui::DragFloat3(prop("Position"), at.data(), 0.05f, 0, 0, "%.2f");
        ui_mark("inspector.entity.position");
        tip("In metres");
        began();
        if (changed) {
            const Vec3 place{at[0] * editor::kUnitsPerMetre, at[1] * editor::kUnitsPerMetre,
                             at[2] * editor::kUnitsPerMetre};
            edit.edit_entities({primary}, [&](model::MapEntity& e) { editor::set_entity_place(e, place); },
                               "Move", field_gesture_);
        }
        ended();
        return;
    }
    if (info->shape == editor::EntityShape::Point) {
        ImGui::TextDisabled("G moves them with the pointer");
        return;
    }
    const std::size_t count = editor::entity_points(entity).size();
    prop_text("Count", std::to_string(count).c_str());
    const bool line = info->shape == editor::EntityShape::Line;
    const int pressed =
        line ? button_row({{"Select all", nullptr, "inspector.points.all"},
                           {"Reverse", "Reverse direction",
                            "inspector.points.reverse"}})
             : button_row({{"Select all", nullptr, "inspector.points.all"}});
    if (pressed == 0) {
        areas.select_all_vertices();
    } else if (pressed == 1) {
        areas.reverse_primary();
        return;
    }
    if (areas.has_vertices() && areas.vertices().size() == 1 && !several) {
        const std::size_t index = areas.vertices().front();
        const std::vector<Vec3>& points = editor::entity_points(entity);
        if (index < points.size()) {
            std::array<float, 3> at = metres(points[index]);
            const bool changed = ImGui::DragFloat3(prop("Point"), at.data(), 0.05f, 0, 0, "%.2f");
            ui_mark("inspector.point");
            tip("In metres");
            began();
            if (changed) {
                const Vec3 place{at[0] * editor::kUnitsPerMetre, at[1] * editor::kUnitsPerMetre,
                                 at[2] * editor::kUnitsPerMetre};
                edit.edit_entities({primary}, [&](model::MapEntity& e) {
                    if (index < editor::entity_points(e).size()) {
                        editor::entity_points(e)[index] = place;
                    }
                }, "Move point", field_gesture_);
            }
            ended();
        }
    } else {
        ImGui::TextDisabled("Click a point to select it");
        help("Shift+click an edge adds a point. G moves the selected points, or the whole shape if none "
             "is selected; X or Backspace deletes them.");
    }
    if (!several && entity.kind == model::MapEntityKind::Street) {
        tools_->road_panel(primary, workspace_->index.get());
    }
}

// The fields of an entry point, an exit or a camera: parts of the map's header. A change goes to
// all selected elements of the same sort.
void EditorApp::header_fields(editor::MapDocument& document, ElementId primary, bool several) {
    editor::MapEdit& edit = tools_->edit();
    const editor::MapElement* element = document.find(primary);
    if (!element) {
        return;
    }
    const bool entry = element->layer == editor::MapLayer::EntryPoints;
    const std::uint32_t index = element->index;
    const editor::HeaderState& header = document.header();
    if ((entry && index >= header.entry_points.size()) || (!entry && index >= header.cameras.size() + header.start.has_value())) {
        return;
    }
    const bool start = !entry && index >= header.cameras.size();
    std::vector<ElementId> same; // the selected ones of this sort
    for (const ElementId id : edit.selected_header()) {
        const editor::MapElement* other = document.find(id);
        if (other && other->layer == element->layer) {
            same.push_back(id);
        }
    }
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
    // `change` alters each selected element of this sort.
    const auto each = [&](const std::function<void(model::MapEntryPoint&)>& on_entry,
                          const std::function<void(model::MapCameraView&)>& on_camera, const char* label,
                          std::uint64_t gesture) {
        edit.edit_header(
            [&](editor::HeaderState& h) {
                for (const ElementId id : same) {
                    const editor::MapElement* e = document.find(id);
                    if (entry && e->index < h.entry_points.size()) {
                        on_entry(h.entry_points[e->index]);
                    } else if (!entry && e->index < h.cameras.size()) {
                        on_camera(h.cameras[e->index]);
                    } else if (!entry && h.start) {
                        on_camera(*h.start);
                    }
                }
            },
            label, gesture);
    };
    constexpr float kDegrees = 57.29577951f;
    const float per_metre = editor::kUnitsPerMetre;

    ImGui::TextDisabled("%s", entry ? "Entry or exit" : start ? "Start camera" : "Camera");
    tip(entry ? "Unit access"
              : "Saved view");
    if (section("Fields")) {
        const auto row = [&](const char* label, const char* help_text) {
            prop(label);
            tip(help_text);
        };
        const auto look = [&](Vec3 v) { return std::atan2(v.y, v.x) * kDegrees; };
        if (entry) {
            const model::MapEntryPoint& p = header.entry_points[index];
            row("Kind", "Vehicle type");
            constexpr const char* kKinds[] = {"Land", "Air", "Water"};
            if (ImGui::BeginCombo("##kind", kKinds[std::min<std::uint32_t>(p.kind, 2)])) {
                for (std::uint32_t k = 0; k < 3; ++k) {
                    if (ImGui::Selectable(kKinds[k], k == p.kind)) {
                        each([&](model::MapEntryPoint& e) { e.kind = k; }, nullptr, "Set kind", 0);
                    }
                }
                ImGui::EndCombo();
            }
            ui_mark("inspector.header.kind");
            row("Entry", "Entry point");
            bool is_entry = p.distance > 0;
            if (ImGui::Checkbox("##entry", &is_entry)) {
                each([&](model::MapEntryPoint& e) { e.distance = is_entry ? 130 * per_metre : 0; }, nullptr,
                     is_entry ? "Make entry" : "Make exit", 0);
            }
            ui_mark("inspector.header.entry");
            if (p.distance > 0) {
                row("Distance", "Drive-in distance");
                float metres = p.distance / per_metre;
                const bool changed = ImGui::DragFloat("##distance", &metres, 0.5f, 1, 2000, "%.1f m");
                ui_mark("inspector.header.distance");
                began();
                if (changed) {
                    each([&](model::MapEntryPoint& e) { e.distance = metres * per_metre; }, nullptr, "Set distance",
                         field_gesture_);
                }
                ended();
            }
            row("Looks to", "The way units head, degrees from east, counter-clockwise.");
            float degrees = look(p.direction);
            const bool turned = ImGui::DragFloat("##look", &degrees, 1.0f, -180, 180, "%.0f deg");
            ui_mark("inspector.header.look");
            began();
            if (turned) {
                const float r = degrees / kDegrees;
                each([&](model::MapEntryPoint& e) { e.direction = {std::cos(r), std::sin(r), 0}; }, nullptr,
                     "Turn", field_gesture_);
            }
            ended();
        } else {
            const model::MapCameraView& c = start ? *header.start : header.cameras[index];
            if (!start) {
                row("Name", "What a script calls it by, such as cs0.");
                if (ImGui::GetActiveID() != ImGui::GetID("##name")) {
                    std::snprintf(entity_text_.data(), entity_text_.size(), "%s", c.name.c_str());
                }
                ImGui::InputText("##name", entity_text_.data(), entity_text_.size());
                ui_mark("inspector.header.name");
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const std::string name = entity_text_.data();
                    each(nullptr, [&](model::MapCameraView& e) { e.name = name; }, "Rename", 0);
                }
            }
            const auto angle = [&](const char* label, const char* what, float value, float low, float high,
                                   const std::function<void(model::MapCameraView&, float)>& set) {
                row(label, what);
                const std::string id = std::string("##") + label;
                const bool changed = ImGui::DragFloat(id.c_str(), &value, 0.5f, low, high, "%.1f deg");
                ui_mark(std::string("inspector.header.") + label);
                began();
                if (changed) {
                    each(nullptr, [&](model::MapCameraView& e) { set(e, value); }, label, field_gesture_);
                }
                ended();
            };
            angle("Yaw", "Degrees from east, counter-clockwise.", c.yaw, -360, 360,
                  [](model::MapCameraView& e, float v) { e.yaw = v; });
            angle("Pitch", "Degrees, positive looks down.", c.pitch, -90, 90,
                  [](model::MapCameraView& e, float v) { e.pitch = v; });
            angle("Roll", "Tilt of the horizon, degrees.", c.roll, -180, 180,
                  [](model::MapCameraView& e, float v) { e.roll = v; });
        }
    }

    if (!entry) {
        const int pressed = button_row(
            {{"From view", nullptr,
              "inspector.header.from_view"},
             {"Look through", nullptr, "inspector.header.look_through"}});
        if (pressed == 0) {
            const render::Camera& camera = view_->scene().camera;
            const Vec3 eye = camera.eye(), forward = camera.forward();
            const float yaw = std::atan2(forward.y, forward.x) * kDegrees;
            const float pitch = std::asin(std::clamp(-forward.z, -1.0f, 1.0f)) * kDegrees;
            each(nullptr, [&](model::MapCameraView& e) {
                e.position = eye;
                e.yaw = yaw;
                e.pitch = pitch;
                e.roll = 0;
            }, "Camera from view", 0);
        }
        if (pressed == 1) {
            const model::MapCameraView& c = start ? *document.header().start : document.header().cameras[index];
            gliding([&] { view_->look_from(c.position, c.yaw, c.pitch); });
        }
    }

    if (!section("Position")) {
        return;
    }
    if (!several) {
        const Vec3 at = entry ? header.entry_points[index].position
                              : (start ? header.start->position : header.cameras[index].position);
        std::array<float, 3> metres{at.x / per_metre, at.y / per_metre, at.z / per_metre};
        const bool changed = ImGui::DragFloat3(prop("Position"), metres.data(), 0.05f, 0, 0, "%.2f");
        ui_mark("inspector.header.position");
        tip("In metres");
        began();
        if (changed) {
            const Vec3 place{metres[0] * per_metre, metres[1] * per_metre, metres[2] * per_metre};
            each([&](model::MapEntryPoint& e) { e.position = place; }, [&](model::MapCameraView& e) { e.position = place; },
                 "Move", field_gesture_);
        }
        ended();
    } else {
        ImGui::TextDisabled("G moves them with the pointer");
    }
}

void EditorApp::environment_popup() {
    if (!ImGui::BeginPopup("environment")) {
        return;
    }
    Environment& e = environment_;
    const viewer::Scene& scene = view_->scene();
    ImGui::BeginDisabled(!scene.time_gradient);
    float hours = static_cast<float>(e.time_of_day.value_or(scene.day_seconds) / 3600);
    char label[32];
    const int minutes = static_cast<int>(hours * 60 + 0.5f);
    std::snprintf(label, sizeof label, "%02d:%02d", minutes / 60 % 24, minutes % 60);
    if (ImGui::SliderFloat(prop("Time"), &hours, 0, 24, label)) {
        e.time_of_day = hours * 3600.0;
    }
    ui_mark("environment.time");
    constexpr std::optional<double> kTimes[] = {std::nullopt, 12 * 3600.0, 19.5 * 3600, 23 * 3600.0};
    if (const int pressed = button_row({{"Map's", "Start time", "environment.Map's"},
                                        {"Noon", nullptr, "environment.Noon"},
                                        {"Evening", nullptr, "environment.Evening"},
                                        {"Night", nullptr, "environment.Night"}});
        pressed >= 0) {
        e.time_of_day = kTimes[pressed];
    }
    ImGui::EndDisabled();
    if (!scene.time_gradient) {
        ImGui::TextDisabled("No time gradient");
        help("The map has none: only the sun below changes.");
    }
    ImGui::SliderFloat(prop("Sun from"), &e.sun_azimuth, 0, 360, "%.0f deg");
    ImGui::SliderFloat(prop("Sun height"), &e.sun_elevation, 0, 90, "%.0f deg");
    ImGui::SliderFloat(prop("Rain"), &e.rain, 0, 1);
    ui_mark("environment.rain");
    ImGui::SliderFloat(prop("Fog"), &e.fog, 0, 2);
    if (!view_->document()) { // a model: its lights are the light editor's
        if (wide_button("Reset")) {
            e = {};
        }
        ImGui::EndPopup();
        return;
    }
    ImGui::Checkbox(prop("Map lights"), &e.lights);
    ImGui::BeginDisabled(!e.lights);
    ImGui::Checkbox(prop("Headlights"), &e.headlights);
    ui_mark("environment.headlights");
    ImGui::Checkbox(prop("Blue lights"), &e.blue_lights);
    ImGui::EndDisabled();
    if (wide_button("Reset")) {
        e = {};
    }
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

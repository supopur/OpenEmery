// The light editor's step sequencer: which pattern, who plays it, its rows and their steps.

#include "light_tools.hpp"

#include "light_widgets.hpp"
#include "ui_script.hpp"

#include "oe/render/beacons.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace oe::editor_app {
namespace {

constexpr const char* kWigWags[] = {"None", "Head left", "Head right", "Tail left", "Tail right"};

} // namespace

void LightTools::group_choice(std::size_t pattern) {
    const std::string id = setup().patterns[pattern].id;
    std::vector<std::string> in;
    for (const model::LightGroupDef& g : setup().groups) {
        if (contains(g.patterns, id)) {
            in.push_back(g.name);
        }
    }
    // Without a group nothing plays it: that must not look like a pattern that is only dark now.
    if (in.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 170, 60, 255));
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
    const bool open = ImGui::BeginCombo("##groups", in.empty() ? "No group" : joined(in).c_str());
    if (in.empty()) {
        ImGui::PopStyleColor();
    }
    ui_mark("sequencer.groups");
    if (!open) {
        tip("Played by");
        return;
    }
    for (std::size_t g = 0; g < setup().groups.size(); ++g) {
        model::LightGroupDef group = setup().groups[g];
        bool member = contains(group.patterns, id);
        if (ImGui::Checkbox(group.name.c_str(), &member)) {
            set_member(group.patterns, id, member);
            if (member && !contains(groups_on_, group.name)) {
                groups_on_.push_back(group.name);
            }
            edit_->set_group(g, std::move(group));
        }
    }
    if (ImGui::Selectable("New group")) {
        history().seal();
        history().begin("New group");
        if (const auto made = edit_->add_group("group")) {
            model::LightGroupDef group = setup().groups[*made];
            group.patterns.push_back(id);
            groups_on_.push_back(group.name);
            edit_->set_group(*made, std::move(group));
        }
        history().end();
    }
    ImGui::EndCombo();
}

void LightTools::add_rows(std::size_t pattern, const std::vector<std::string>& ids, bool each) {
    history().seal();
    history().begin("Add rows");
    if (each) {
        for (const std::string& id : ids) {
            edit_->add_row(pattern, {{id}, model::WigWag::None, 0});
        }
    } else {
        edit_->add_row(pattern, {ids, model::WigWag::None, 0});
    }
    history().end();
}

void LightTools::row_menu(std::size_t pattern, std::size_t r) {
    if (!ImGui::BeginPopup("row")) {
        return;
    }
    model::StepPattern p = setup().patterns[pattern];
    model::PatternRow& row = p.rows[r];
    constexpr std::pair<const char*, editor::RowChange> kChanges[] = {
        {"Invert", editor::RowChange::Invert},       {"Shift left", editor::RowChange::Earlier},
        {"Shift right", editor::RowChange::Later},   {"Fill", editor::RowChange::Fill},
        {"Clear", editor::RowChange::Clear},         {"Duplicate", editor::RowChange::Duplicate},
        {"Move up", editor::RowChange::Up},          {"Move down", editor::RowChange::Down}};
    for (const auto& [name, change] : kChanges) {
        const bool fits = !(change == editor::RowChange::Up && r == 0) &&
                          !(change == editor::RowChange::Down && r + 1 == p.rows.size());
        // The ones that are pressed several times in a row leave the menu open.
        const bool stays = change == editor::RowChange::Earlier || change == editor::RowChange::Later;
        ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, !stays);
        const bool pressed = ImGui::MenuItem(name, nullptr, false, fits);
        ImGui::PopItemFlag();
        if (pressed) {
            edit_->change_row(pattern, r, change);
            ImGui::EndPopup();
            return;
        }
    }
    ImGui::Separator();
    int wigwag = static_cast<int>(row.wigwag);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
    bool changed = ImGui::Combo("Wig-wag", &wigwag, kWigWags, IM_ARRAYSIZE(kWigWags));
    row.wigwag = static_cast<model::WigWag>(wigwag);
    ImGui::SeparatorText("Lights");
    for (const model::SetupLight& l : setup().lights) {
        bool member = contains(row.lights, l.id);
        // A row drives one light at least.
        ImGui::BeginDisabled(member && row.lights.size() == 1);
        if (ImGui::Checkbox(l.id.c_str(), &member)) {
            set_member(row.lights, l.id, member);
            changed = true;
        }
        ImGui::EndDisabled();
    }
    if (changed) {
        edit_->set_pattern(pattern, std::move(p));
    }
    ImGui::EndPopup();
}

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
            ImGui::OpenPopup("new_pattern");
        }
        ui_mark("sequencer.new");
        if (ImGui::BeginPopup("new_pattern")) {
            pattern_menu();
            ImGui::EndPopup();
        }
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
        ImGui::OpenPopup("new_pattern");
    }
    ui_mark("sequencer.new");
    tip("New pattern");
    if (ImGui::BeginPopup("new_pattern")) {
        const std::size_t before = setup().patterns.size();
        pattern_menu();
        ImGui::EndPopup();
        if (setup().patterns.size() != before) {
            return; // the new one is shown from the next frame
        }
    }
    same_line_if_fits(button_width("Duplicate"));
    if (ImGui::Button("Duplicate")) {
        if (const auto made = edit_->duplicate_pattern(i)) {
            shown_pattern_ = setup().patterns[*made].id;
            select(Kind::Pattern, shown_pattern_);
        }
        return;
    }
    ui_mark("sequencer.duplicate");
    same_line_if_fits(9 * em);
    group_choice(i);
    same_line_if_fits(7 * em + ImGui::CalcTextSize("Speed").x);
    model::StepPattern p = setup().patterns[i];
    ImGui::SetNextItemWidth(6 * em);
    if (ImGui::DragFloat("Speed", &p.bpm, 2, 1, 6000, "%.0f")) {
        p.bpm = std::clamp(p.bpm, 1.0f, 60000.0f);
        edit_->set_pattern(i, p, field_gesture());
    }
    ui_mark("sequencer.bpm");
    tip("Steps/minute");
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
        std::vector<std::string> chosen;
        for (const std::string& id : selected_ids()) {
            if (light_index(id)) {
                chosen.push_back(id);
            }
        }
        if (chosen.size() > 1) {
            const std::string count = " (" + std::to_string(chosen.size()) + ")";
            if (ImGui::Selectable(("Selected, one row" + count).c_str())) {
                add_rows(i, chosen, false);
            }
            ui_mark("row_for.selected");
            if (ImGui::Selectable(("Selected, row each" + count).c_str())) {
                add_rows(i, chosen, true);
            }
            ui_mark("row_for.each");
            ImGui::Separator();
        }
        for (const model::SetupLight& l : setup().lights) {
            if (ImGui::Selectable(l.id.c_str())) {
                add_rows(i, {l.id}, false);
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
        tip(tail ? "Brake lamps" : "Head lamps");
    }

    p = setup().patterns[i];
    const float label = std::clamp(ImGui::GetContentRegionAvail().x * 0.3f, 8 * em, 13 * em);
    const float height = ImGui::GetFrameHeight();
    const float cell =
        std::max(0.9f * em, std::min(2.2f * em, (ImGui::GetContentRegionAvail().x - label - em) /
                                                    static_cast<float>(p.steps)));
    ImGui::BeginChild("grid", ImVec2(0, 0), 0, ImGuiWindowFlags_HorizontalScrollbar);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const std::uint32_t head = render::pattern_step(p.bpm, p.steps, time);
    for (std::size_t r = 0; r < p.rows.size(); ++r) {
        const model::PatternRow& row = p.rows[r];
        ImGui::PushID(static_cast<int>(r));
        ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + static_cast<float>(r + 1) * height));
        std::string text = joined(row.lights);
        if (row.wigwag != model::WigWag::None) {
            text += std::string("  [") + kWigWags[static_cast<std::size_t>(row.wigwag)] + "]";
        }
        const bool on = std::all_of(row.lights.begin(), row.lights.end(),
                                    [&](const std::string& id) { return selected({Kind::Light, id}); });
        const float buttons = 2 * height;
        if (ImGui::Selectable((text + "###row").c_str(), on, 0, ImVec2(std::max(1.0f, label - buttons - 8), height - 2))) {
            select_ids(row.lights);
        }
        ui_mark("sequencer.row." + std::to_string(r));
        const bool menu = ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
        ImGui::SetCursorScreenPos(ImVec2(origin.x + label - buttons - 4, origin.y + static_cast<float>(r + 1) * height));
        if (ImGui::Button("...", ImVec2(height - 2, height - 2)) || menu) {
            ImGui::OpenPopup("row");
        }
        ui_mark("sequencer.row_menu." + std::to_string(r));
        tip("Row menu");
        ImGui::SetCursorScreenPos(ImVec2(origin.x + label - height - 4, origin.y + static_cast<float>(r + 1) * height));
        const bool remove = ImGui::Button("x", ImVec2(height - 2, height - 2));
        ui_mark("sequencer.row_delete." + std::to_string(r));
        tip("Delete row");
        row_menu(i, r);
        ImGui::PopID();
        if (remove) {
            edit_->remove_row(i, r);
        }
        if (setup().patterns[i].rows.size() != p.rows.size()) {
            break; // the rest is drawn from the next frame
        }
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
        const model::Color8 c = color.value_or(kDefaultLightColor);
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

} // namespace oe::editor_app

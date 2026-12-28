// The road tools' buttons and forms: the tool column, the row above the picture, the roads at its
// bottom and the inspector.
#include "road_tools.hpp"

#include "road_icons.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/roads/expand.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace oe::editor_app {

using namespace roads;
using model::JunctionControl;
using model::LaneKind;
using model::RoadLane;
using model::RoadNetwork;
using model::RoadNode;
using model::RoadSegment;

namespace {

struct ToolInfo {
    RoadTool tool;
    RoadIcon icon;
    const char *mark, *tip;
    const char* advanced; // its name in the advanced mode; null: not there
    bool simple = true;
};
constexpr ToolInfo kTools[] = {
    {RoadTool::Draw, RoadIcon::Draw, "road.tool.draw", "Draw", "Trace"},
    {RoadTool::Lane, RoadIcon::Lane, "road.tool.lane", "Single lane", "Single lane", false},
    {RoadTool::Edit, RoadIcon::Edit, "road.tool.edit", "Edit", "Lanes"},
    {RoadTool::Upgrade, RoadIcon::Upgrade, "road.tool.upgrade", "Upgrade", nullptr},
    {RoadTool::Bulldoze, RoadIcon::Bulldoze, "road.tool.bulldoze", "Bulldoze", "Remove"},
    {RoadTool::Junction, RoadIcon::Junction, "road.tool.junction", "Junctions", "Junction rules"},
    {RoadTool::Roundabout, RoadIcon::Roundabout, "road.tool.roundabout", "Roundabout", "Roundabout"},
    {RoadTool::Gate, RoadIcon::Gate, "road.tool.gate", "Road ends", "Road ends"},
    {RoadTool::Links, RoadIcon::Links, "road.tool.links", "Lane links", "Lane links", false},
    {RoadTool::Sign, RoadIcon::Sign, "road.tool.sign", "Signs", "Road rules", false},
};

constexpr const char* kSurfaceNames[] = {"Asphalt", "Dark asphalt", "Concrete", "Cobbles", "Gravel", "Dirt", "Invisible"};
constexpr ImU32 kSurfaceColours[] = {IM_COL32(74, 76, 80, 255),   IM_COL32(44, 45, 48, 255),  IM_COL32(148, 146, 140, 255),
                                     IM_COL32(112, 104, 98, 255), IM_COL32(150, 138, 118, 255), IM_COL32(118, 88, 60, 255),
                                     IM_COL32(0, 0, 0, 0)};

// The key of the button just drawn, small in its corner.
void key_letter(const char* key, float size) {
    const ImVec2 to = ImGui::GetItemRectMax();
    ImFont* font = ImGui::GetFont();
    const float px = std::max(9.0f, size * 0.27f);
    const ImVec2 text = font->CalcTextSizeA(px, 1e9f, 0, key);
    ImGui::GetWindowDrawList()->AddText(font, px, {to.x - text.x - 3, to.y - text.y - 1}, IM_COL32(255, 200, 90, 220), key);
}

// The value between a minus and a plus. -1, 0 or 1.
int stepper(const char* mark, RoadIcon icon, const char* value, const char* tooltip, bool less = true, bool more = true) {
    const float side = ImGui::GetFrameHeight();
    const float text = std::max(ImGui::CalcTextSize(value).x, ImGui::CalcTextSize("0").x);
    const float width = side + text + 6;
    int out = 0;
    ImGui::PushID(mark);
    ImGui::BeginGroup();
    if (road_button((std::string(mark) + ".less").c_str(), RoadIcon::Minus, false, "Less", 0, less)) out = -1;
    ImGui::SameLine(0, 1);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, side});
    ImDrawList& d = *ImGui::GetWindowDrawList();
    d.AddRectFilled(at, {at.x + width, at.y + side}, ImGui::GetColorU32(ImGuiCol_FrameBg));
    draw_road_icon(d, icon, {at.x + side / 2, at.y + side / 2}, side * 0.32f, ImGui::GetColorU32(ImGuiCol_Text));
    d.AddText({at.x + side + 1, at.y + ImGui::GetStyle().FramePadding.y}, ImGui::GetColorU32(ImGuiCol_Text), value);
    ImGui::SetItemTooltip("%s", tooltip);
    ImGui::SameLine(0, 1);
    if (road_button((std::string(mark) + ".more").c_str(), RoadIcon::Plus, false, "More", 0, more)) out = 1;
    ImGui::EndGroup();
    ImGui::PopID();
    return out;
}

void gap(float width) { // between two groups of a row; breaks the line where the next would not fit
    same_line_if_fits(width);
}

const char* compass(float angle) {
    static constexpr const char* kNames[] = {"East", "North-east", "North", "North-west", "West", "South-west", "South", "South-east"};
    return kNames[static_cast<std::size_t>(std::lround(angle / 0.7853982f) + 16) % 8];
}

bool contains(std::string_view text, std::string_view part) {
    return std::search(text.begin(), text.end(), part.begin(), part.end(), [](unsigned char a, unsigned char b) {
               return std::tolower(a) == std::tolower(b);
           }) != text.end();
}

void text_line(const char* format, float value) {
    char out[64];
    std::snprintf(out, sizeof out, format, static_cast<double>(value));
    ImGui::TextUnformatted(out);
}

} // namespace

std::uint64_t RoadTools::field_gesture() {
    const unsigned id = ImGui::GetItemID();
    if (id != field_id_ || ImGui::IsItemActivated() || field_gesture_ == 0) {
        field_id_ = id;
        field_gesture_ = edit_.new_gesture();
    }
    return field_gesture_;
}

// --- The column and the rows -------------------------------------------------------------------

void RoadTools::shelf(float size) {
    if (road_button("road.mode", RoadIcon::Advanced, settings_.advanced,
                    "Advanced mode",
                    size)) {
        set_advanced(!settings_.advanced);
    }
    key_letter("M", size);
    ImGui::Dummy({size, size * 0.15f});
    for (const ToolInfo& t : kTools) {
        if (settings_.advanced ? !t.advanced : !t.simple) continue;
        if (road_button(t.mark, t.icon, settings_.tool == t.tool, settings_.advanced ? t.advanced : t.tip, size)) set_tool(t.tool);
        key_letter(key_of(t.tool), size);
    }
    ImGui::Dummy({size, size * 0.15f});
    if (road_button("road.play", traffic_ ? RoadIcon::Stop : RoadIcon::Play, traffic_.has_value(),
                    "Traffic preview", size)) {
        toggle_traffic();
    }
    key_letter("P", size);
    if (road_button("road.keys", RoadIcon::Keys, keys_shown_, "Key list", size)) keys_shown_ = !keys_shown_;
}

void RoadTools::header() {
    struct Shape {
        RoadShapeMode mode;
        RoadIcon icon;
        const char *mark, *tip;
    };
    static constexpr Shape kShapes[] = {
        {RoadShapeMode::Straight, RoadIcon::Straight, "road.shape.straight", "Straight"},
        {RoadShapeMode::Curve, RoadIcon::Curve, "road.shape.curve", "Curve"},
        {RoadShapeMode::Smooth, RoadIcon::Smooth, "road.shape.smooth", "Smooth curve"},
        {RoadShapeMode::Pen, RoadIcon::Pen, "road.shape.pen", "Spline"},
    };
    const bool drawing = settings_.tool == RoadTool::Draw;
    bool first = true;
    if (drawing) {
        for (const Shape& s : kShapes) {
            if (s.mode == RoadShapeMode::Pen && !settings_.advanced) continue;
            if (!std::exchange(first, false)) ImGui::SameLine(0, 1);
            if (road_button(s.mark, s.icon, settings_.shape == s.mode, s.tip)) {
                settings_.shape = s.mode;
                corner_.reset();
            }
        }
        ImGui::SameLine();
    }
    struct Hold {
        bool SnapOptions::*value;
        RoadIcon icon;
        const char *mark, *tip;
    };
    static constexpr Hold kHolds[] = {
        {&SnapOptions::roads, RoadIcon::SnapRoads, "road.snap.roads", "Road snap"},
        {&SnapOptions::angle, RoadIcon::SnapAngle, "road.snap.angle", "Angle snap"},
        {&SnapOptions::length, RoadIcon::SnapLength, "road.snap.length", "Length snap"},
        {&SnapOptions::guides, RoadIcon::SnapGuides, "road.snap.guides", "Guide lines"},
        {&SnapOptions::grid, RoadIcon::SnapGrid, "road.snap.grid", "Grid snap"},
    };
    first = true;
    for (const Hold& h : kHolds) {
        if (!std::exchange(first, false)) ImGui::SameLine(0, 1);
        bool& on = settings_.snap.*h.value;
        if (road_button(h.mark, h.icon, on, h.tip)) on = !on;
    }
    ImGui::SameLine();
    const RoadNode* node = settings_.tool == RoadTool::Edit ? roads().node(node_) : nullptr;
    const float lift = node ? node->lift : settings_.lift;
    char text[32];
    std::snprintf(text, sizeof text, "%.1f m", lift);
    if (const int by = stepper("road.lift", RoadIcon::Up, text,
                               "Road height",
                               lift > 0)) {
        step_lift(static_cast<float>(by));
    }
    if (settings_.tool == RoadTool::Roundabout) {
        ImGui::SameLine();
        if (settings_.radius > 0) std::snprintf(text, sizeof text, "%.1f m", settings_.radius);
        else std::snprintf(text, sizeof text, "Auto");
        if (const int by = stepper("road.radius", RoadIcon::Roundabout, text, "Ring radius")) step_value(by);
        ImGui::SameLine(0, 1);
        if (road_button("road.radius.auto", RoadIcon::Auto, settings_.radius <= 0, "Automatic size")) settings_.radius = 0;
    }
    if (settings_.advanced) {
        ImGui::SameLine(0, 1);
        std::snprintf(text, sizeof text, "%g", settings_.lift_step);
        if (ImGui::Button(text)) {
            settings_.lift_step = settings_.lift_step >= 5 ? 0.25f : settings_.lift_step >= 1 ? 5.0f : settings_.lift_step * 2;
        }
        ui_mark("road.lift.step");
        tip("Height step");
    }
    if (drawing) {
        ImGui::SameLine();
        if (road_button("road.level", RoadIcon::Level, settings_.level_ground, "Level ground")) {
            settings_.level_ground = !settings_.level_ground;
        }
    }
}

// Lanes, speed and strips with plus, minus and buttons.
void RoadTools::style_row(bool wide) {
    const RoadStyle now = style();
    const int h = hand();
    const bool single = one_way(now.lanes);
    const int ahead = count(now.lanes, LaneKind::Car, 1), back = count(now.lanes, LaneKind::Car, -1);
    const float side = ImGui::GetFrameHeight();
    const auto lanes = [&](const char* mark, RoadIcon icon, int way, int n, const char* about) {
        Lanes fewer = now.lanes, more = now.lanes;
        const bool less_ok = remove_lane(fewer, way, h), more_ok = add_lane(more, way, h);
        const int by = stepper(mark, icon, std::to_string(n).c_str(), about, less_ok, more_ok);
        if (by) {
            change_style("Lanes", [&](RoadStyle& s) { by > 0 ? add_lane(s.lanes, way, h) : remove_lane(s.lanes, way, h); });
        }
    };
    if (!single || ahead > 0) lanes("road.ahead", RoadIcon::Up, 1, ahead, "Lanes ahead");
    if (!single || ahead == 0) {
        if (!single) gap(4 * side);
        lanes("road.back", RoadIcon::Down, -1, back, "Lanes back");
    }
    gap(4.5f * side);
    char text[32];
    std::snprintf(text, sizeof text, "%.0f", now.speed);
    if (const int by = stepper("road.speed", RoadIcon::Speed, text, "Speed limit", now.speed > 10, now.speed < 130)) {
        change_style("Speed", [&](RoadStyle& s) {
            s.speed = std::clamp((std::round(s.speed / 10) + static_cast<float>(by)) * 10, 10.0f, 130.0f);
        });
    }
    struct Strip {
        LaneKind kind;
        const char *mark, *tip;
    };
    static constexpr Strip kStrips[] = {
        {LaneKind::Sidewalk, "road.strip.pavement", "Pavements"},
        {LaneKind::Verge, "road.strip.verge", "Grass verge"},
        {LaneKind::Parking, "road.strip.parking", "Parking"},
        {LaneKind::Bike, "road.strip.bike", "Bike lanes"},
        {LaneKind::Bus, "road.strip.bus", "Bus lanes"},
        {LaneKind::Emergency, "road.strip.emergency", "Emergency lanes"},
        {LaneKind::Shoulder, "road.strip.shoulder", "Shoulders"},
        {LaneKind::Median, "road.strip.median", "Median"},
    };
    gap(side);
    bool first = true;
    for (const Strip& s : kStrips) {
        if (!std::exchange(first, false)) {
            ImGui::SameLine(0, 1);
            if (ImGui::GetContentRegionAvail().x < side) ImGui::NewLine();
        }
        const bool on = has_strip(now.lanes, s.kind);
        const bool can = s.kind != LaneKind::Median || !single || on;
        if (road_button(s.mark, icon_of(s.kind), on, s.tip, 0, can)) {
            change_style("Road strips", [&](RoadStyle& r) { set_strip(r.lanes, s.kind, !on, h); });
        }
    }
    gap(2 * side);
    if (road_button("road.oneway", RoadIcon::OneWay, single, "One way")) {
        change_style("One way", [&](RoadStyle& s) { set_one_way(s.lanes, !single, h); });
    }
    if (single) {
        ImGui::SameLine(0, 1);
        if (road_button("road.reverse", RoadIcon::Reverse, false, "Reverse")) {
            if (styling_selection()) {
                const auto ids = segments_;
                change("Turn round", [&](RoadNetwork& r) {
                    for (const std::uint32_t id : ids) {
                        Lanes l = r.segment(id)->lanes;
                        roads::reverse(l);
                        roads::set_lanes(r, id, std::move(l));
                    }
                });
            } else {
                roads::reverse(settings_.style.lanes);
            }
        }
    }
    gap(side);
    const auto surface = static_cast<std::size_t>(now.surface);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("road.surface", {side, side})) ImGui::OpenPopup("road_surface");
    ui_mark("road.surface");
    ImGui::SetItemTooltip("%s", kSurfaceNames[surface]);
    ImGui::GetWindowDrawList()->AddRectFilled(at, {at.x + side, at.y + side}, kSurfaceColours[surface], 3);
    ImGui::GetWindowDrawList()->AddRect(at, {at.x + side, at.y + side}, IM_COL32(255, 255, 255, 130), 3);
    if (ImGui::BeginPopup("road_surface")) {
        for (std::size_t i = 0; i < std::size(kSurfaceNames); ++i) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + side * 0.8f, p.y + side * 0.8f}, kSurfaceColours[i], 3);
            ImGui::Dummy({side * 0.8f, side * 0.8f});
            ImGui::SameLine();
            if (ImGui::Selectable(kSurfaceNames[i], i == surface)) {
                change_style("Surface", [&](RoadStyle& s) { s.surface = static_cast<model::RoadSurface>(i); });
            }
            ui_mark("road.surface." + std::to_string(i));
        }
        ImGui::EndPopup();
    }
    (void)wide;
}

void RoadTools::cards() {
    const auto& groups = presets();
    static constexpr RoadIcon kGroupIcons[] = {RoadIcon::Car, RoadIcon::Median, RoadIcon::OneWay, RoadIcon::Verge, RoadIcon::Bus};
    const float side = ImGui::GetFrameHeight();
    settings_.group = std::clamp(settings_.group, 0, static_cast<int>(groups.size()) - 1);
    const float height = side * 2.6f, width = height * 1.35f;
    ImGui::BeginGroup();
    for (std::size_t i = 0; i < groups.size(); ++i) { // in two columns beside the cards
        if (i % 2) ImGui::SameLine(0, 1);
        const float tab = (height - 2) / 3;
        if (road_button(("road.group." + std::to_string(i)).c_str(), kGroupIcons[i % std::size(kGroupIcons)],
                        settings_.group == static_cast<int>(i), groups[i].name.c_str(), tab)) {
            settings_.group = static_cast<int>(i);
        }
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, 6);
    ImGui::BeginChild("road_cards", {0, height + ImGui::GetStyle().ScrollbarSize}, 0, ImGuiWindowFlags_HorizontalScrollbar);
    if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0 && ImGui::GetIO().MouseWheelH == 0) {
        ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * width * 0.5f);
    }
    const RoadStyle now = style();
    ImDrawList& d = *ImGui::GetWindowDrawList();
    bool first = true;
    for (const Preset& p : groups[static_cast<std::size_t>(settings_.group)].presets) {
        if (!std::exchange(first, false)) ImGui::SameLine(0, 4);
        const RoadStyle own = RoadStyle::of(p, hand());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::PushID(p.id.c_str());
        const bool pressed = ImGui::InvisibleButton("card", {width, height});
        ImGui::PopID();
        ui_mark("road.preset." + p.id);
        ImGui::SetItemTooltip("%s", p.name.c_str());
        const bool on = now == own;
        const ImVec2 to{at.x + width, at.y + height};
        d.AddRectFilled(at, to, ImGui::GetColorU32(on ? ImGuiCol_ButtonActive : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered : ImGuiCol_Button), 4);
        const float text = ImGui::GetTextLineHeight();
        draw_cross_section(d, {at.x + 4, at.y + 3}, {to.x - 4, to.y - text - 3}, own.lanes, false);
        ellipsis_text(at.x + 4, to.y - text - 1, to.x - 2, p.name.c_str());
        if (on) d.AddRect(at, to, IM_COL32(255, 190, 60, 255), 4.0f, 1.5f);
        if (pressed) {
            change_style("Change road", [&](RoadStyle& s) { s = own; });
            if (!styling_selection() && settings_.tool != RoadTool::Draw && settings_.tool != RoadTool::Upgrade &&
                settings_.tool != RoadTool::Roundabout) {
                set_tool(RoadTool::Draw); // to pick a road is to draw it
            }
        }
    }
    ImGui::EndChild();
}

void RoadTools::palette(Vec2 from, Vec2 size, float left) {
    if (settings_.advanced) {
        dock(from, size, left);
        return;
    }
    const bool uses = settings_.tool == RoadTool::Draw || settings_.tool == RoadTool::Upgrade ||
                      settings_.tool == RoadTool::Roundabout || styling_selection();
    if (!uses) return;
    const float side = ImGui::GetFrameHeight();
    const float width = std::min(size.x - left - 12, side * 40);
    if (width < side * 8 || size.y < side * 12) return;
    const ImGuiStyle& style = ImGui::GetStyle();
    // One row of buttons where they fit, else two.
    const float rows = width > side * 30 ? 1.0f : width > side * 16 ? 2.0f : 3.0f;
    const float height = side * 2.6f + style.ScrollbarSize + rows * (side + style.ItemSpacing.y) + 2 * style.WindowPadding.y + 4;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({from.x + left + (size.x - left - width) / 2, from.y + size.y - height - 8});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(32, 33, 36, 235));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6);
    ImGui::BeginChild("road_palette", {width, height}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    style_row(true);
    ImGui::Dummy({0, 1});
    cards();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::SetCursorScreenPos(back);
}

// --- The inspector -----------------------------------------------------------------------------

void RoadTools::cross_section_panel() {
    const RoadStyle now = style();
    const float width = ImGui::GetContentRegionAvail().x, height = ImGui::GetFrameHeight() * 4;
    const ImVec2 at = ImGui::GetCursorScreenPos(), to{at.x + width, at.y + height};
    ImGui::InvisibleButton("road.section", {width, height});
    ui_mark("road.section");
    ImDrawList& d = *ImGui::GetWindowDrawList();
    d.AddRectFilled(at, to, IM_COL32(24, 25, 28, 255), 4);
    draw_cross_section(d, {at.x + 4, at.y + 4}, {to.x - 4, to.y - 4}, now.lanes, true);
    text_line("%.2f m wide", total_width(now.lanes));
}

void RoadTools::road_name(const RoadSegment& s) {
    char name[96];
    std::snprintf(name, sizeof name, "%s", s.name.c_str());
    if (ImGui::InputTextWithHint(prop("Name"), "Street name", name, sizeof name)) {
        const std::uint32_t id = s.id;
        const std::string value = name;
        change("Road name", [&](RoadNetwork& r) { r.segment(id)->name = value; }, field_gesture());
    }
    ui_mark("road.name");
    const SegmentShape* shape = layout().shape(s.id);
    char length[32];
    std::snprintf(length, sizeof length, "%.1f m", shape ? shape->line.length() / kMetre : 0.0f);
    prop_text("Length", length);
}

void RoadTools::segment_panel() {
    const RoadStyle now = style();
    if (styling_selection()) {
        if (segments_.size() == 1) {
            road_name(*roads().segment(segments_.front()));
        } else {
            ImGui::TextDisabled("%zu roads selected", segments_.size());
        }
    }
    if (styling_selection()) {
        const auto pressed = button_row({{"Draw this", "Copy style", "road.pick"}, {"Remove", "Remove roads", "road.remove", true, true}});
        if (pressed == 0) {
            settings_.style = now;
            set_tool(RoadTool::Draw);
        } else if (pressed == 1) {
            remove_selected();
        }
    }
}

void RoadTools::junction_panel(const RoadNode& stored) {
    const RoadNode node = stored; // edits replace the network
    const Junction* found = layout().junction(node.id);
    if (!found) return;
    const Junction j = *found;
    const auto set = [&](const char* label, const std::function<void(RoadNode&)>& how, std::uint64_t gesture = 0) {
        change(label, [&](RoadNetwork& r) { how(*r.node(node.id)); }, gesture);
    };
    if (!j.real()) {
        if (j.arms.size() == 2 && wide_button("Remove node", "Join roads", "road.node.remove")) {
            change("Remove node", [&](RoadNetwork& r) { roads::remove_node(r, node.id); });
        }
        if (j.arms.size() == 1) gate_panel(node, nullptr);
        return;
    }
    static constexpr const char* kControls[] = {"Automatic", "No rule", "Right first",
                                                "Main road", "All-way stop", "Traffic lights"};
    for (int i = 0; i < static_cast<int>(JunctionControl::Count); ++i) {
        if (i) ImGui::SameLine(0, 1);
        const auto control = static_cast<JunctionControl>(i);
        if (road_button(("road.control." + std::to_string(i)).c_str(), icon_of(control), node.control == control, kControls[i], ImGui::GetFrameHeight() * 1.3f)) {
            set("Junction control", [&](RoadNode& n) { n.control = control; });
        }
    }
    if (node.control == JunctionControl::Auto) {
        ImGui::TextDisabled("Auto: %s", j.control == JunctionControl::Signals      ? "traffic lights"
                                        : j.control == JunctionControl::Priority   ? "a main road"
                                        : j.control == JunctionControl::RightHand  ? "right hand first"
                                        : j.control == JunctionControl::AllWayStop ? "all-way stop"
                                                                                   : "no rule");
    }
    const bool signals = j.control == JunctionControl::Signals;
    if (signals) {
        prop("Walk lights");
        if (road_button("road.walk", RoadIcon::WalkLight, j.walk_signals, "Walk lights")) {
            set("Walk lights", [&](RoadNode& n) { n.walk_signals = j.walk_signals ? model::Choice::Off : model::Choice::On; });
        }
    }
    ImGui::SeparatorText("Roads here");
    for (std::size_t a = 0; a < j.arms.size(); ++a) {
        const Arm& arm = j.arms[a];
        ImGui::PushID(static_cast<int>(a));
        const auto rule = [&](const char* label, const std::function<void(model::RoadApproach&)>& how, std::uint64_t gesture = 0) {
            change(label, [&](RoadNetwork& r) { how(approach(r, node.id, arm.segment)); }, gesture);
        };
        const model::RoadApproach* own = nullptr;
        for (const auto& x : node.approaches) {
            if (x.segment == arm.segment) own = &x;
        }
        const model::ApproachRule said = own ? own->rule : model::ApproachRule::Auto;
        const RoadSegment* segment = roads().segment(arm.segment);
        const std::string name = segment && !segment->name.empty() ? segment->name : compass(arm.angle);
        prop(name.c_str());
        if (!signals && arm.lanes_in > 0) {
            for (int i = 0; i < static_cast<int>(model::ApproachRule::Count); ++i) {
                static constexpr const char* kRules[] = {"Auto", "Main road", "Give way", "Stop"};
                const auto r = static_cast<model::ApproachRule>(i);
                const std::string mark = "road.rule." + std::to_string(a) + "." + std::to_string(i);
                if (road_button(mark.c_str(), icon_of(r), said == r, kRules[i])) rule("Right of way", [&](model::RoadApproach& x) { x.rule = r; });
                ImGui::SameLine(0, 1);
            }
        }
        if (road_button(("road.crossing." + std::to_string(a)).c_str(), RoadIcon::Crossing, arm.crossing, "Crossing")) {
            rule("Crossing", [&](model::RoadApproach& x) { x.crossing = arm.crossing ? model::Choice::Off : model::Choice::On; });
        }
        ImGui::PopID();
    }
}

void RoadTools::gate_panel(const RoadNode& stored, const editor::AssetIndex* assets) {
    const RoadNode node = stored;
    const auto set = [&](const char* label, const std::function<void(model::RoadGate&)>& how, std::uint64_t gesture = 0) {
        change(label, [&](RoadNetwork& r) { how(r.node(node.id)->gate); }, gesture);
    };
    prop("On");
    if (road_button("road.gate.on", RoadIcon::Gate, node.gate.on, "Map traffic")) {
        set("Road end", [&](model::RoadGate& g) { g.on = !g.on; });
    }
    if (!node.gate.on) return;
    float every = node.gate.interval, limit = node.gate.limit, people = node.gate.people_interval;
    if (ImGui::SliderFloat(prop("Vehicle every"), &every, 2, 120, "%.0f s", ImGuiSliderFlags_AlwaysClamp)) {
        set("Traffic interval", [&](model::RoadGate& g) { g.interval = every; }, field_gesture());
    }
    ui_mark("road.gate.interval");
    if (ImGui::SliderFloat(prop("At once"), &limit, 1, 50, "%.0f", ImGuiSliderFlags_AlwaysClamp)) {
        set("Traffic limit", [&](model::RoadGate& g) { g.limit = std::round(limit); }, field_gesture());
    }
    tip("Vehicle limit");
    if (ImGui::SliderFloat(prop("Person every"), &people, 2, 300, "%.0f s", ImGuiSliderFlags_AlwaysClamp)) {
        set("People interval", [&](model::RoadGate& g) { g.people_interval = people; }, field_gesture());
    }
    if (!assets) {
        ImGui::TextDisabled("Use Road ends");
        return;
    }
    struct List {
        std::vector<model::RoadSpawn> model::RoadGate::*list;
        const char *title, *folder, *mark;
    };
    for (const List& l : {List{&model::RoadGate::cars, "Cars", "prototypes/vehicles/", "road.gate.cars"},
                          List{&model::RoadGate::buses, "Buses", "prototypes/vehicles/", "road.gate.buses"},
                          List{&model::RoadGate::people, "People", "prototypes/persons/", "road.gate.people"}}) {
        const auto& list = node.gate.*(l.list);
        ImGui::PushID(l.title);
        if (prototype_group(l.title, l.mark)) {
            filter_[0] = 0;
            ImGui::OpenPopup("add");
        }
        if (list.empty()) ImGui::TextDisabled("None");
        for (std::size_t i = 0; i < list.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const std::string& path = list[i].prototype;
            const auto slash = path.find_last_of('/');
            float weight = list[i].weight;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4);
            if (ImGui::DragFloat("##weight", &weight, 0.05f, 0, 100, "x%.1f", ImGuiSliderFlags_AlwaysClamp)) {
                set("Traffic mix", [&](model::RoadGate& g) { (g.*(l.list))[i].weight = weight; }, field_gesture());
            }
            ImGui::SetItemTooltip("Frequency");
            ImGui::SameLine();
            ImGui::TextUnformatted(path.c_str() + (slash == std::string::npos ? 0 : slash + 1));
            ImGui::SetItemTooltip("%s", path.c_str());
            const bool gone = remove_button("Remove");
            ImGui::PopID();
            if (gone) {
                set("Traffic mix", [&](model::RoadGate& g) {
                    auto& all = g.*(l.list);
                    all.erase(all.begin() + static_cast<std::ptrdiff_t>(i));
                });
                break;
            }
        }
        if (ImGui::BeginPopup("add")) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18);
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::InputTextWithHint("##find", "Search", filter_, sizeof filter_);
            ImGui::BeginChild("list", {ImGui::GetFontSize() * 26, ImGui::GetFontSize() * 18});
            for (const auto& asset : assets->assets()) {
                if (asset.kind != model::AssetKind::Prototype || !contains(asset.path, l.folder) || !contains(asset.path, filter_)) continue;
                if (ImGui::Selectable(asset.path.c_str(), false, ImGuiSelectableFlags_NoAutoClosePopups)) {
                    set("Traffic mix", [&](model::RoadGate& g) { (g.*(l.list)).push_back({asset.path, 1}); });
                }
            }
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    const auto ends = std::count_if(roads().nodes.begin(), roads().nodes.end(), [](const RoadNode& n) { return n.gate.on; });
    ImGui::BeginDisabled(ends < 2);
    if (wide_button("Use at all ends", "Copy everywhere", "road.gate.all")) {
        change("Traffic everywhere", [&](RoadNetwork& r) {
            for (RoadNode& n : r.nodes) {
                if (n.gate.on) n.gate = node.gate;
            }
        });
    }
    ImGui::EndDisabled();
}

void RoadTools::convert_streets() {
    std::vector<std::uint32_t> used;
    const RoadNetwork made = roads::from_streets(view_.document()->map(), &used);
    if (made.segments.empty()) {
        log_.add("No streets to convert");
        return;
    }
    edit_.history().begin("Convert streets");
    change("Convert streets", [&](RoadNetwork& r) {
        std::uint32_t by = roads::next_id(r); // ids of its own
        std::uint32_t least = ~std::uint32_t{0};
        for (const auto& n : made.nodes) least = std::min(least, n.id);
        for (const auto& s : made.segments) least = std::min(least, s.id);
        by -= std::min(by, least);
        for (RoadNode n : made.nodes) {
            n.id += by;
            for (auto& a : n.approaches) a.segment += by;
            r.nodes.push_back(std::move(n));
        }
        for (RoadSegment s : made.segments) {
            s.id += by, s.a += by, s.b += by;
            r.segments.push_back(std::move(s));
        }
    });
    auto& document = *view_.document();
    document.selection().clear();
    std::vector<editor::ElementId> ids;
    for (const auto& e : document.elements()) {
        if (!e.removed && e.layer == editor::MapLayer::Streets && std::find(used.begin(), used.end(), e.legacy_id) != used.end()) ids.push_back(e.id);
    }
    document.selection().add_all(ids);
    edit_.remove_selected();
    edit_.history().end();
    view_.sync();
    document.selection().clear();
    log_.add(std::to_string(ids.size()) + " streets converted to roads");
}

void RoadTools::map_panel() {
    if (section("Map", settings_.advanced, "road.map")) {
        prop("Left hand");
        if (road_button("road.lefthand", RoadIcon::LeftHand, roads().left_hand, "Left-hand traffic")) {
            const bool on = !roads().left_hand;
            change(on ? "Left-hand traffic" : "Right-hand traffic", [&](RoadNetwork& r) { roads::set_left_hand(r, on); });
            mirror(settings_.style.lanes);
            mirror(settings_.other_style.lanes);
        }
        ImGui::SliderFloat(prop("Preview traffic"), &settings_.density, 0, 60, "%.0f / km", ImGuiSliderFlags_AlwaysClamp);
        ui_mark("road.density");
        tip("Traffic density");
        if (settings_.advanced && view_.document()->count(editor::MapLayer::Streets) > 0 &&
            wide_button("Convert streets", "Convert streets", "road.convert")) {
            convert_streets();
        }
    }
}

void RoadTools::problems_panel() {
    const auto& problems = layout().problems;
    if (problems.empty()) return;
    char title[48];
    std::snprintf(title, sizeof title, "Problems (%zu)###road_problems", problems.size());
    if (!section(title, true, "road.problems")) return;
    for (std::size_t i = 0; i < problems.size() && i < 50; ++i) {
        const Problem p = problems[i];
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::Selectable(p.text.c_str());
        ImGui::SetItemTooltip("Show");
        ImGui::PopID();
        if (pressed) {
            set_tool(RoadTool::Edit);
            p.segment ? select_segment(p.segment, false) : select_node(p.node);
            run(Action::FrameSelection);
            break;
        }
    }
}

void RoadTools::panel(const editor::AssetIndex* assets) {
    const RoadTool tool = settings_.tool;
    if (settings_.advanced) {
        advanced_panel(assets);
        problems_panel();
        map_panel();
        return;
    }
    const RoadNode* node = roads().node(node_);
    const bool styled = tool == RoadTool::Draw || tool == RoadTool::Upgrade || tool == RoadTool::Roundabout || styling_selection();
    if (styled) {
        ImGui::SeparatorText(styling_selection() ? (segments_.size() > 1 ? "Roads" : "Road") : "New road");
        cross_section_panel();
        segment_panel();
    } else if (tool == RoadTool::Gate) {
        ImGui::SeparatorText("Traffic");
        if (node) gate_panel(*node, assets);
        else ImGui::TextDisabled("Pick a road end");
    } else if (tool == RoadTool::Bulldoze) {
        ImGui::TextDisabled("Nothing selected");
    } else if (node) {
        const Junction* j = layout().junction(node->id);
        ImGui::SeparatorText(j && j->real() ? "Junction" : "Node");
        junction_panel(*node);
    } else {
        ImGui::TextDisabled(tool == RoadTool::Edit ? "Nothing selected" : "Pick a junction");
    }
    problems_panel();
    map_panel();
}

} // namespace oe::editor_app

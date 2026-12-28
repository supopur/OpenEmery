// The advanced road mode: roads that are already painted on the ground's picture are traced as plain lanes,
// links and rules (docs/editor.md "Roads", D-173). No presets and no surfaces: a dock of tables below the picture and
// lines over it. Lanes carry the same numbers and junction roads the same letters in both.
#include "road_tools.hpp"

#include "road_icons.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/roads/expand.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace oe::editor_app {

using namespace roads;
using model::ApproachRule;
using model::JunctionControl;
using model::RoadLane;
using model::RoadNetwork;
using model::RoadNode;
using model::RoadSegment;
using model::RoadSignKind;

namespace {

constexpr ImU32 kPicked = IM_COL32(255, 190, 60, 255);
constexpr ImGuiTableFlags kTable =
    ImGuiTableFlags_BordersInner | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_SizingFixedFit |
    ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_NoSavedSettings;
constexpr const char* kLines = "Auto\0None\0Dashed\0Solid\0Double solid\0Solid, dashed\0Dashed, solid\0";
constexpr const char* kSurfaces = "Asphalt\0Dark asphalt\0Concrete\0Cobbles\0Gravel\0Dirt\0Invisible\0";
constexpr const char* kSigns = "Speed limit\0Limit ends\0No overtaking\0Overtaking allowed\0No entry\0";

std::string letter(std::size_t arm) { return std::string(1, static_cast<char>('A' + arm % 26)); }
std::string lane_label(std::size_t arm, std::uint32_t strip) { return letter(arm) + std::to_string(strip + 1); }

// A named field in a row that wraps; the item follows.
void field(const char* label, float width, bool first = false) {
    const float text = ImGui::CalcTextSize(label).x + ImGui::GetStyle().ItemInnerSpacing.x;
    if (!first) same_line_if_fits(text + width);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::SetNextItemWidth(width);
}

void next_button() { same_line_if_fits(ImGui::GetFrameHeight()); }

// The size of a table that shows all rows; `width`: of its columns, which scroll sideways if they do not fit.
ImVec2 table_size(int rows, float width, float room) {
    const float row = ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().CellPadding.y;
    return {0, std::min(static_cast<float>(rows) * row + (width > ImGui::GetContentRegionAvail().x ? ImGui::GetStyle().ScrollbarSize : 0) + 4, room)};
}

} // namespace

RoadStyle RoadTools::traced() const {
    RoadStyle style;
    const auto way = static_cast<std::int8_t>(hand());
    style.lanes.resize(2);
    style.lanes[0].direction = static_cast<std::int8_t>(-way);
    style.lanes[1].direction = way;
    style.surface = model::RoadSurface::Hidden; // the ground's picture has it
    return style;
}

void RoadTools::set_advanced(bool on) {
    if (settings_.advanced == on) return;
    settings_.advanced = on;
    std::swap(settings_.style, settings_.other_style); // each mode draws its own kind of road
    if (settings_.style.lanes.empty()) {
        settings_.style = on ? traced() : RoadStyle::of(presets().front().presets.front(), hand());
    }
    strip_ = -1;
    if (on) {
        if (settings_.shape == RoadShapeMode::Straight) settings_.shape = RoadShapeMode::Pen; // a spline
        if (settings_.tool == RoadTool::Upgrade) set_tool(RoadTool::Draw);
    } else {
        if (settings_.tool == RoadTool::Links || settings_.tool == RoadTool::Lane || settings_.tool == RoadTool::Sign) set_tool(RoadTool::Edit);
        if (settings_.shape == RoadShapeMode::Pen) settings_.shape = RoadShapeMode::Straight;
    }
    start_.reset(), corner_.reset(), stroke_.reset();
}

// --- The dock ----------------------------------------------------------------------------------

void RoadTools::dock(Vec2 from, Vec2 size, float left) {
    const RoadTool tool = settings_.tool;
    const RoadNode* node = roads().node(node_);
    const bool lanes = tool == RoadTool::Draw || tool == RoadTool::Roundabout || styling_selection();
    if (!lanes && tool != RoadTool::Sign &&
        !(node && (tool == RoadTool::Edit || tool == RoadTool::Junction || tool == RoadTool::Links))) {
        return;
    }
    const float side = ImGui::GetFrameHeight();
    // As wide as what is in it: the rest of the picture stays free to click in.
    float wide = 22;
    if (lanes) wide = std::max(styling_selection() ? 38.0f : 32.0f, (static_cast<float>(style().lanes.size()) + 2) * 5.4f);
    else if (tool == RoadTool::Edit) wide = 38;
    else if (tool == RoadTool::Junction) wide = 33;
    else if (tool == RoadTool::Links) wide = std::max(16.0f, link_width_ / side);
    const float width = std::min(size.x - left - 8, wide * side + 2 * ImGui::GetStyle().WindowPadding.x);
    if (width < side * 8 || size.y < side * 12) return;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    const float height = std::clamp(dock_height_, side * 2, size.y * 0.55f);
    ImGui::SetCursorScreenPos({from.x + left, from.y + size.y - height - 8});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(24, 25, 28, 245));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(52, 54, 60, 255)); // else an empty box is not seen
    ImGui::BeginChild("road_dock", {width, height}, ImGuiChildFlags_AlwaysUseWindowPadding);
    dock_room_ = size.y * 0.55f - 4 * side;
    if (tool != RoadTool::Edit || lanes) {
        if (road_button("road.dock.fold", dock_folded_ ? RoadIcon::Up : RoadIcon::Down, false, dock_folded_ ? "Unfold" : "Fold")) {
            dock_folded_ = !dock_folded_;
        }
        ImGui::SameLine();
    }
    if (lanes) {
        lane_table();
    } else if (tool == RoadTool::Sign) {
        sign_table();
    } else if (tool == RoadTool::Edit) {
        node_fields(*node);
    } else if (tool == RoadTool::Junction) {
        approach_table(*node);
    } else {
        link_table(*node);
    }
    // As high as what is in it, from the next frame on.
    dock_height_ = ImGui::GetCursorPosY() + ImGui::GetScrollY() + ImGui::GetStyle().WindowPadding.y;
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::SetCursorScreenPos(back);
}

// One column for each lane, as they lie from the left to the right along the road.
void RoadTools::lane_table() {
    const RoadStyle now = style();
    const float side = ImGui::GetFrameHeight();
    const bool placed = styling_selection();
    const auto arrange = [&](const char* label, const std::function<void(Lanes&)>& how) {
        change_style(label, [&](RoadStyle& s) { how(s.lanes); });
    };
    ImGui::AlignTextToFramePadding();
    if (!placed) {
        ImGui::TextUnformatted("New road");
    } else if (segments_.size() == 1) {
        ImGui::Text("Road %u", segments_.front());
    } else {
        ImGui::Text("%zu roads", segments_.size());
    }
    float speed = now.speed;
    field("Speed", 4 * side);
    if (ImGui::DragFloat("##speed", &speed, 1, 5, 200, "%.0f km/h", ImGuiSliderFlags_AlwaysClamp)) {
        change_style("Speed", [&](RoadStyle& s) { s.speed = speed; }, field_gesture());
    }
    ui_mark("road.speed.field");
    int overtaking = static_cast<int>(now.overtaking);
    field("Overtaking", 5 * side);
    if (ImGui::Combo("##overtaking", &overtaking, "Auto\0Allowed\0Forbidden\0")) {
        change_style("Overtaking", [&](RoadStyle& s) { s.overtaking = static_cast<model::Choice>(overtaking); });
    }
    ui_mark("road.overtaking");
    int surface = static_cast<int>(now.surface);
    field("Surface", 6 * side);
    if (ImGui::Combo("##surface", &surface, kSurfaces)) {
        change_style("Surface", [&](RoadStyle& s) { s.surface = static_cast<model::RoadSurface>(surface); });
    }
    ui_mark("road.surface.field");
    const bool room = now.lanes.size() < kMaxLanes;
    next_button();
    if (road_button("road.turn", RoadIcon::Reverse, false, "Turn round")) {
        arrange("Turn road", [](Lanes& l) { roads::reverse(l); });
        strip_ = -1;
    }
    if (placed) {
        ImGui::SameLine(0, 1);
        if (road_button("road.pick", RoadIcon::Pick, false, "Draw this")) {
            settings_.style = now;
            style_set_ = true;
            set_tool(RoadTool::Draw);
            return;
        }
        ImGui::SameLine(0, 1);
        if (road_button("road.smooth", RoadIcon::Smooth, false, "Smooth")) {
            change("Smooth roads", [&](RoadNetwork& r) {
                for (const std::uint32_t id : segments_) {
                    const RoadSegment s = *r.segment(id);
                    roads::smooth_node(r, s.a);
                    roads::smooth_node(r, s.b);
                }
            });
        }
        ImGui::SameLine(0, 1);
        if (road_button("road.remove", RoadIcon::Delete, false, "Remove")) {
            remove_selected();
            return;
        }
    }

    const Lanes& lanes = now.lanes;
    const int columns = static_cast<int>(lanes.size()) + 2; // the names, the lanes, and a new one
    if (dock_folded_ || !ImGui::BeginTable("lanes", columns, kTable, table_size(7, static_cast<float>(columns) * 5.4f * side, dock_room_))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 3 * side);
    for (int i = 2; i < columns; ++i) ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 5 * side);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 1.2f * side);
    // `cell` may change the road: what is shown stays the copy until the next frame.
    const auto row = [&](const char* name, const std::function<void(std::size_t, const RoadLane&)>& cell) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", name);
        const bool top = ImGui::TableGetRowIndex() == 0;
        if (top) {
            ImGui::SameLine(1.9f * side);
            if (road_button("road.lane.addleft", RoadIcon::Plus, false, "Add left", 0, room)) {
                arrange("Add lane", [](Lanes& l) { l.insert(l.begin(), RoadLane(l.front())); });
                strip_ = 0;
            }
        }
        for (std::size_t i = 0; i < lanes.size(); ++i) {
            ImGui::TableNextColumn();
            if (strip_ == static_cast<int>(i)) {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(255, 190, 60, 40));
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::PushID(name);
            cell(i, lanes[i]);
            ImGui::PopID();
            ImGui::PopID();
        }
        ImGui::TableNextColumn();
        if (top && road_button("road.lane.addright", RoadIcon::Plus, false, "Add right", 0, room)) {
            arrange("Add lane", [](Lanes& l) { l.push_back(RoadLane(l.back())); });
            strip_ = static_cast<int>(lanes.size());
        }
    };
    const auto set = [&](const char* label, std::size_t i, const std::function<void(RoadLane&)>& how,
                         std::uint64_t gesture = 0) {
        change_style(label, [&](RoadStyle& s) {
            if (i < s.lanes.size()) how(s.lanes[i]);
        }, gesture);
    };
    const auto mark = [](const char* name, std::size_t i) { return std::string("road.lane.") + name + "." + std::to_string(i); };

    row("Lane", [&](std::size_t i, const RoadLane&) {
        const bool on = strip_ == static_cast<int>(i);
        if (ImGui::Selectable(std::to_string(i + 1).c_str(), on, 0, {2 * side, 0})) strip_ = on ? -1 : static_cast<int>(i);
        ui_mark(mark("pick", i));
        const auto at = static_cast<std::ptrdiff_t>(i);
        const auto driven = std::count_if(lanes.begin(), lanes.end(), [](const RoadLane& l) { return is_driven(l.kind); });
        ImGui::SameLine(0, 1);
        if (road_button(mark("copy", i).c_str(), RoadIcon::Copy, false, "Duplicate", 0, room)) {
            arrange("Add lane", [&](Lanes& l) {
                if (i < l.size()) l.insert(l.begin() + at, RoadLane(l[i]));
            });
        }
        ImGui::SameLine(0, 1);
        if (road_button(mark("remove", i).c_str(), RoadIcon::Delete, false, "Remove", 0,
                        lanes.size() > 1 && (driven > 1 || !is_driven(lanes[i].kind)))) {
            arrange("Remove lane", [&](Lanes& l) {
                if (i < l.size() && l.size() > 1) l.erase(l.begin() + at);
            });
            strip_ = -1;
        }
    });
    row("Type", [&](std::size_t i, const RoadLane& lane) {
        ImGui::SetNextItemWidth(-1);
        if (ImGui::BeginCombo("##type", lane_name(lane.kind))) {
            for (int k = 0; k < static_cast<int>(LaneKind::Count); ++k) {
                const auto kind = static_cast<LaneKind>(k);
                if (ImGui::Selectable(lane_name(kind), kind == lane.kind) && kind != lane.kind) {
                    const auto way = static_cast<std::int8_t>(i >= divider(lanes, hand()) ? hand() : -hand());
                    set("Lane type", i, [&](RoadLane& l) {
                        if (!has_direction(kind)) l.direction = 0, l.turns = 0;
                        else if (!l.direction) l.direction = way;
                        if (!is_driven(kind) || !is_driven(l.kind)) l.width = usual_width(kind);
                        l.kind = kind;
                    });
                }
            }
            ImGui::EndCombo();
        }
        ui_mark(mark("type", i));
    });
    row("Width", [&](std::size_t i, const RoadLane& lane) {
        float width = lane.width;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragFloat("##width", &width, 0.01f, kMinLaneWidth, kMaxLaneWidth, "%.2f m", ImGuiSliderFlags_AlwaysClamp)) {
            set("Lane width", i, [&](RoadLane& l) { l.width = width; }, field_gesture());
        }
        ui_mark(mark("width", i));
    });
    row("Way", [&](std::size_t i, const RoadLane& lane) {
        if (!has_direction(lane.kind)) return;
        if (road_button(mark("on", i).c_str(), RoadIcon::Up, lane.direction > 0, "Ahead")) {
            set("Lane direction", i, [](RoadLane& l) { l.direction = 1; });
        }
        ImGui::SameLine(0, 1);
        if (road_button(mark("back", i).c_str(), RoadIcon::Down, lane.direction < 0, "Back")) {
            set("Lane direction", i, [](RoadLane& l) { l.direction = -1; });
        }
    });
    row("Turns", [&](std::size_t i, const RoadLane& lane) {
        if (!is_driven(lane.kind)) return;
        struct Turn {
            int bit;
            RoadIcon icon;
            const char *mark, *tip;
        };
        for (const Turn& t : {Turn{model::kTurnLeft, RoadIcon::Left, "left", "Left"},
                              Turn{model::kTurnStraight, RoadIcon::Ahead, "ahead", "Straight on"},
                              Turn{model::kTurnRight, RoadIcon::Right, "right", "Right"}}) {
            if (road_button(mark(t.mark, i).c_str(), t.icon, (lane.turns & t.bit) != 0, t.tip)) {
                set("Lane turns", i, [&](RoadLane& l) { l.turns = static_cast<std::uint8_t>(l.turns ^ t.bit); });
            }
            ImGui::SameLine(0, 1);
        }
        if (!lane.turns) ImGui::TextDisabled("Auto");
        else ImGui::NewLine();
    });
    row("Right line", [&](std::size_t i, const RoadLane& lane) {
        if (i + 1 >= lanes.size()) return;
        int line = static_cast<int>(lane.line);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##line", &line, kLines)) {
            set("Road marking", i, [&](RoadLane& l) { l.line = static_cast<LaneLine>(line); });
        }
        ui_mark(mark("line", i));
    });
    row("Order", [&](std::size_t i, const RoadLane&) {
        const auto move = [&](std::size_t to) {
            arrange("Move lane", [&](Lanes& l) {
                if (i < l.size() && to < l.size()) std::swap(l[i], l[to]);
            });
            strip_ = static_cast<int>(to);
        };
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##left", ImGuiDir_Left)) move(i - 1);
        ImGui::EndDisabled();
        ui_mark(mark("moveleft", i));
        tip("Move left");
        ImGui::SameLine(0, 1);
        ImGui::BeginDisabled(i + 1 >= lanes.size());
        if (ImGui::ArrowButton("##right", ImGuiDir_Right)) move(i + 1);
        ImGui::EndDisabled();
        ui_mark(mark("moveright", i));
        tip("Move right");
    });
    ImGui::EndTable();
}

void RoadTools::node_fields(const RoadNode& stored) {
    const RoadNode node = stored; // edits replace the network
    const float side = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Node %u", node.id);
    const Vec2 at = node.position * (1 / kMetre);
    float x = at.x, y = at.y, lift = node.lift, corner = node.corner;
    const auto set = [&](const char* label, const std::function<void(RoadNetwork&)>& how) { change(label, how, field_gesture()); };
    field("X", 5 * side);
    if (ImGui::DragFloat("##x", &x, 0.05f, 0, 0, "%.2f m")) {
        set("Move node", [&](RoadNetwork& r) { roads::move_node(r, node.id, Vec2{x, at.y} * kMetre); });
    }
    ui_mark("road.node.x");
    field("Y", 5 * side);
    if (ImGui::DragFloat("##y", &y, 0.05f, 0, 0, "%.2f m")) {
        set("Move node", [&](RoadNetwork& r) { roads::move_node(r, node.id, Vec2{at.x, y} * kMetre); });
    }
    ui_mark("road.node.y");
    field("Height", 4 * side);
    if (ImGui::DragFloat("##height", &lift, 0.05f, 0, 40, "%.2f m", ImGuiSliderFlags_AlwaysClamp)) {
        set("Node height", [&](RoadNetwork& r) { r.node(node.id)->lift = lift; });
    }
    ui_mark("road.node.height");
    const Junction* j = layout().junction(node.id);
    if (j && j->real()) {
        field("Corners", 4 * side);
        if (ImGui::DragFloat("##corner", &corner, 0.1f, 0, 30, corner == 0 ? "Auto" : "%.1f m", ImGuiSliderFlags_AlwaysClamp)) {
            set("Corner radius", [&](RoadNetwork& r) { r.node(node.id)->corner = corner; });
        }
        ui_mark("road.corner");
    }
    next_button();
    if (segments_at(roads(), node.id).size() == 1) {
        if (road_button("road.node.continue", RoadIcon::Draw, false, "Continue")) {
            continue_from(node.id);
            return;
        }
        ImGui::SameLine(0, 1);
    }
    if (segments_at(roads(), node.id).size() == 2) {
        if (road_button("road.node.smooth", RoadIcon::Smooth, false, "Smooth")) {
            change("Smooth node", [&](RoadNetwork& r) { roads::smooth_node(r, node.id); });
        }
        ImGui::SameLine(0, 1);
        if (road_button("road.node.corner", RoadIcon::Straight, false, "Corner")) {
            change("Corner", [&](RoadNetwork& r) { roads::corner_node(r, node.id); });
        }
        ImGui::SameLine(0, 1);
    }
    if (road_button("road.node.remove", RoadIcon::Delete, false, "Remove node")) remove_selected();
}

// One row for each road that meets here.
void RoadTools::approach_table(const RoadNode& stored) {
    const RoadNode node = stored;
    const Junction* found = layout().junction(node.id);
    if (!found) return;
    const Junction j = *found;
    const float side = ImGui::GetFrameHeight();
    const auto set = [&](const char* label, const std::function<void(RoadNode&)>& how, std::uint64_t gesture = 0) {
        change(label, [&](RoadNetwork& r) { how(*r.node(node.id)); }, gesture);
    };
    static constexpr const char* kControls[] = {"Auto", "No rule", "Right first", "Main road", "All-way stop", "Traffic lights"};
    const bool signals = j.control == JunctionControl::Signals;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Junction %u", node.id);
    std::string shown = kControls[static_cast<std::size_t>(node.control)];
    if (node.control == JunctionControl::Auto) shown += std::string(": ") + kControls[static_cast<std::size_t>(j.control)];
    field("Rule", 8 * side);
    if (ImGui::BeginCombo("##control", shown.c_str())) {
        for (int i = 0; i < static_cast<int>(JunctionControl::Count); ++i) {
            const auto control = static_cast<JunctionControl>(i);
            if (ImGui::Selectable(kControls[i], control == node.control)) {
                set("Junction control", [&](RoadNode& n) { n.control = control; });
            }
            ui_mark("road.control." + std::to_string(i));
        }
        ImGui::EndCombo();
    }
    ui_mark("road.control");
    if (signals) {
        bool walk = j.walk_signals;
        field("Walk lights", side);
        if (ImGui::Checkbox("##walk", &walk)) {
            set("Walk lights", [&](RoadNode& n) { n.walk_signals = walk ? model::Choice::On : model::Choice::Off; });
        }
        ui_mark("road.walk");
    }
    next_button();
    if (road_button("road.links", RoadIcon::Links, false, "Lane links")) {
        const std::uint32_t id = node.id;
        set_tool(RoadTool::Links);
        node_ = id;
        return;
    }
    ImGui::SameLine(0, 1);
    if (road_button("road.node.reset", RoadIcon::Reset, false, "Reset rules", 0,
                    node.control != JunctionControl::Auto || node.walk_signals != model::Choice::Auto || !node.approaches.empty())) {
        set("Reset rules", [](RoadNode& n) {
            n.control = JunctionControl::Auto;
            n.walk_signals = model::Choice::Auto;
            n.approaches.clear();
        });
    }
    if (dock_folded_ || !ImGui::BeginTable("approaches", signals ? 6 : 4, kTable, table_size(static_cast<int>(j.arms.size()) + 1, 32 * side, dock_room_))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn("Road", 0, 7 * side);
    ImGui::TableSetupColumn("In / out", 0, 3 * side);
    if (!signals) ImGui::TableSetupColumn("Right of way", 0, 6 * side);
    ImGui::TableSetupColumn("Crossing", 0, 3 * side);
    if (signals) {
        ImGui::TableSetupColumn("Phase", 0, 3 * side);
        ImGui::TableSetupColumn("Green", 0, 4 * side);
        ImGui::TableSetupColumn("Lamp", 0, 9 * side);
    }
    ImGui::TableHeadersRow();
    for (std::size_t a = 0; a < j.arms.size(); ++a) {
        const Arm& arm = j.arms[a];
        const std::string at = "." + std::to_string(a);
        const auto rule = [&](const char* label, const std::function<void(model::RoadApproach&)>& how, std::uint64_t gesture = 0) {
            change(label, [&](RoadNetwork& r) { how(approach(r, node.id, arm.segment)); }, gesture);
        };
        const auto own = std::find_if(node.approaches.begin(), node.approaches.end(),
                                      [&](const auto& x) { return x.segment == arm.segment; });
        ImGui::PushID(static_cast<int>(a));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const RoadSegment* segment = roads().segment(arm.segment);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%s  %s", letter(a).c_str(), segment && !segment->name.empty() ? segment->name.c_str() : ("Road " + std::to_string(arm.segment)).c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%d / %d", arm.lanes_in, arm.lanes_out);
        if (!signals) {
            ImGui::TableNextColumn();
            if (arm.lanes_in > 0) {
                int said = own == node.approaches.end() ? 0 : static_cast<int>(own->rule);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::Combo("##rule", &said, "Auto\0Main road\0Give way\0Stop\0")) {
                    rule("Right of way", [&](model::RoadApproach& x) { x.rule = static_cast<ApproachRule>(said); });
                }
                ui_mark("road.rule" + at);
            }
        }
        ImGui::TableNextColumn();
        bool crossing = arm.crossing;
        if (ImGui::Checkbox("##crossing", &crossing)) {
            rule("Crossing", [&](model::RoadApproach& x) { x.crossing = crossing ? model::Choice::On : model::Choice::Off; });
        }
        ui_mark("road.crossing" + at);
        if (signals) {
            ImGui::TableNextColumn();
            if (arm.lanes_in > 0) {
                int phase = arm.phase + 1;
                ImGui::SetNextItemWidth(-1);
                if (ImGui::DragInt("##phase", &phase, 0.05f, 1, 8, "%d", ImGuiSliderFlags_AlwaysClamp)) {
                    rule("Signal phase", [&](model::RoadApproach& x) { x.phase = static_cast<std::int8_t>(phase - 1); }, field_gesture());
                }
                ui_mark("road.phase" + at);
            }
            ImGui::TableNextColumn();
            if (arm.lanes_in > 0) {
                float green = arm.green;
                ImGui::SetNextItemWidth(-1);
                if (ImGui::DragFloat("##green", &green, 0.2f, 3, 120, "%.0f s", ImGuiSliderFlags_AlwaysClamp)) {
                    rule("Green time", [&](model::RoadApproach& x) { x.green = green; }, field_gesture());
                }
                ui_mark("road.green" + at);
            }
            ImGui::TableNextColumn();
            if (arm.lanes_in > 0) {
                const std::string lamp = lamp_name(node.id, a, arm.green);
                if (road_button(("road.lamp" + at).c_str(), RoadIcon::Copy, false, "Copy name")) ImGui::SetClipboardText(lamp.c_str());
                ImGui::SameLine(0, 4);
                ImGui::TextUnformatted(lamp.c_str());
            }
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}

// Lanes in down the side, lanes out along the top.
void RoadTools::link_table(const RoadNode& stored) {
    const RoadNode node = stored;
    const auto found = layout().junction_of.find(node.id);
    if (found == layout().junction_of.end()) return;
    struct End {
        std::uint32_t run, arm, segment, strip;
    };
    std::vector<End> in, out;
    for (std::uint32_t i = 0; i < layout().lanes.size(); ++i) {
        const LaneRun& l = layout().lanes[i];
        if (!l.segment) continue;
        if (l.to_junction == found->second) in.push_back({i, l.arm_to, l.segment, l.strip});
        if (l.from_junction == found->second) out.push_back({i, l.arm_from, l.segment, l.strip});
    }
    const auto order = [](const End& a, const End& b) { return a.arm != b.arm ? a.arm < b.arm : a.strip < b.strip; };
    std::sort(in.begin(), in.end(), order), std::sort(out.begin(), out.end(), order);
    const float side = ImGui::GetFrameHeight();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Junction %u", node.id);
    next_button();
    if (road_button("road.rules", RoadIcon::Junction, false, "Rules")) {
        const std::uint32_t id = node.id;
        set_tool(RoadTool::Junction);
        node_ = id;
        return;
    }
    ImGui::SameLine(0, 1);
    if (road_button("road.links.reset", RoadIcon::Reset, false, "Reset links", 0, !node.links.empty())) {
        change("Reset links", [&](RoadNetwork& r) { std::erase_if(r.node(node.id)->links, [&](const model::RoadLink& l) { return !roads::holds_a_lane(r, l, node.id); }); });
        return;
    }
    if (in.empty() || out.empty()) return;
    // The ways as they are: a click changes the network and with it the layout.
    std::vector<std::vector<bool>> on(in.size(), std::vector<bool>(out.size()));
    for (std::size_t r = 0; r < in.size(); ++r) {
        for (const LaneRun& way : layout().lanes) {
            if (way.segment || way.from != in[r].run || way.from_junction != found->second) continue;
            for (std::size_t c = 0; c < out.size(); ++c) {
                if (way.to == out[c].run) on[r][c] = true;
            }
        }
    }
    const int columns = static_cast<int>(std::min<std::size_t>(out.size(), 60)) + 2;
    link_width_ = static_cast<float>(columns + 2) * 1.9f * side;
    if (dock_folded_ || !ImGui::BeginTable("links", columns, kTable, table_size(static_cast<int>(in.size()) + 1, link_width_, dock_room_))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn("In \\ out", 0, 3 * side);
    for (int c = 0; c + 2 < columns; ++c) {
        const End& e = out[static_cast<std::size_t>(c)];
        ImGui::TableSetupColumn(lane_label(e.arm, e.strip).c_str(), 0, 1.4f * side);
    }
    ImGui::TableSetupColumn("Auto", 0, 1.6f * side);
    ImGui::TableHeadersRow();
    std::optional<std::pair<std::size_t, std::size_t>> pressed;
    std::optional<std::size_t> automatic;
    for (std::size_t r = 0; r < in.size(); ++r) {
        const std::pair at{in[r].segment, in[r].strip};
        const bool mine = std::any_of(node.links.begin(), node.links.end(),
                                      [&](const model::RoadLink& l) { return l.from == at.first && l.from_lane == at.second; });
        ImGui::PushID(static_cast<int>(r));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        const bool chosen = link_from_ == at;
        if (chosen) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(255, 190, 60, 40));
        if (mine) ImGui::PushStyleColor(ImGuiCol_Text, kPicked);
        if (ImGui::Selectable(lane_label(in[r].arm, in[r].strip).c_str(), chosen)) {
            link_from_ = chosen ? std::nullopt : std::optional(at);
        }
        if (mine) ImGui::PopStyleColor();
        ui_mark("road.link.in." + std::to_string(r));
        for (std::size_t c = 0; c + 2 < static_cast<std::size_t>(columns); ++c) {
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(c));
            bool linked = on[r][c];
            if (ImGui::Checkbox("##link", &linked)) pressed = {r, c};
            ImGui::PopID();
            ui_mark("road.link." + std::to_string(r) + "." + std::to_string(c));
        }
        ImGui::TableNextColumn();
        if (road_button(("road.link.auto." + std::to_string(r)).c_str(), RoadIcon::Auto, !mine, "Automatic", 0, mine)) automatic = r;
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (pressed) {
        const End &from = in[pressed->first], &to = out[pressed->second];
        toggle_link({from.segment, from.strip}, to.segment, to.strip);
    } else if (automatic) {
        const End from = in[*automatic];
        change("Automatic lane", [&](RoadNetwork& r) {
            std::erase_if(r.node(node.id)->links,
                          [&](const model::RoadLink& l) { return l.from == from.segment && l.from_lane == from.strip; });
        });
    }
}

// The rules along a road; a click at the roadside adds one of the kind in the first row.
void RoadTools::sign_table() {
    const float side = ImGui::GetFrameHeight();
    int next = static_cast<int>(settings_.sign.kind);
    ImGui::AlignTextToFramePadding();
    field("Next", 7 * side, true);
    if (ImGui::Combo("##next", &next, kSigns)) settings_.sign.kind = static_cast<RoadSignKind>(next);
    ui_mark("road.sign.next");
    if (settings_.sign.kind == RoadSignKind::Speed) {
        field("Limit", 4 * side);
        ImGui::DragFloat("##limit", &settings_.sign.value, 1, 5, 200, "%.0f km/h", ImGuiSliderFlags_AlwaysClamp);
        ui_mark("road.sign.limit");
    }
    const RoadSegment* found = sign_ ? roads().segment(sign_->first) : nullptr;
    if (!found) return;
    const RoadSegment segment = *found; // edits replace the network
    const SegmentShape* shape = layout().shape(segment.id);
    const float whole = shape ? std::max(shape->line.length() / kMetre, 0.1f) : 1;
    if (dock_folded_ || !ImGui::BeginTable("signs", 5, kTable, table_size(static_cast<int>(segment.signs.size()) + 1, 21 * side, dock_room_))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Rule", 0, 7 * side);
    ImGui::TableSetupColumn("Limit", 0, 4 * side);
    ImGui::TableSetupColumn("From", 0, 4 * side);
    ImGui::TableSetupColumn("Way", 0, 2.2f * side);
    ImGui::TableSetupColumn("", 0, 1.2f * side);
    ImGui::TableHeadersRow();
    std::optional<std::size_t> gone;
    for (std::size_t i = 0; i < segment.signs.size(); ++i) {
        const model::RoadSign& sign = segment.signs[i];
        const std::string at = "." + std::to_string(i);
        const auto set = [&](const char* label, const std::function<void(model::RoadSign&)>& how, std::uint64_t gesture = 0) {
            change(label, [&](RoadNetwork& r) { how(r.segment(segment.id)->signs[i]); }, gesture);
            sign_ = {segment.id, i};
        };
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        if (sign_ && sign_->second == i) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, IM_COL32(255, 190, 60, 40));
        ImGui::TableNextColumn();
        int kind = static_cast<int>(sign.kind);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::Combo("##kind", &kind, kSigns)) set("Change rule", [&](model::RoadSign& s) { s.kind = static_cast<RoadSignKind>(kind); });
        ui_mark("road.sign.kind" + at);
        ImGui::TableNextColumn();
        if (sign.kind == RoadSignKind::Speed) {
            float value = sign.value;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::DragFloat("##value", &value, 1, 5, 200, "%.0f km/h", ImGuiSliderFlags_AlwaysClamp)) {
                set("Speed limit", [&](model::RoadSign& s) { s.value = value; }, field_gesture());
            }
            ui_mark("road.sign.value" + at);
        }
        ImGui::TableNextColumn();
        float from = sign.at * whole;
        ImGui::SetNextItemWidth(-1);
        if (ImGui::DragFloat("##at", &from, 0.1f, 0, whole, "%.1f m", ImGuiSliderFlags_AlwaysClamp)) {
            set("Move rule", [&](model::RoadSign& s) { s.at = std::clamp(from / whole, 0.0f, 1.0f); }, field_gesture());
        }
        ui_mark("road.sign.at" + at);
        ImGui::TableNextColumn();
        for (const int way : {1, -1}) {
            if (way < 0) ImGui::SameLine(0, 1);
            if (road_button(("road.sign." + std::string(way > 0 ? "on" : "back") + at).c_str(), way > 0 ? RoadIcon::Up : RoadIcon::Down,
                            sign.direction == way, way > 0 ? "Ahead" : "Back")) {
                set("Turn rule", [&](model::RoadSign& s) { s.direction = static_cast<std::int8_t>(way); });
            }
        }
        ImGui::TableNextColumn();
        if (road_button(("road.sign.remove" + at).c_str(), RoadIcon::Delete, false, "Remove")) gone = i;
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (gone) {
        change("Remove rule", [&](RoadNetwork& r) {
            auto& signs = r.segment(segment.id)->signs;
            signs.erase(signs.begin() + static_cast<std::ptrdiff_t>(*gone));
        });
        const std::size_t left = segment.signs.size() - 1;
        sign_ = left ? std::optional(std::pair(segment.id, std::min(*gone, left - 1))) : std::nullopt;
    }
}

// Properties: only what the dock has no place for.
void RoadTools::advanced_panel(const editor::AssetIndex* assets) {
    const RoadNode* node = roads().node(node_);
    if (settings_.tool == RoadTool::Gate) {
        ImGui::SeparatorText("Traffic");
        if (node) gate_panel(*node, assets);
        else ImGui::TextDisabled("Pick a road end");
    } else if (styling_selection() && segments_.size() == 1) {
        road_name(*roads().segment(segments_.front()));
    } else {
        ImGui::TextDisabled("%zu roads, %zu nodes", roads().segments.size(), roads().nodes.size());
    }
}

// --- The picture -------------------------------------------------------------------------------

bool RoadTools::in_view(const SegmentShape& shape) const {
    const int n = std::clamp(static_cast<int>(shape.line.length() / (10 * kMetre)), 1, 32);
    for (int i = 0; i <= n; ++i) {
        const auto p = screen(on_road(shape, shape.line.length() * static_cast<float>(i) / static_cast<float>(n), 0));
        if (p && p->x > from_.x - 200 && p->y > from_.y - 200 && p->x < from_.x + size_.x + 200 && p->y < from_.y + size_.y + 200) {
            return true;
        }
    }
    return false;
}

void RoadTools::draw_trace(ImDrawList& d) const {
    constexpr ImU32 kEdge = IM_COL32(70, 200, 255, 230), kLane = IM_COL32(255, 255, 255, 150), kMiddle = IM_COL32(255, 210, 60, 230);
    for (const SegmentShape& shape : layout().segments) {
        const RoadSegment* s = roads().segment(shape.id);
        if (!s || shape.line.empty() || !in_view(shape)) continue;
        const std::vector<float> along = stations(shape.line, shape.start, shape.end);
        for (std::size_t e = 0; e < shape.section.edges.size(); ++e) {
            const bool outside = e == 0 || e + 1 == shape.section.edges.size();
            const bool middle = !outside && s->lanes[e - 1].direction * s->lanes[e].direction < 0;
            std::vector<Vec3> line;
            for (const float at : along) line.push_back(on_road(shape, at, shape.section.edges[e]));
            line3(d, line, outside ? kEdge : middle ? kMiddle : kLane, outside || middle ? 2.0f : 1.0f);
        }
        draw_lanes(d, shape.id);
    }
    for (const Junction& j : layout().junctions) { // the edges go on round a corner
        if (j.roads() != 2) continue;
        std::vector<const Arm*> two;
        for (const Arm& arm : j.arms) {
            if (!arm.single) two.push_back(&arm);
        }
        const Arm &a = *two[0], &b = *two[1];
        const SegmentShape &from = layout().segments[a.shape], &to = layout().segments[b.shape];
        const std::size_t n = from.section.edges.size();
        if (a.trim + b.trim < 1 || n != to.section.edges.size() || !in_view(from)) continue;
        const RoadSegment* s = roads().segment(from.id);
        if (!s) continue;
        const float sa = a.at_a ? from.start : from.end, sb = b.at_a ? to.start : to.end;
        const Vec2 in = from.line.direction(sa) * (a.at_a ? -1.0f : 1.0f), on = to.line.direction(sb) * (b.at_a ? 1.0f : -1.0f);
        for (std::size_t e = 0; e < n; ++e) {
            const bool outside = e == 0 || e + 1 == n;
            const bool middle = !outside && s->lanes[e - 1].direction * s->lanes[e].direction < 0;
            const Vec3 p = on_road(from, sa, from.section.edges[e]);
            const Vec3 q = on_road(to, sb, to.section.edges[a.at_a == b.at_a ? n - 1 - e : e]);
            const Line round = Line::of(roads::spline({p.x, p.y}, {q.x, q.y}, in, on));
            if (round.empty()) continue;
            std::vector<Vec3> line;
            for (const float at : stations(round, 0, round.length())) {
                const Vec2 x = round.point(at);
                line.push_back({x.x, x.y, std::lerp(p.z, q.z, at / round.length())});
            }
            line3(d, line, outside ? kEdge : middle ? kMiddle : kLane, outside || middle ? 2.0f : 1.0f);
        }
    }
    if (settings_.tool == RoadTool::Links && node_) return; // drawn in full there
    for (const LaneRun& way : layout().lanes) { // through the junctions
        if (!way.segment && way.points.size() > 1 && screen(way.points.front())) line3(d, lane_points(way), IM_COL32(120, 220, 140, 130), 1.5f);
    }
}

// The numbers and letters of the dock's tables.
void RoadTools::draw_numbers(ImDrawList& d) const {
    const auto text = [&](Vec3 at, const std::string& what, bool picked) {
        const auto p = screen(at);
        if (!p) return;
        const ImVec2 half = ImGui::CalcTextSize(what.c_str());
        plate_text(d, {p->x - half.x / 2, p->y - half.y / 2}, picked ? kPicked : IM_COL32_WHITE, what.c_str());
    };
    if (segments_.size() == 1) {
        const SegmentShape* shape = layout().shape(segments_.front());
        if (!shape || shape->line.empty()) return;
        for (std::size_t i = 0; i + 1 < shape->section.edges.size(); ++i) {
            text(on_road(*shape, (shape->start + shape->end) / 2, shape->section.middle(i)), std::to_string(i + 1), strip_ == static_cast<int>(i));
        }
    }
    const auto found = layout().junction_of.find(node_);
    if (!node_ || found == layout().junction_of.end()) return;
    const Junction& j = layout().junctions[found->second];
    if (settings_.tool == RoadTool::Junction) {
        for (std::size_t a = 0; a < j.arms.size(); ++a) {
            const SegmentShape& shape = layout().segments[j.arms[a].shape];
            const float along = std::min(j.arms[a].stop + 8 * kMetre, shape.line.length());
            text(on_road(shape, j.arms[a].at_a ? along : shape.line.length() - along, 0), letter(a), false);
        }
    } else if (settings_.tool == RoadTool::Links) {
        for (const LaneRun& l : layout().lanes) {
            if (!l.segment || (l.to_junction != found->second && l.from_junction != found->second)) continue;
            const SegmentShape* shape = layout().shape(l.segment);
            const RoadSegment* s = roads().segment(l.segment);
            if (!shape || !s || l.strip + 1 >= shape->section.edges.size()) continue;
            const bool at_a = s->a == node_;
            const auto arm = l.to_junction == found->second ? l.arm_to : l.arm_from;
            // Alternating, or narrow lanes' labels would cover each other.
            const float away = (l.strip % 2 ? 6.0f : 3.5f) * kMetre;
            const float at = at_a ? std::min(shape->start + away, shape->end) : std::max(shape->end - away, shape->start);
            text(on_road(*shape, at, shape->section.middle(l.strip)), lane_label(arm, l.strip), link_from_ == std::pair(l.segment, l.strip));
        }
    }
}

} // namespace oe::editor_app

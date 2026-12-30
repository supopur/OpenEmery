#include "road_icons.hpp"

#include "icons.hpp"
#include "ui_script.hpp"

#include <algorithm>

namespace oe::editor_app {
namespace {

const char* file_of(RoadIcon icon) {
    using I = RoadIcon;
    switch (icon) {
    case I::Draw: return "road_draw";
    case I::Edit: return "road_edit";
    case I::Upgrade: return "road_upgrade";
    case I::Bulldoze: return "bulldoze";
    case I::Junction: return "junction";
    case I::Roundabout: return "roundabout";
    case I::Gate: return "map_edge";
    case I::Links: return "lane_links";
    case I::Lane: return "single_lane";
    case I::Sign: return "road_sign";
    case I::Play: return "play";
    case I::Stop: return "stop";
    case I::Straight: return "line_straight";
    case I::Curve: return "line_curve";
    case I::Smooth: return "line_smooth";
    case I::Pen: return "line_pen";
    case I::SnapRoads: return "snap_roads";
    case I::SnapAngle: return "snap_angle";
    case I::SnapLength: return "snap_length";
    case I::SnapGuides: return "snap_guides";
    case I::SnapGrid: return "snap_grid";
    case I::Up: return "up_arrow";
    case I::Down: return "down_arrow";
    case I::Level: return "level_ground";
    case I::Car: return "lane_car";
    case I::Bus: return "lane_bus";
    case I::Emergency: return "lane_emergency";
    case I::Bike: return "lane_bike";
    case I::Parking: return "lane_parking";
    case I::AngledParking: return "lane_angled_parking";
    case I::Shoulder: return "lane_shoulder";
    case I::Median: return "lane_median";
    case I::Verge: return "lane_verge";
    case I::Sidewalk: return "lane_sidewalk";
    case I::OneWay: return "one_way";
    case I::LeftHand: return "left_hand";
    case I::Reverse: return "reverse";
    case I::Minus: return "remove";
    case I::Plus: return "add";
    case I::Delete: return "delete";
    case I::Advanced: return "advanced";
    case I::Reset: return "reset";
    case I::Copy: return "copy";
    case I::Pick: return "pick";
    case I::Keys: return "keys";
    case I::Auto: return "control_auto";
    case I::NoControl: return "control_none";
    case I::RightHand: return "control_right_hand";
    case I::Priority: return "sign_priority";
    case I::AllWay: return "control_all_way";
    case I::Signals: return "control_signals";
    case I::Main: return "sign_priority";
    case I::Yield: return "sign_yield";
    case I::StopSign: return "sign_stop";
    case I::Crossing: return "crossing";
    case I::WalkLight: return "walk_light";
    case I::Speed: return "sign_speed";
    case I::SpeedEnd: return "sign_speed_end";
    case I::NoOvertaking: return "sign_no_overtaking";
    case I::OvertakingEnd: return "sign_overtaking_end";
    case I::NoEntry: return "sign_no_entry";
    case I::Left: return "turn_left";
    case I::Ahead: return "up_arrow";
    case I::Right: return "turn_right";
    }
    return "";
}

} // namespace

void draw_road_icon(ImDrawList& d, RoadIcon icon, ImVec2 centre, float radius, ImU32 colour) {
    draw_svg_icon(d, file_of(icon), centre, radius, colour);
}

bool road_button(const char* mark, RoadIcon icon, bool on, const char* tooltip, float size, bool enabled) {
    const float side = size > 0 ? size : ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(mark, ImVec2(side, side));
    ImDrawList& d = *ImGui::GetWindowDrawList();
    const ImGuiCol fill = ImGui::IsItemActive() || on ? ImGuiCol_ButtonActive
                          : ImGui::IsItemHovered()    ? ImGuiCol_ButtonHovered
                                                      : ImGuiCol_Button;
    d.AddRectFilled(at, {at.x + side, at.y + side}, ImGui::GetColorU32(fill), ImGui::GetStyle().FrameRounding);
    draw_road_icon(d, icon, {at.x + side / 2, at.y + side / 2}, side * kIconShare,
                   ImGui::GetColorU32(ImGuiCol_Text, enabled ? 1.0f : 0.35f));
    ImGui::EndDisabled();
    ui_mark(mark);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tooltip);
    }
    return pressed && enabled;
}

RoadIcon icon_of(model::LaneKind kind) {
    return static_cast<RoadIcon>(static_cast<int>(RoadIcon::Car) + static_cast<int>(kind));
}
RoadIcon icon_of(model::JunctionControl control) {
    return static_cast<RoadIcon>(static_cast<int>(RoadIcon::Auto) + static_cast<int>(control));
}
RoadIcon icon_of(model::ApproachRule rule) {
    return rule == model::ApproachRule::Auto ? RoadIcon::Auto
                                             : static_cast<RoadIcon>(static_cast<int>(RoadIcon::Main) + static_cast<int>(rule) - 1);
}
RoadIcon icon_of(model::RoadSignKind kind) {
    return static_cast<RoadIcon>(static_cast<int>(RoadIcon::Speed) + static_cast<int>(kind));
}

ImU32 colour_of(model::LaneKind kind) {
    using K = model::LaneKind;
    switch (kind) {
    case K::Bus: return IM_COL32(150, 62, 52, 255);
    case K::Emergency: return IM_COL32(52, 82, 150, 255);
    case K::Bike: return IM_COL32(56, 122, 78, 255);
    case K::Parking:
    case K::AngledParking: return IM_COL32(84, 88, 104, 255);
    case K::Shoulder: return IM_COL32(94, 94, 94, 255);
    case K::Median: return IM_COL32(88, 128, 66, 255);
    case K::Verge: return IM_COL32(84, 130, 66, 255);
    case K::Sidewalk: return IM_COL32(168, 164, 156, 255);
    default: return IM_COL32(70, 72, 76, 255);
    }
}

void draw_cross_section(ImDrawList& d, ImVec2 from, ImVec2 to, std::span<const model::RoadLane> lanes, bool detailed,
                        std::vector<float>* edges) {
    const float width = to.x - from.x, height = to.y - from.y;
    const float total = std::max(roads::total_width(lanes), 0.1f);
    // Narrow roads are not stretched over the whole box.
    const float scale = std::min(width / total, width / (detailed ? 10.0f : 12.0f));
    const float left = from.x + (width - total * scale) / 2;
    const float road = to.y - height * (detailed ? 0.3f : 0.24f);
    const float kerb = std::max(2.0f, height * 0.06f);
    if (edges) edges->assign(1, left);
    float x = left;
    for (const model::RoadLane& l : lanes) {
        const float next = x + l.width * scale, mid = (x + next) / 2;
        const bool high = !roads::is_carriageway(l.kind) || l.kind == model::LaneKind::Median;
        d.AddRectFilled({x, high ? road - kerb : road}, {std::max(next - 0.5f, x + 0.5f), to.y}, colour_of(l.kind));
        const float room = std::min((next - x) * 0.45f, (road - from.y) * 0.46f);
        if (room > 2.5f) {
            const ImU32 ink = IM_COL32(235, 235, 235, 235);
            const float base = (high ? road - kerb : road) - room;
            using K = model::LaneKind;
            if (l.kind == K::Median || l.kind == K::Shoulder) {
                // nothing stands there
            } else {
                draw_road_icon(d, icon_of(l.kind == K::AngledParking ? K::Parking : l.kind), {mid, base}, room * 0.95f, ink);
            }
        }
        if (l.direction != 0 && (detailed || next - x > 7)) {
            // The way it runs: up is away from the viewer.
            const float y = (road + to.y) / 2, s = std::min({(next - x) * 0.3f, (to.y - road) * 0.32f, 9.0f});
            const float way = l.direction > 0 ? -1.0f : 1.0f;
            d.AddTriangleFilled({mid, y + way * s}, {mid - s * 0.9f, y - way * s * 0.7f}, {mid + s * 0.9f, y - way * s * 0.7f},
                                l.direction > 0 ? IM_COL32(240, 240, 240, 255) : IM_COL32(250, 204, 60, 255));
        }
        x = next;
        if (edges) edges->push_back(x);
    }
}

} // namespace oe::editor_app

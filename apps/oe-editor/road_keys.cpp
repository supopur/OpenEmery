// The keys and wheel of the road tools (docs/editor.md "Roads"): one table, from which the buttons get their
// letters and F1 its list.
#include "road_icons.hpp"
#include "road_tools.hpp"
#include "widgets.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace oe::editor_app {

using namespace roads;
using model::JunctionControl;
using model::RoadNetwork;
using model::RoadNode;

namespace {

enum class Key {
    Tool, Mode, Preview, List, Shape, Snaps, Pick, Turn, OneWay, Ground, NextRoad, PreviousRoad,
    More, Less, Faster, Slower, LanesBack, FewerBack, LaneLeft, LaneRight
};
enum Where { Both, Simple, Advanced };

struct Binding {
    ImGuiKeyChord chord;
    Key key;
    const char* name;
    Where where = Both;
    RoadTool tool = RoadTool::Draw;
};

constexpr Binding kKeys[] = {
    {ImGuiKey_D, Key::Tool, "Draw", Both, RoadTool::Draw},
    {ImGuiKey_S, Key::Tool, "Single lane", Advanced, RoadTool::Lane},
    {ImGuiKey_V, Key::Tool, "Edit, lanes", Both, RoadTool::Edit},
    {ImGuiKey_U, Key::Tool, "Upgrade", Simple, RoadTool::Upgrade},
    {ImGuiKey_B, Key::Tool, "Remove roads", Both, RoadTool::Bulldoze},
    {ImGuiKey_J, Key::Tool, "Junctions", Both, RoadTool::Junction},
    {ImGuiKey_R, Key::Tool, "Roundabout", Both, RoadTool::Roundabout},
    {ImGuiKey_O, Key::Tool, "Road ends", Both, RoadTool::Gate},
    {ImGuiKey_K, Key::Tool, "Lane links", Advanced, RoadTool::Links},
    {ImGuiKey_I, Key::Tool, "Road rules", Advanced, RoadTool::Sign},
    {ImGuiKey_M, Key::Mode, "Simple, advanced"},
    {ImGuiKey_P, Key::Preview, "Traffic preview"},
    {ImGuiKey_C, Key::Pick, "Copy road under pointer"},
    {ImGuiKey_T, Key::NextRoad, "Next road preset", Simple},
    {ImGuiMod_Shift | ImGuiKey_T, Key::PreviousRoad, "Previous preset", Simple},
    {ImGuiKey_UpArrow, Key::More, "More lanes, larger"},
    {ImGuiKey_DownArrow, Key::Less, "Fewer lanes, smaller"},
    {ImGuiKey_RightBracket, Key::More, nullptr},
    {ImGuiKey_LeftBracket, Key::Less, nullptr},
    {ImGuiKey_RightArrow, Key::Faster, "Speed up"},
    {ImGuiKey_LeftArrow, Key::Slower, "Speed down"},
    {ImGuiMod_Shift | ImGuiKey_UpArrow, Key::LanesBack, "More oncoming lanes"},
    {ImGuiMod_Shift | ImGuiKey_DownArrow, Key::FewerBack, "Fewer oncoming lanes"},
    {ImGuiMod_Shift | ImGuiKey_LeftArrow, Key::LaneLeft, "Lane to the left", Advanced},
    {ImGuiMod_Shift | ImGuiKey_RightArrow, Key::LaneRight, "Lane to the right", Advanced},
    {ImGuiKey_W, Key::Turn, "Turn direction"},
    {ImGuiKey_Y, Key::OneWay, "One way"},
    {ImGuiKey_Z, Key::Shape, "Next curve shape"},
    {ImGuiKey_G, Key::Snaps, "All snaps on, off"},
    {ImGuiKey_H, Key::Ground, "Height to 0"},
    {ImGuiKey_F1, Key::List, "This list"},
};

struct Line {
    const char *keys, *name;
};
constexpr Line kMore[] = {
    {"Q, E", "Lower, raise"},
    {"A", "Select whole road"},
    {"X", "Remove selected or pointed at"},
    {"Ctrl+C, Ctrl+V", "Copy, paste road style"},
    {"Backspace", "Last point back"},
    {"Enter, Esc", "Finish"},
    {"Alt+wheel", "Lanes, size, control"},
    {"Alt+Shift+wheel", "Speed"},
    {"Alt+Ctrl+wheel", "Height"},
    {"Middle click", "Copy road"},
    {"Right-click", "Edit road, finish"},
    {"Shift+click", "Add; remove whole road"},
    {"Ctrl+click", "Select whole road"},
};

bool here(const Binding& b, bool advanced) { return b.where == Both || (b.where == Advanced) == advanced; }

} // namespace

const char* RoadTools::key_of(RoadTool tool) {
    for (const Binding& b : kKeys) {
        if (b.key == Key::Tool && b.tool == tool) return ImGui::GetKeyName(static_cast<ImGuiKey>(b.chord));
    }
    return "";
}

bool RoadTools::takes(int chord) {
    return std::any_of(std::begin(kKeys), std::end(kKeys), [&](const Binding& b) { return b.chord == chord; });
}

void RoadTools::shortcuts() {
    if (drag_ || pen_from_) return;
    for (const Binding& b : kKeys) {
        const bool steps = b.key >= Key::More;
        if (!here(b, settings_.advanced) || !ImGui::IsKeyChordPressed(b.chord, steps ? ImGuiInputFlags_Repeat : 0, ImGuiKeyOwner_Any)) continue;
        switch (b.key) {
        case Key::Tool: set_tool(b.tool); break;
        case Key::Mode: set_advanced(!settings_.advanced); break;
        case Key::Preview: toggle_traffic(); break;
        case Key::List: keys_shown_ = !keys_shown_; break;
        case Key::Shape: {
            const int n = settings_.advanced ? 4 : 3; // the spline is the advanced mode's
            settings_.shape = static_cast<RoadShapeMode>((static_cast<int>(settings_.shape) + 1) % n);
            corner_.reset();
            break;
        }
        case Key::Snaps: {
            SnapOptions& s = settings_.snap;
            const bool on = s.roads || s.angle || s.length || s.guides || s.grid;
            if (on) {
                held_snaps_ = s;
                s.roads = s.angle = s.length = s.guides = s.grid = false;
            } else {
                s = held_snaps_;
            }
            log_.add(on ? "Snaps off" : "Snaps on");
            break;
        }
        case Key::Pick: pick_road(); break;
        case Key::NextRoad: step_preset(1); break;
        case Key::PreviousRoad: step_preset(-1); break;
        case Key::More: step_value(1); break;
        case Key::Less: step_value(-1); break;
        case Key::Faster: step_speed(1); break;
        case Key::Slower: step_speed(-1); break;
        case Key::LanesBack: step_lanes(1, true); break;
        case Key::FewerBack: step_lanes(-1, true); break;
        case Key::LaneLeft:
        case Key::LaneRight:
            if (segments_.size() == 1) {
                const int n = static_cast<int>(roads().segment(segments_.front())->lanes.size());
                const int by = b.key == Key::LaneRight ? 1 : -1;
                strip_ = strip_ < 0 ? (by > 0 ? 0 : n - 1) : std::clamp(strip_ + by, 0, n - 1);
            }
            break;
        case Key::Turn:
            change_style("Turn road", [](RoadStyle& s) { roads::reverse(s.lanes); });
            strip_ = -1;
            break;
        case Key::OneWay: {
            const bool single = one_way(style().lanes);
            change_style("One way", [&](RoadStyle& s) { set_one_way(s.lanes, !single, hand()); });
            break;
        }
        case Key::Ground:
            if (settings_.tool == RoadTool::Edit && node_) {
                change("Node height", [&](RoadNetwork& r) { r.node(node_)->lift = 0; });
            } else {
                settings_.lift = 0;
                if (start_) start_->manual_height = true;
            }
            break;
        }
        return;
    }
}

bool RoadTools::scroll(float by) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!active_ || !io.KeyAlt) {
        turned_ = 0;
        return false;
    }
    if (drag_ || pen_from_) return true;
    turned_ += by; // a touchpad sends many small steps
    const int steps = std::clamp(static_cast<int>(turned_), -3, 3);
    turned_ -= static_cast<float>(static_cast<int>(turned_));
    for (int i = 0; i < std::abs(steps); ++i) {
        const int one = steps > 0 ? 1 : -1;
        if (io.KeyCtrl) step_lift(static_cast<float>(one));
        else if (io.KeyShift) step_speed(one);
        else step_value(one);
    }
    return true;
}

// What the tool is mostly about: lanes, a lane's width, the size of a roundabout, the control of a junction.
void RoadTools::step_value(int by) {
    switch (settings_.tool) {
    case RoadTool::Edit:
        if (node_) {
            step_lift(static_cast<float>(by));
            return;
        }
        if (segments_.empty() && over_) select_segment(over_->id, false);
        if (segments_.empty()) return;
        if (settings_.advanced && strip_ >= 0) {
            const auto at = static_cast<std::size_t>(strip_);
            change_style("Lane width", [&](RoadStyle& s) {
                if (at < s.lanes.size()) s.lanes[at].width = std::clamp(s.lanes[at].width + 0.25f * static_cast<float>(by), 0.5f, 12.0f);
            });
            return;
        }
        step_lanes(by, false);
        break;
    case RoadTool::Draw:
    case RoadTool::Upgrade: step_lanes(by, false); break;
    case RoadTool::Roundabout: {
        const auto at = hovered_ ? ground_under(mouse_, 0) : std::nullopt;
        const float now = settings_.radius > 0 ? settings_.radius : at ? ring_radius(ring_centre(*at)) / kMetre : 14;
        const float least = std::max(kLeastRing, roads::least_ring(settings_.style, hand()) / kMetre);
        settings_.radius = std::clamp(std::max(now, least) + 0.5f * static_cast<float>(by), least, kLargestRing);
        break;
    }
    case RoadTool::Junction: {
        const std::uint32_t id = node_ ? node_ : over_node_;
        const RoadNode* node = roads().node(id);
        const Junction* j = node ? layout().junction(id) : nullptr;
        if (!j || !j->ruled()) return;
        constexpr int n = static_cast<int>(JunctionControl::Count);
        const auto next = static_cast<JunctionControl>((static_cast<int>(node->control) + by + n) % n);
        change("Junction control", [&](RoadNetwork& r) { r.node(id)->control = next; });
        break;
    }
    case RoadTool::Sign: step_speed(by); break;
    default: break;
    }
}

void RoadTools::step_lanes(int by, bool back) {
    change_style("Lanes", [&](RoadStyle& s) {
        const bool single = one_way(s.lanes);
        for (const int way : {1, -1}) {
            if ((back && way > 0) || (single && count(s.lanes, model::LaneKind::Car, way) == 0)) continue;
            by > 0 ? add_lane(s.lanes, way, hand()) : remove_lane(s.lanes, way, hand());
        }
    });
}

void RoadTools::step_speed(int by) {
    const auto next = [&](float kmh) { return std::clamp((std::round(kmh / 10) + static_cast<float>(by)) * 10, 10.0f, 130.0f); };
    if (settings_.tool == RoadTool::Sign) {
        if (!sign_) {
            settings_.sign.value = next(settings_.sign.value);
            return;
        }
        const auto [segment, index] = *sign_;
        change("Speed", [&](RoadNetwork& r) {
            auto& value = r.segment(segment)->signs[index].value;
            value = next(value);
        });
        return;
    }
    change_style("Speed", [&](RoadStyle& s) { s.speed = next(s.speed); });
}

void RoadTools::step_preset(int by) {
    std::vector<const Preset*> all;
    std::vector<int> group;
    int g = 0;
    for (const auto& of : presets()) {
        for (const Preset& p : of.presets) all.push_back(&p), group.push_back(g);
        ++g;
    }
    const RoadStyle now = style();
    int at = -1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (now == RoadStyle::of(*all[i], hand())) at = static_cast<int>(i);
    }
    const int n = static_cast<int>(all.size());
    const auto next = static_cast<std::size_t>(at < 0 ? 0 : (at + by + n) % n);
    settings_.group = group[next]; // so that its card is seen
    change_style("Change road", [&](RoadStyle& s) { s = RoadStyle::of(*all[next], hand()); });
    log_.add(all[next]->name);
}

// The road under the pointer is what is drawn next.
void RoadTools::pick_road() {
    const auto hit = segment_under(mouse_);
    if (!hovered_ || !hit) return;
    const RoadStyle taken = RoadStyle::of(*roads().segment(hit->id));
    const RoadTool tool = settings_.tool;
    if (tool != RoadTool::Draw && tool != RoadTool::Upgrade && tool != RoadTool::Roundabout) set_tool(RoadTool::Draw);
    settings_.style = taken;
    style_set_ = true;
    log_.add("Road copied");
}

void RoadTools::toggle_traffic() {
    if (traffic_) {
        traffic_.reset();
        traffic_models_.hide();
    } else {
        traffic_.emplace(roads(), layout(), settings_.density);
        traffic_revision_ = view_.roads_revision();
    }
}

void RoadTools::draw_keys(ImDrawList& d) const {
    std::vector<std::pair<std::string, const char*>> rows;
    for (const Binding& b : kKeys) {
        if (b.name && here(b, settings_.advanced)) rows.emplace_back(key_text(b.chord), b.name);
    }
    for (const Line& l : kMore) rows.emplace_back(platform_keys(l.keys), l.name);
    const float line = ImGui::GetTextLineHeightWithSpacing(), pad = 12;
    const std::size_t half = (rows.size() + 1) / 2;
    float keys = 0, names = 0;
    for (const auto& [key, name] : rows) {
        keys = std::max(keys, ImGui::CalcTextSize(key.c_str()).x);
        names = std::max(names, ImGui::CalcTextSize(name).x);
    }
    const float column = keys + names + 2 * pad;
    const ImVec2 box{2 * column + 2 * pad, static_cast<float>(half) * line + 2 * pad};
    const ImVec2 at{from_.x + std::max(0.0f, (size_.x - box.x) / 2), from_.y + std::max(0.0f, (size_.y - box.y) / 3)};
    d.AddRectFilled(at, {at.x + box.x, at.y + box.y}, IM_COL32(24, 25, 28, 240), 6);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const float x = at.x + pad + (i < half ? 0 : column + pad), y = at.y + pad + static_cast<float>(i % half) * line;
        d.AddText({x, y}, IM_COL32(255, 200, 90, 255), rows[i].first.c_str());
        d.AddText({x + keys + pad, y}, IM_COL32(235, 235, 235, 255), rows[i].second);
    }
}

} // namespace oe::editor_app

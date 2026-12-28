#pragma once
// The pictograms of the road tools: drawn with lines and shapes, like widgets.hpp's icons. Signs have
// the colours they have on the road.

#include "oe/model/road.hpp"
#include "oe/roads/lanes.hpp"

#include "imgui.h"

#include <span>
#include <vector>

namespace oe::editor_app {

enum class RoadIcon {
    // Tools
    Draw, Edit, Upgrade, Bulldoze, Junction, Roundabout, Gate, Links, Lane, Sign, Play, Stop,
    // Ways to draw
    Straight, Curve, Smooth, Pen,
    // What the pointer holds to
    SnapRoads, SnapAngle, SnapLength, SnapGuides, SnapGrid,
    // Heights
    Up, Down, Level,
    // Strips
    Car, Bus, Emergency, Bike, Parking, AngledParking, Shoulder, Median, Verge, Sidewalk,
    // Changes of a road
    OneWay, LeftHand, Reverse, Mirror, Minus, Plus, Delete, Advanced, Reset, Copy, Pick, AddPoint, Convert, Keys,
    // Control of junctions
    Auto, NoControl, RightHand, Priority, AllWay, Signals,
    // Rules of an approach
    Main, Yield, StopSign, Crossing, WalkLight,
    // Signs
    Speed, SpeedEnd, NoOvertaking, OvertakingEnd, NoEntry,
    // Turns
    Left, Ahead, Right,
};

void draw_road_icon(ImDrawList& draw, RoadIcon icon, ImVec2 centre, float radius, ImU32 colour);
// A square button, highlighted while `on`, with a tooltip. `mark` names it for scripts (ui_mark).
bool road_button(const char* mark, RoadIcon icon, bool on, const char* tooltip, float size = 0, bool enabled = true);

RoadIcon icon_of(model::LaneKind kind);
RoadIcon icon_of(model::JunctionControl control);
RoadIcon icon_of(model::ApproachRule rule);
RoadIcon icon_of(model::RoadSignKind kind);
ImU32 colour_of(model::LaneKind kind);

// The cross-section of a road seen along it, in the box. `edges`, if given, gets the x of every
// strip's sides (strips + 1), for clicking them.
void draw_cross_section(ImDrawList& draw, ImVec2 from, ImVec2 to, std::span<const model::RoadLane> lanes,
                        bool detailed, std::vector<float>* edges = nullptr);

} // namespace oe::editor_app

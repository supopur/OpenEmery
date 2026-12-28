#pragma once
// Cross-sections: what the strips of a road are and how one is changed with plus and minus.

#include "oe/model/road.hpp"

#include <span>
#include <string>
#include <utility>
#include <vector>

namespace oe::roads {

using Lanes = std::vector<model::RoadLane>;
using model::LaneKind;
using model::LaneLine;

inline constexpr float kMetre = model::kRoadUnitsPerMetre;
inline constexpr float kMinLaneWidth = 0.25f, kMaxLaneWidth = 30;
inline constexpr std::size_t kMaxLanes = 32;

const char* lane_name(LaneKind kind);       // "Bus lane"
float usual_width(LaneKind kind);           // metres
bool is_driven(LaneKind kind);              // by motor vehicles: cars, buses, emergency vehicles
bool has_direction(LaneKind kind);          // driven ones and bikes
bool is_carriageway(LaneKind kind);         // between the kerbs

// Which way the lanes on the right half run: 1 where traffic keeps right, -1 where it keeps left.
inline int hand_of(bool left_hand) { return left_hand ? -1 : 1; }

float total_width(std::span<const model::RoadLane> lanes);
// How many strips lie on the left half: the directions part in front of strip number divider().
std::size_t divider(std::span<const model::RoadLane> lanes, int hand);
int count(std::span<const model::RoadLane> lanes, LaneKind kind, int direction); // direction 0: any
bool one_way(std::span<const model::RoadLane> lanes);

// One more or one less car lane in a direction. False if it cannot be: a road keeps one lane that is
// driven, and has at most kMaxLanes strips.
bool add_lane(Lanes& lanes, int direction, int hand);
bool remove_lane(Lanes& lanes, int direction, int hand);
// Strips a road has on both sides (pavements, parking, bus or bike lanes, verges, shoulders) or in its
// middle (a median). On one side only: `sides` 1 left, 2 right, 3 both.
bool has_strip(std::span<const model::RoadLane> lanes, LaneKind kind);
void set_strip(Lanes& lanes, LaneKind kind, bool on, int hand, int sides = 3);
// All lanes one way (along the road), or back to two ways. The number of lanes stays.
void set_one_way(Lanes& lanes, bool on, int hand);
// Left and right change places: for traffic that keeps to the other side.
void mirror(Lanes& lanes);
// Turned round: as seen from the other end.
void reverse(Lanes& lanes);
// Sets every car lane's width.
void set_lane_width(Lanes& lanes, float metres);

struct Preset {
    std::string id, name, tip;
    Lanes lanes; // for traffic that keeps right
    float speed = 50;
    model::RoadSurface surface = model::RoadSurface::Asphalt;
};
struct PresetGroup {
    std::string name;
    std::vector<Preset> presets;
};
const std::vector<PresetGroup>& presets();
// The preset's lanes for the side the traffic keeps to.
Lanes lanes_of(const Preset& preset, int hand);

} // namespace oe::roads

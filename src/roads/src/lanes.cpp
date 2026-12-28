#include "oe/roads/lanes.hpp"

#include <algorithm>
#include <array>

namespace oe::roads {
namespace {

using model::RoadLane;
using model::RoadSurface;

struct Info {
    const char* name;
    float width;
    int rank; // from the middle of the road outwards
};
constexpr std::array<Info, static_cast<std::size_t>(LaneKind::Count)> kInfo{{
    {"Car lane", 3.25f, 1},
    {"Bus lane", 3.5f, 2},
    {"Emergency lane", 3.5f, 2},
    {"Bike lane", 1.75f, 3},
    {"Parking", 2.25f, 4},
    {"Angled parking", 5, 4},
    {"Shoulder", 1.5f, 4},
    {"Median", 2, 0},
    {"Verge", 2, 5},
    {"Pavement", 2.5f, 6},
}};
const Info& info(LaneKind kind) {
    return kInfo[std::min(static_cast<std::size_t>(kind), kInfo.size() - 1)];
}

RoadLane strip(LaneKind kind, int direction = 0) {
    RoadLane l;
    l.kind = kind;
    l.width = usual_width(kind);
    l.direction = static_cast<std::int8_t>(has_direction(kind) ? direction : 0);
    return l;
}

// Puts a strip into one half, where its kind belongs: outside of everything nearer to the middle.
void insert(Lanes& lanes, RoadLane lane, bool right, int hand) {
    const auto middle = static_cast<std::ptrdiff_t>(divider(lanes, hand));
    const int rank = info(lane.kind).rank;
    if (right) {
        auto at = lanes.begin() + middle;
        while (at != lanes.end() && info(at->kind).rank <= rank) {
            ++at;
        }
        lanes.insert(at, lane);
    } else {
        auto at = lanes.begin() + middle;
        while (at != lanes.begin() && info((at - 1)->kind).rank <= rank) {
            --at;
        }
        lanes.insert(at, lane);
    }
}

int driven(std::span<const RoadLane> lanes, int direction) {
    return static_cast<int>(std::count_if(lanes.begin(), lanes.end(), [&](const RoadLane& l) {
        return is_driven(l.kind) && (direction == 0 || l.direction == direction);
    }));
}

} // namespace

const char* lane_name(LaneKind kind) { return info(kind).name; }
float usual_width(LaneKind kind) { return info(kind).width; }

bool is_driven(LaneKind kind) {
    return kind == LaneKind::Car || kind == LaneKind::Bus || kind == LaneKind::Emergency;
}
bool has_direction(LaneKind kind) { return is_driven(kind) || kind == LaneKind::Bike; }
bool is_carriageway(LaneKind kind) { return kind != LaneKind::Verge && kind != LaneKind::Sidewalk; }

float total_width(std::span<const RoadLane> lanes) {
    float w = 0;
    for (const RoadLane& l : lanes) {
        w += l.width;
    }
    return w;
}

std::size_t divider(std::span<const RoadLane> lanes, int hand) {
    // After the last lane that runs the way the left half does.
    for (std::size_t i = lanes.size(); i-- > 0;) {
        if (has_direction(lanes[i].kind) && lanes[i].direction == -hand) {
            return i + 1;
        }
    }
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        if (has_direction(lanes[i].kind)) {
            return i;
        }
    }
    return lanes.size() / 2;
}

int count(std::span<const RoadLane> lanes, LaneKind kind, int direction) {
    return static_cast<int>(std::count_if(lanes.begin(), lanes.end(), [&](const RoadLane& l) {
        return l.kind == kind && (direction == 0 || l.direction == direction);
    }));
}

bool one_way(std::span<const RoadLane> lanes) {
    return (driven(lanes, 1) == 0) != (driven(lanes, -1) == 0);
}

bool add_lane(Lanes& lanes, int direction, int hand) {
    if (lanes.size() >= kMaxLanes) {
        return false;
    }
    RoadLane lane = strip(LaneKind::Car, direction);
    for (const RoadLane& l : lanes) {
        if (l.kind == LaneKind::Car) {
            lane.width = l.width;
        }
    }
    insert(lanes, lane, direction == hand, hand);
    return true;
}

bool remove_lane(Lanes& lanes, int direction, int hand) {
    if (driven(lanes, 0) <= 1) {
        return false;
    }
    // The one next to the middle goes.
    const bool right = direction == hand;
    std::ptrdiff_t found = -1;
    for (std::ptrdiff_t i = 0; i < std::ssize(lanes); ++i) {
        const RoadLane& l = lanes[static_cast<std::size_t>(i)];
        if (l.kind == LaneKind::Car && l.direction == direction && (found < 0 || !right)) {
            found = i;
        }
    }
    if (found < 0) {
        return false;
    }
    lanes.erase(lanes.begin() + found);
    if (driven(lanes, direction) == 0) { // one way now: nothing to part any more
        std::erase_if(lanes, [](const RoadLane& l) { return l.kind == LaneKind::Median; });
    }
    return true;
}

bool has_strip(std::span<const RoadLane> lanes, LaneKind kind) { return count(lanes, kind, 0) > 0; }

void set_strip(Lanes& lanes, LaneKind kind, bool on, int hand, int sides) {
    if (kind == LaneKind::Median) {
        std::erase_if(lanes, [](const RoadLane& l) { return l.kind == LaneKind::Median; });
        if (on && lanes.size() < kMaxLanes) {
            lanes.insert(lanes.begin() + static_cast<std::ptrdiff_t>(divider(lanes, hand)), strip(kind));
        }
        return;
    }
    // Two kinds of parking do not stand side by side, nor does a shoulder beside parking.
    const auto same_place = [&](LaneKind k) {
        return k == kind || (on && info(kind).rank == 4 && info(k).rank == 4) ||
               (on && info(kind).rank == 2 && info(k).rank == 2);
    };
    const bool single = one_way(lanes);
    const int way = driven(lanes, 1) > 0 ? 1 : -1;
    for (const bool right : {false, true}) {
        if ((sides & (right ? 2 : 1)) == 0) {
            continue;
        }
        const std::size_t middle = divider(lanes, hand);
        std::size_t i = 0;
        std::erase_if(lanes, [&](const RoadLane& l) {
            const bool here = (i++ >= middle) == right;
            return here && same_place(l.kind);
        });
        // A one-way road has its bus or bike lane on the outer side alone.
        const int direction = single ? way : (right ? hand : -hand);
        if (on && lanes.size() < kMaxLanes && !(single && has_direction(kind) && right != (way == hand))) {
            insert(lanes, strip(kind, direction), right, hand);
        }
    }
    if (driven(lanes, 0) == 0) {
        insert(lanes, strip(LaneKind::Car, 1), hand == 1, hand);
    }
}

void set_one_way(Lanes& lanes, bool on, int hand) {
    if (on) {
        for (RoadLane& l : lanes) {
            if (has_direction(l.kind)) {
                l.direction = 1;
            }
        }
        std::erase_if(lanes, [](const RoadLane& l) { return l.kind == LaneKind::Median; });
        return;
    }
    if (!one_way(lanes)) {
        return;
    }
    if (driven(lanes, 0) == 1) {
        const int way = driven(lanes, 1) ? 1 : -1;
        add_lane(lanes, -way, hand);
        return;
    }
    int left = driven(lanes, 0) / 2;
    for (RoadLane& l : lanes) {
        if (has_direction(l.kind)) {
            l.direction = static_cast<std::int8_t>(left > 0 ? -hand : hand);
            left -= is_driven(l.kind) ? 1 : 0;
        }
    }
}

void mirror(Lanes& lanes) {
    // A line belongs to the strip on its left: turned round it belongs to the one that was on its right.
    std::vector<LaneLine> lines;
    for (const RoadLane& l : lanes) {
        lines.push_back(l.line == LaneLine::SolidDashed   ? LaneLine::DashedSolid
                        : l.line == LaneLine::DashedSolid ? LaneLine::SolidDashed
                                                          : l.line);
    }
    std::reverse(lanes.begin(), lanes.end());
    for (std::size_t i = 0; i < lanes.size(); ++i) {
        lanes[i].line = i + 1 < lanes.size() ? lines[lanes.size() - 2 - i] : LaneLine::Auto;
    }
}

void reverse(Lanes& lanes) {
    mirror(lanes);
    for (RoadLane& l : lanes) {
        l.direction = static_cast<std::int8_t>(-l.direction);
    }
}

void set_lane_width(Lanes& lanes, float metres) {
    for (RoadLane& l : lanes) {
        if (l.kind == LaneKind::Car) {
            l.width = std::clamp(metres, 2.0f, 6.0f);
        }
    }
}

const std::vector<PresetGroup>& presets() {
    static const std::vector<PresetGroup> all = [] {
        using K = LaneKind;
        const auto road = [](int back, int on, std::initializer_list<K> strips, float width = 3.25f) {
            Lanes l;
            for (int i = 0; i < back; ++i) {
                l.push_back(strip(K::Car, -1));
            }
            for (int i = 0; i < on; ++i) {
                l.push_back(strip(K::Car, 1));
            }
            set_lane_width(l, width);
            for (const K k : strips) {
                set_strip(l, k, true, 1);
            }
            return l;
        };
        std::vector<PresetGroup> g;
        g.push_back({"Streets",
                     {{"street", "Street", "Two lanes with pavements", road(1, 1, {K::Sidewalk}), 50, {}},
                      {"parking_street", "Parking street", "Two lanes, parking along both kerbs",
                       road(1, 1, {K::Sidewalk, K::Parking}, 3), 30, {}},
                      {"bike_street", "Bike street", "Two lanes with bike lanes",
                       road(1, 1, {K::Sidewalk, K::Bike}, 3), 50, {}},
                      {"bus_street", "Bus street", "Two lanes and two bus lanes",
                       road(1, 1, {K::Sidewalk, K::Bus}), 50, {}},
                      {"green_street", "Green street", "Two lanes, grass before the pavements",
                       road(1, 1, {K::Sidewalk, K::Verge}), 50, {}}}});
        g.push_back({"Avenues",
                     {{"avenue", "Avenue", "Two lanes each way with a median",
                       road(2, 2, {K::Sidewalk, K::Median}), 50, {}},
                      {"four_lane", "Four lanes", "Two lanes each way", road(2, 2, {K::Sidewalk}), 50, {}},
                      {"bus_avenue", "Bus avenue", "Two lanes each way, a median and bus lanes",
                       road(2, 2, {K::Sidewalk, K::Median, K::Bus}), 50, {}},
                      {"six_lane", "Six lanes", "Three lanes each way with a median",
                       road(3, 3, {K::Sidewalk, K::Median}), 60, {}}}});
        g.push_back({"One way",
                     {{"one_way", "One way", "One lane and pavements", road(0, 1, {K::Sidewalk}, 3.5f), 30, {}},
                      {"one_way_parking", "One-way parking", "One lane with parking",
                       road(0, 1, {K::Sidewalk, K::Parking}, 3.5f), 30, {}},
                      {"one_way_two", "One-way double", "Two lanes, one direction",
                       road(0, 2, {K::Sidewalk}), 50, {}},
                      {"one_way_three", "One-way triple", "Three lanes, one direction",
                       road(0, 3, {K::Sidewalk}), 50, {}}}});
        g.push_back({"Country",
                     {{"country", "Country road", "Two lanes with shoulders", road(1, 1, {K::Shoulder}, 3.5f), 90, {}},
                      {"motorway", "Motorway side", "Two lanes and an emergency lane, one direction",
                       road(0, 2, {K::Emergency}, 3.75f), 130, RoadSurface::DarkAsphalt},
                      {"dual", "Dual carriageway", "Two lanes each way, a median and shoulders",
                       road(2, 2, {K::Median, K::Shoulder}, 3.75f), 110, RoadSurface::DarkAsphalt},
                      {"slip", "Slip road", "One lane, one direction", road(0, 1, {K::Shoulder}, 3.75f), 70, {}},
                      {"lane", "Country lane", "Two narrow lanes", road(1, 1, {}, 2.5f), 50, {}},
                      {"gravel", "Gravel road", "Two narrow lanes of gravel", road(1, 1, {}, 2.5f), 30,
                       RoadSurface::Gravel},
                      {"dirt", "Dirt track", "One dirt track", road(1, 1, {}, 2), 20, RoadSurface::Dirt}}});
        g.push_back({"Special",
                     {{"service", "Service road", "For emergency vehicles only",
                       [] {
                           Lanes l{strip(K::Emergency, -1), strip(K::Emergency, 1)};
                           return l;
                       }(),
                       30, {}},
                      {"bus_only", "Busway", "For buses and emergency vehicles",
                       [] {
                           Lanes l{strip(K::Bus, -1), strip(K::Bus, 1)};
                           set_strip(l, K::Sidewalk, true, 1);
                           return l;
                       }(),
                       50, {}},
                      {"car_park", "Car park", "Two lanes with bays across both sides",
                       road(1, 1, {K::AngledParking}, 3), 10, {}},
                      {"cobble", "Old town", "Two lanes of cobbles with pavements", road(1, 1, {K::Sidewalk}, 2.75f), 30,
                       RoadSurface::Cobble}}});
        return g;
    }();
    return all;
}

Lanes lanes_of(const Preset& preset, int hand) {
    Lanes out = preset.lanes;
    if (hand < 0) {
        mirror(out);
    }
    return out;
}

} // namespace oe::roads

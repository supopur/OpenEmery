// Junction traffic lights (docs/sim.md "Traffic lights"). A map names them: the object
// `traffic_<junction>_<group>_<seconds>` is a light (or sign) of a group, and the virtual object
// `traffic_<junction>_<group>` is that group's stop line.
#include "oe/sim/simulation.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <string_view>

namespace oe::sim {
namespace {

constexpr float kDefaultGreen = 15;
constexpr float kSamePhase = 0.82f;           // cos 35 degrees: opposite approaches share a phase
constexpr std::size_t kMaxGroups = 16;        // of one junction (mod data)
constexpr std::uint8_t kLampGreen = 1, kLampYellow = 2, kLampRed = 3; // LightState::traffic

struct SignalName {
    int junction = 0, group = 0;
    int seconds = 0; // 0: a stop line's name
};

bool parse_signal_name(std::string_view name, SignalName& out) {
    constexpr std::string_view kPrefix = "traffic_";
    if (name.size() <= kPrefix.size() ||
        !std::equal(kPrefix.begin(), kPrefix.end(), name.begin(), [](char p, char c) {
            return p == (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
        })) {
        return false;
    }
    const char* at = name.data() + kPrefix.size();
    const char* const end = name.data() + name.size();
    int parts[3] = {};
    int count = 0;
    while (count < 3) {
        const auto [next, error] = std::from_chars(at, end, parts[count]);
        if (error != std::errc{} || parts[count] < 0) {
            return false;
        }
        ++count;
        at = next;
        if (at == end) {
            break;
        }
        if (*at++ != '_') {
            return false;
        }
    }
    if (at != end || count < 2) {
        return false;
    }
    out = {parts[0], parts[1], count == 3 ? parts[2] : 0};
    return true;
}

} // namespace

void Simulation::build_signals(const model::Map& map) {
    struct Group {
        std::vector<SignalLine> lines;
        std::vector<ObjectId> lamps;
        int seconds = 0;
    };
    std::map<int, std::map<int, Group>> junctions;
    SignalName n;
    for (const auto& area : virtual_areas_) {
        if (area.polygon.size() < 3 || !parse_signal_name(area.name, n) || n.seconds != 0) {
            continue;
        }
        // The stop line: along the area's longest edge, through its middle.
        Vec3 middle{};
        Vec3 along{};
        float longest = 0;
        for (std::size_t i = 0; i < area.polygon.size(); ++i) {
            middle = middle + area.polygon[i] * (1.0f / static_cast<float>(area.polygon.size()));
            const Vec3 edge = area.polygon[(i + 1) % area.polygon.size()] - area.polygon[i];
            const float length = std::hypot(edge.x, edge.y);
            if (length > longest) {
                longest = length;
                along = {edge.x / length, edge.y / length, 0};
            }
        }
        if (longest > 0) {
            junctions[n.junction][n.group].lines.push_back({middle, along, longest * 0.5f});
        }
    }
    if (junctions.empty()) {
        return;
    }
    for (const auto& o : map.objects) {
        if (!parse_signal_name(o.name, n) || n.seconds <= 0 || world_.slot(ObjectId{o.id}) == World::kNoSlot) {
            continue;
        }
        const auto j = junctions.find(n.junction);
        if (j == junctions.end()) {
            continue;
        }
        if (const auto g = j->second.find(n.group); g != j->second.end()) {
            g->second.lamps.push_back(ObjectId{o.id});
            g->second.seconds = std::max(g->second.seconds, std::min(n.seconds, 600));
        }
    }
    for (auto& [number, groups] : junctions) {
        if (groups.size() < 2 || groups.size() > kMaxGroups) {
            continue;
        }
        Signal s;
        std::size_t lines = 0;
        for (const auto& [index, g] : groups) {
            for (const SignalLine& line : g.lines) {
                s.centre = s.centre + line.middle;
                ++lines;
            }
        }
        s.centre = s.centre * (1.0f / static_cast<float>(lines));
        // Phases: groups whose stop lines lie parallel face each other and go together.
        std::vector<Vec3> axes;
        for (const auto& [index, g] : groups) {
            const Vec3 axis = g.lines.front().along;
            std::size_t phase = 0;
            while (phase < axes.size() && std::abs(axes[phase].x * axis.x + axes[phase].y * axis.y) < kSamePhase) {
                ++phase;
            }
            if (phase == axes.size()) {
                axes.push_back(axis);
            }
            s.groups.push_back({g.lines, g.lamps, static_cast<std::uint8_t>(phase)});
        }
        // A road network says it all itself.
        const auto road = std::ranges::find_if(map.road_junctions, [&](const model::MapRoadJunction& r) {
            return r.control == model::JunctionControl::Signals && static_cast<int>(r.node) == number;
        });
        bool own = road != map.road_junctions.end() && !road->green.empty() && road->phases.size() == groups.size();
        if (own) {
            std::size_t at = 0;
            for (const auto& [index, g] : groups) {
                const auto arm = static_cast<std::size_t>(index) - 1;
                own = own && arm < road->arms.size() && road->arms[arm].group == static_cast<std::int32_t>(at) &&
                      road->phases[at] < road->green.size();
                ++at;
            }
        }
        if (own) {
            for (std::size_t at = 0; at < s.groups.size(); ++at) s.groups[at].phase = road->phases[at];
            s.green = road->green;
            s.road = true;
            s.node = road->node;
        } else if (axes.size() < 2) { // all parallel: take turns by the groups' numbers
            std::size_t i = 0;
            for (const auto& [index, g] : groups) {
                s.groups[i++].phase = static_cast<std::uint8_t>(index % 2);
            }
        }
        if (!own) s.green.assign(std::max<std::size_t>(axes.size(), 2), 0.0f);
        std::size_t i = 0;
        for (const auto& [index, g] : groups) {
            if (own) break;
            float& green = s.green[s.groups[i++].phase];
            green = std::max(green, g.seconds > 0 ? static_cast<float>(g.seconds) : kDefaultGreen);
        }
        for (float& green : s.green) {
            green = green > 0 ? green : kDefaultGreen;
            s.cycle += green + kSignalYellow + kSignalAllRed;
        }
        for (const SignalGroup& g : s.groups) {
            for (const SignalLine& line : g.lines) {
                s.radius = std::max(s.radius, distance_xy(s.centre, line.middle));
            }
        }
        s.phase = static_cast<std::uint8_t>(static_cast<std::size_t>(number) % s.green.size());
        s.left = s.green[s.phase];
        signals_.push_back(std::move(s));
    }
    for (const Signal& s : signals_) {
        show_signal(s);
    }
}

void Simulation::show_signal(const Signal& s) {
    for (const SignalGroup& g : s.groups) {
        const std::uint8_t lamp = g.phase != s.phase || s.step == 2 ? kLampRed
                                  : s.step == 1                     ? kLampYellow
                                                                    : kLampGreen;
        for (const ObjectId id : g.lamps) {
            if (world_.slot(id) != World::kNoSlot && !freeplay_.failed_traffic_lights.contains(id)) {
                LightState& l = world_.edit_lights(id);
                const std::uint16_t before = l.groups();
                l.traffic = lamp;
                l.switched(before, tick_);
            }
        }
    }
}

void Simulation::repair_traffic_light(ObjectId id) {
    if (!freeplay_.failed_traffic_lights.erase(id)) {
        return;
    }
    if (!world_.exists(id)) return;
    constexpr std::uint32_t kUsable = 4u;
    apply(CommandMessage{kSystemPlayer, cmd::SetObjectFlags{id, object_flags(id) & ~kUsable}});
    for (const Signal& s : signals_) {
        for (const SignalGroup& g : s.groups) {
            if (std::ranges::find(g.lamps, id) != g.lamps.end()) {
                show_signal(s);
                return;
            }
        }
    }
}

void Simulation::update_signals() {
    for (Signal& s : signals_) {
        s.left -= base_dt_;
        if (s.left > 0) {
            continue;
        }
        s.step = static_cast<std::uint8_t>((s.step + 1) % 3);
        if (s.step == 0) {
            s.phase = static_cast<std::uint8_t>((s.phase + 1u) % s.green.size());
        }
        s.left = s.step == 0 ? s.green[s.phase] : s.step == 1 ? kSignalYellow : kSignalAllRed;
        show_signal(s);
    }
}

float Simulation::red_light_ahead(Vec3 nose, Vec3 forward, float reach, float comfortable) const {
    float best = rail_stop_ahead(nose, forward, reach);
    for (const Signal& s : signals_) {
        if (distance_xy(nose, s.centre) > s.radius + reach) {
            continue;
        }
        // Only on the way in.
        if ((s.centre.x - nose.x) * forward.x + (s.centre.y - nose.y) * forward.y <= 0) {
            continue;
        }
        for (const SignalGroup& g : s.groups) {
            const bool mine = g.phase == s.phase;
            // Stop lines without physical lamps still use the junction clock.
            if (!g.lamps.empty() && std::ranges::none_of(g.lamps, [&](ObjectId lamp) {
                    return world_.exists(lamp) && !freeplay_.failed_traffic_lights.contains(lamp);
                })) continue;
            if (mine && s.step == 0) {
                continue;
            }
            for (const SignalLine& line : g.lines) {
                // nose + forward * d = middle + along * t
                const float cross = forward.x * line.along.y - forward.y * line.along.x;
                if (std::abs(cross) < 0.7f) {
                    continue; // not driving across this line
                }
                const float x = line.middle.x - nose.x, y = line.middle.y - nose.y;
                const float d = (x * line.along.y - y * line.along.x) / cross;
                const float t = (x * forward.y - y * forward.x) / cross;
                // Yellow stops only who can still stop comfortably.
                if (d < 0 || d > reach || std::abs(t) > line.half_length || (mine && s.step == 1 && d < comfortable)) {
                    continue;
                }
                best = std::min(best, d);
            }
        }
    }
    return best;
}

float Simulation::signal_wait_at(Vec3 p) const {
    float longest = 0;
    for (const Signal& s : signals_) {
        if (distance_xy(p, s.centre) < s.radius + 2000) { // and the queue behind the line
            longest = std::max(longest, s.cycle);
        }
    }
    return longest;
}

} // namespace oe::sim

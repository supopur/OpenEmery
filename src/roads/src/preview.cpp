#include "oe/roads/preview.hpp"

#include "oe/roads/routes.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace oe::roads {
namespace {

constexpr float kAccelerate = 2.2f * kMetre, kBrake = 4 * kMetre;
constexpr float kGapStanding = 2 * kMetre;
constexpr float kHeadway = 1.3f; // seconds
constexpr float kYellow = 3, kAllRed = 3;
constexpr std::size_t kMostVehicles = 600, kMostWalkers = 240;

float units(float kmh) { return kmh * model::kRoadUnitsPerKmh; }

int rank(const Arm& a) {
    switch (a.rule) {
    case model::ApproachRule::Priority: return 2;
    case model::ApproachRule::Yield: return 0;
    case model::ApproachRule::Stop: return 0;
    default: return 1;
    }
}

} // namespace

Preview::Preview(const model::RoadNetwork& roads, const Layout& layout, float density) : density_(density) {
    rebuild(roads, layout);
    // Traffic is there when it is switched on, not a minute later.
    for (int i = 0; i < 400; ++i) {
        spawn();
    }
}

void Preview::set_fleet(std::vector<Model> fleet) {
    fleet_ = std::move(fleet);
    // Afresh: they are of other lengths now.
    vehicles_.clear();
    for (int i = 0; i < 400; ++i) {
        spawn();
    }
}

// One of the fleet of its kind, and how long that is.
void Preview::dress(Vehicle& v) {
    std::uint32_t seen = 0;
    for (std::uint32_t i = 0; i < fleet_.size(); ++i) {
        if (fleet_[i].kind == v.kind && random() * static_cast<float>(++seen) < 1) {
            v.model = i;
        }
    }
    if (v.model != kNone) {
        v.length = fleet_[v.model].length;
    }
}

float Preview::random() {
    rng_ = rng_ * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<float>(rng_ >> 40) / static_cast<float>(1u << 24);
}

void Preview::rebuild(const model::RoadNetwork& roads, const Layout& layout) {
    // A lane is the same one if it is the same strip, or joins the same strips.
    using Key = std::array<std::uint32_t, 4>;
    const auto key = [](const Layout& l, std::uint32_t i) {
        const LaneRun& r = l.lanes[i];
        if (r.segment) {
            return Key{r.segment, r.strip, 0, 0};
        }
        const LaneRun &a = l.lanes[r.from], &b = l.lanes[r.to];
        return Key{a.segment, a.strip, b.segment, b.strip + 1};
    };
    std::map<Key, std::uint32_t> now;
    for (std::uint32_t i = 0; i < layout.lanes.size(); ++i) {
        now.emplace(key(layout, i), i);
    }
    std::erase_if(vehicles_, [&](Vehicle& v) {
        const auto at = now.find(key(layout_, v.lane));
        if (at == now.end()) {
            return true;
        }
        const float before = std::max(1.0f, layout_.lanes[v.lane].line.length());
        v.lane = at->second;
        v.s = v.s / before * layout.lanes[v.lane].line.length();
        v.next = kNone;
        v.overtakes = kNone;
        return false;
    });
    std::map<std::uint32_t, Clock> clocks;
    for (std::size_t i = 0; i < clocks_.size(); ++i) {
        clocks[layout_.junctions[i].node] = clocks_[i];
    }
    roads_ = roads;
    layout_ = layout;
    clocks_.assign(layout_.junctions.size(), {});
    for (std::size_t i = 0; i < clocks_.size(); ++i) {
        const Junction& j = layout_.junctions[i];
        if (const auto old = clocks.find(j.node); old != clocks.end() && old->second.phase < std::max(1, j.phases)) {
            clocks_[i] = old->second;
        } else {
            clocks_[i].left = green_of(j, 0);
        }
    }
    metres_ = 0;
    entries_.clear();
    for (std::uint32_t i = 0; i < layout_.lanes.size(); ++i) {
        const LaneRun& l = layout_.lanes[i];
        if (l.segment && !l.line.empty()) {
            metres_ += l.line.length() / kMetre;
            entries_.push_back(i);
        }
    }
    ways_at_.assign(layout_.walk_nodes.size(), {});
    for (std::uint32_t i = 0; i < layout_.walkways.size(); ++i) {
        ways_at_[layout_.walkways[i].a].push_back(i);
        ways_at_[layout_.walkways[i].b].push_back(i);
    }
    std::erase_if(walkers_, [&](Walker& w) {
        if (w.way >= layout_.walkways.size()) {
            return true;
        }
        w.s = std::min(w.s, layout_.walkways[w.way].length);
        return false;
    });
    for (Vehicle& v : vehicles_) {
        place(v);
    }
}

float Preview::green_of(const Junction& j, int phase) const {
    float green = 0;
    for (const Arm& a : j.arms) {
        if (a.phase == phase && a.lanes_in > 0) {
            green = std::max(green, a.green);
        }
    }
    return green > 0 ? green : 15;
}

void Preview::advance_clocks(float dt) {
    for (std::size_t i = 0; i < clocks_.size(); ++i) {
        const Junction& j = layout_.junctions[i];
        if (j.control != model::JunctionControl::Signals || j.phases < 1) {
            continue;
        }
        Clock& c = clocks_[i];
        c.left -= dt;
        if (c.left > 0) {
            continue;
        }
        c.step = (c.step + 1) % 3;
        if (c.step == 0) {
            c.phase = (c.phase + 1) % j.phases;
        }
        c.left = c.step == 0 ? green_of(j, c.phase) : c.step == 1 ? kYellow : kAllRed;
    }
}

Preview::Light Preview::light(std::uint32_t junction, std::uint32_t arm) const {
    if (junction >= layout_.junctions.size() || arm >= layout_.junctions[junction].arms.size()) {
        return Light::None;
    }
    const Junction& j = layout_.junctions[junction];
    if (j.control != model::JunctionControl::Signals || j.arms[arm].lanes_in == 0) {
        return Light::None;
    }
    const Clock& c = clocks_[junction];
    if (j.arms[arm].phase != c.phase || c.step == 2) {
        return Light::Red;
    }
    return c.step == 0 ? Light::Green : Light::Yellow;
}

bool Preview::may_walk(std::uint32_t junction, std::uint32_t arm) const {
    const Junction& j = layout_.junctions[junction];
    if (j.control != model::JunctionControl::Signals || !j.walk_signals) {
        return true;
    }
    // While the arm's own traffic stands, and long enough before it goes.
    const Clock& c = clocks_[junction];
    const bool stands = j.arms[arm].lanes_in == 0 || j.arms[arm].phase != c.phase;
    return stands && c.step == 0 && c.left > 4;
}

bool Preview::usable(const Vehicle& v, std::uint32_t lane) const {
    const LaneRun& l = layout_.lanes[lane];
    return v.kind == Kind::Emergency ? !l.line.empty() : !l.line.empty() && may_drive(roads_, l, v.kind == Kind::Bus);
}

std::uint32_t Preview::choose(const Vehicle& v, std::uint32_t lane) {
    std::vector<std::uint32_t> ways;
    for (const std::uint32_t n : layout_.lanes[lane].next) {
        const LaneRun& l = layout_.lanes[n];
        if (usable(v, n) && (!l.segment ? usable(v, l.to) : true)) {
            ways.push_back(n);
        }
    }
    return ways.empty() ? kNone : ways[std::min(ways.size() - 1, static_cast<std::size_t>(random() * static_cast<float>(ways.size())))];
}

void Preview::spawn() {
    const auto wanted = std::min(kMostVehicles, static_cast<std::size_t>(metres_ / 1000 * density_ + 0.5f));
    if (vehicles_.size() < wanted && !entries_.empty()) {
        const std::uint32_t lane = entries_[std::min(entries_.size() - 1, static_cast<std::size_t>(random() * static_cast<float>(entries_.size())))];
        Vehicle v;
        const float kind = random();
        v.kind = layout_.lanes[lane].kind == LaneKind::Bus ? Kind::Bus
                 : layout_.lanes[lane].kind == LaneKind::Emergency || kind > 0.96f ? Kind::Emergency
                 : kind > 0.92f ? Kind::Bus
                 : kind > 0.78f ? Kind::Truck : Kind::Car;
        v.length = v.kind == Kind::Bus ? 11 * kMetre : v.kind == Kind::Car ? 4.4f * kMetre : 7 * kMetre;
        dress(v);
        const float room = layout_.lanes[lane].line.length();
        v.lane = lane;
        v.s = v.length + random() * std::max(0.0f, room - 2 * v.length);
        v.eager = 0.8f + random() * 0.35f;
        v.tint = static_cast<std::uint8_t>(random() * 255);
        v.speed = units(layout_.lanes[lane].speed) * 0.6f;
        const bool clear = room > v.length * 2 && usable(v, lane) &&
                           std::none_of(vehicles_.begin(), vehicles_.end(), [&](const Vehicle& o) {
                               return o.lane == lane && std::abs(o.s - v.s) < (o.length + v.length) / 2 + 4 * kMetre;
                           });
        if (clear) {
            v.id = ++ids_;
            place(v);
            vehicles_.push_back(v);
        }
    }
    float paved = 0;
    for (const Walkway& w : layout_.walkways) {
        paved += w.length / kMetre;
    }
    if (!layout_.walkways.empty() && walkers_.size() < std::min(kMostWalkers, static_cast<std::size_t>(paved / 1000 * density_ * 1.5f))) {
        Walker w;
        w.way = std::min(static_cast<std::uint32_t>(layout_.walkways.size() - 1),
                         static_cast<std::uint32_t>(random() * static_cast<float>(layout_.walkways.size())));
        if (layout_.walkways[w.way].kind == Walkway::Kind::Pavement) {
            w.back = random() < 0.5f;
            w.s = random() * layout_.walkways[w.way].length;
            w.speed = (1.1f + random() * 0.5f) * kMetre * 0.6f;
            walkers_.push_back(w);
        }
    }
}

// Whether the one whose turn it is not has to wait at the line.
bool Preview::gives_way(const Vehicle& v, float to_line) const {
    if (v.next == kNone || layout_.lanes[v.next].segment) {
        return false;
    }
    const LaneRun& way = layout_.lanes[v.next];
    const Junction& j = layout_.junctions[way.from_junction];
    const Arm& mine = j.arms[way.arm_from];
    const float reach = std::max(0.5f * kMetre, v.speed * v.speed / (2 * kBrake));
    // People on the crossings it drives over.
    for (const Walker& w : walkers_) {
        const Walkway& c = layout_.walkways[w.way];
        if (c.kind == Walkway::Kind::Crossing && c.junction == way.from_junction && !w.waits &&
            (c.arm == way.arm_from || c.arm == way.arm_to)) {
            return true;
        }
    }
    const Light l = light(way.from_junction, way.arm_from);
    if (l == Light::Red || (l == Light::Yellow && to_line > reach)) {
        return true;
    }
    if (!j.ruled()) {
        return false;
    }
    if (mine.rule == model::ApproachRule::Stop && v.waited < 0.8f) {
        return true;
    }
    // Room behind the junction, so that nobody stands in it.
    for (const std::uint32_t o : lanes_[way.to].on) {
        const Vehicle& other = vehicles_[o];
        if (other.s - other.length < v.length + kGapStanding && other.speed < kMetre) {
            return true;
        }
    }
    const bool signals = l != Light::None;
    for (const std::uint32_t c : way.conflicts) {
        const LaneRun& other = layout_.lanes[c];
        if (!lanes_[c].on.empty()) {
            return true; // somebody is in the way now
        }
        const Arm& theirs = j.arms[other.arm_from];
        bool they_first;
        if (signals) {
            // Turning across those who come straight on.
            they_first = light(way.from_junction, other.arm_from) == Light::Green && other.arm_from != way.arm_from &&
                         way.turn != model::kTurnStraight && other.turn == model::kTurnStraight;
        } else if (rank(theirs) != rank(mine)) {
            they_first = rank(theirs) > rank(mine);
        } else {
            // To the right (to the left where traffic keeps left), or straight on before turning.
            const float side = std::remainder(theirs.angle - (mine.angle + 3.14159265f), 6.2831853f);
            const bool facing = std::abs(side) < 0.6f;
            they_first = facing ? way.turn != model::kTurnStraight && other.turn == model::kTurnStraight
                                : (roads_.left_hand ? side > 0 : side < 0);
            if (j.control == model::JunctionControl::AllWayStop || j.control == model::JunctionControl::None) {
                they_first = false; // first come
            }
        }
        for (const std::uint32_t o : lanes_[other.from].on) {
            const Vehicle& them = vehicles_[o];
            if (them.next != c) {
                continue;
            }
            const float left = layout_.lanes[other.from].line.length() - them.s;
            const bool soon = left < std::max(6 * kMetre, them.speed * 3.5f);
            const bool been_longer = them.queued > v.queued || (them.queued == v.queued && them.id < v.id);
            // When everyone waits for someone, whoever has waited longest goes. In front of one that
            // still comes on only after a long time, and if that one can brake for it.
            const bool stands = them.speed < kMetre;
            const bool my_turn = !been_longer && (stands ? v.waited > 4 : v.waited > 20 && left > them.speed * them.speed / kBrake);
            if (soon && (they_first ? !my_turn : !signals && left < kMetre && been_longer && rank(theirs) == rank(mine))) {
                return true;
            }
        }
    }
    return false;
}

void Preview::place(Vehicle& v) const {
    const LaneRun& l = layout_.lanes[v.lane];
    const float middle = v.s - v.length / 2;
    Vec2 p = l.line.point(middle), d = l.line.direction(middle);
    if (middle < 0) {
        p = p + d * middle;
    }
    p = p + right_of(d) * v.side;
    v.heading = std::atan2(d.y, d.x) - (v.side_to - v.side) / (6 * kMetre);
    float z = l.points.empty() ? 0 : l.points.front().z;
    if (l.points.size() == l.line.points().size() && l.points.size() >= 2) {
        const std::size_t i = l.line.index(middle);
        const float t = (middle - l.line.at(i)) / std::max(1e-3f, l.line.at(i + 1) - l.line.at(i));
        v.pitch = std::atan2(l.points[i + 1].z - l.points[i].z, std::max(1.0f, l.line.at(i + 1) - l.line.at(i)));
        z = std::lerp(l.points[i].z, l.points[i + 1].z, std::clamp(t, 0.0f, 1.0f));
    }
    v.position = {p.x, p.y, z};
}

void Preview::step(float seconds) {
    if (layout_.lanes.empty()) {
        return;
    }
    const float dt = std::clamp(seconds, 0.0f, 0.1f);
    advance_clocks(dt);
    spawn_wait_ -= dt;
    if (spawn_wait_ <= 0) {
        spawn();
        spawn_wait_ = 0.15f;
    }
    lanes_.resize(layout_.lanes.size());
    for (LaneState& l : lanes_) {
        l.on.clear();
    }
    for (std::uint32_t i = 0; i < vehicles_.size(); ++i) {
        vehicles_[i].queued = vehicles_[i].waited;
        lanes_[vehicles_[i].lane].on.push_back(i);
    }
    for (LaneState& l : lanes_) {
        std::sort(l.on.begin(), l.on.end(), [&](std::uint32_t a, std::uint32_t b) { return vehicles_[a].s > vehicles_[b].s; });
    }
    std::vector<std::uint32_t> gone;
    for (std::uint32_t i = 0; i < vehicles_.size(); ++i) {
        Vehicle& v = vehicles_[i];
        const LaneRun& l = layout_.lanes[v.lane];
        const float whole = l.line.length(), left = whole - v.s;
        if (v.next == kNone) {
            v.next = l.segment ? choose(v, v.lane) : l.to;
        }
        float want = units(l.speed) * (v.kind == Kind::Emergency ? 1.25f : v.eager);
        if (l.segment) {
            const SegmentShape& shape = *layout_.shape(l.segment);
            const float t = shape.line.nearest(l.line.point(v.s)).s / std::max(1.0f, shape.line.length());
            want = units(speed_at(*roads_.segment(l.segment), l.direction, t)) * (v.kind == Kind::Emergency ? 1.25f : v.eager);
        }
        // Slower for what comes: a turn.
        if (v.next != kNone) {
            const float there = units(layout_.lanes[v.next].speed);
            want = std::min(want, std::sqrt(there * there + 2 * kBrake * 0.5f * std::max(0.0f, left)));
        }
        // The one in front, here or on the next lanes.
        float gap = 1e30f, their_speed = 0;
        std::uint32_t leader = kNone;
        const auto& on = lanes_[v.lane].on;
        for (const std::uint32_t o : on) {
            if (o == i || vehicles_[o].s <= v.s || o == v.overtakes) {
                continue;
            }
            // One that has pulled out is no longer in this lane.
            if (std::abs(vehicles_[o].side - v.side) > 1.8f * kMetre) {
                continue;
            }
            if (const float g = vehicles_[o].s - vehicles_[o].length - v.s; g < gap) {
                gap = g;
                their_speed = vehicles_[o].speed;
                leader = o;
            }
        }
        std::uint32_t ahead = v.next;
        float base = left;
        for (int hop = 0; hop < 2 && ahead != kNone && gap > 1e29f && base < 60 * kMetre; ++hop) {
            for (const std::uint32_t o : lanes_[ahead].on) {
                if (o == i) {
                    continue;
                }
                if (const float g = base + vehicles_[o].s - vehicles_[o].length; g < gap) {
                    gap = g;
                    their_speed = vehicles_[o].speed;
                }
            }
            base += layout_.lanes[ahead].line.length();
            ahead = layout_.lanes[ahead].segment ? kNone : layout_.lanes[ahead].to;
        }
        bool at_line = false;
        if (l.segment && v.next != kNone && left < std::max(25 * kMetre, v.speed * 3) && gives_way(v, left)) {
            if (left < gap) {
                gap = left + kGapStanding * 0.8f; // to stand at the line, not two metres before it
                their_speed = 0;
            }
            at_line = left < 2 * kMetre && v.speed < 0.5f * kMetre;
        }
        v.waited = at_line || (l.segment && left < 2 * kMetre && v.speed < 0.5f * kMetre) ? v.waited + dt : v.speed > kMetre ? 0 : v.waited;
        // Overtaking, or over to the next lane.
        if (v.overtakes == kNone && std::abs(v.side) < 1 && leader != kNone && l.pass != 0 && l.segment &&
            v.kind != Kind::Bus && v.kind != Kind::Truck && gap < 25 * kMetre && their_speed < want * 0.75f && left > 70 * kMetre) {
            const SegmentShape& shape = *layout_.shape(l.segment);
            const float t = shape.line.nearest(l.line.point(v.s)).s / std::max(1.0f, shape.line.length());
            bool free = overtaking_at(*roads_.segment(l.segment), l.direction, t) && their_speed > kMetre;
            for (std::uint32_t o = 0; o < layout_.lanes.size() && free; ++o) {
                const LaneRun& other = layout_.lanes[o];
                if (other.segment != l.segment || o == v.lane) {
                    continue;
                }
                const float apart = shape.section.middle(other.strip) - shape.section.middle(l.strip);
                if (std::abs(apart * static_cast<float>(l.direction) - l.pass) > 5) {
                    continue; // not the lane it would use
                }
                for (const std::uint32_t k : lanes_[o].on) {
                    const Vehicle& them = vehicles_[k];
                    const bool against = other.direction != l.direction;
                    const float there = against ? whole - them.s : them.s;
                    const float d = there - v.s;
                    free = free && (against ? d < -10 * kMetre || d > 110 * kMetre : std::abs(d) > 14 * kMetre);
                }
            }
            if (free) {
                v.overtakes = leader;
                v.side_to = l.pass;
            }
        }
        if (v.overtakes != kNone) {
            const Vehicle* other = v.overtakes < vehicles_.size() ? &vehicles_[v.overtakes] : nullptr;
            const bool past = !other || other->lane != v.lane || v.s - v.length > other->s + 4 * kMetre;
            if (past || left < 30 * kMetre) {
                v.overtakes = kNone;
                v.side_to = 0;
            } else {
                want *= 1.2f;
            }
        }
        const float slide = 2.2f * kMetre * dt * std::min(1.0f, v.speed / (3 * kMetre));
        v.side += std::clamp(v.side_to - v.side, -slide, slide);
        // The intelligent driver model.
        const float closing = v.speed - their_speed;
        const float wish = kGapStanding + std::max(0.0f, v.speed * kHeadway + v.speed * closing / (2 * std::sqrt(kAccelerate * kBrake)));
        const float near = gap < 1e29f ? wish / std::max(0.2f * kMetre, gap) : 0;
        const float ratio = v.speed / std::max(1.0f, want);
        const float a = kAccelerate * (1 - std::pow(ratio, 4.0f) - near * near);
        v.braking = a < -0.4f * kAccelerate;
        v.speed = std::max(0.0f, v.speed + std::max(a, -3 * kBrake) * dt);
        v.s += std::min(v.speed * dt, std::max(0.0f, gap - 0.3f * kMetre));
        while (v.s > layout_.lanes[v.lane].line.length()) {
            if (v.next == kNone) {
                gone.push_back(i);
                break;
            }
            v.s -= layout_.lanes[v.lane].line.length();
            v.lane = v.next;
            v.waited = 0;
            v.side = v.side_to = 0;
            v.overtakes = kNone;
            v.next = layout_.lanes[v.lane].segment ? choose(v, v.lane) : layout_.lanes[v.lane].to;
        }
        place(v);
    }
    // The last one moves into the free place, and those who were overtaking either look again.
    std::sort(gone.rbegin(), gone.rend());
    for (const std::uint32_t i : gone) {
        vehicles_[i] = vehicles_.back();
        vehicles_.pop_back();
    }
    if (!gone.empty()) {
        for (Vehicle& v : vehicles_) {
            v.overtakes = kNone;
            v.side_to = 0;
        }
    }
    for (Walker& w : walkers_) {
        const Walkway* way = &layout_.walkways[w.way];
        // To the kerb: is it their turn, and has whoever comes a chance to stop?
        const auto free_to_cross = [&](const Walkway& c) {
            if (!may_walk(c.junction, c.arm)) {
                return false;
            }
            const Junction& j = layout_.junctions[c.junction];
            for (const Vehicle& v : vehicles_) {
                const LaneRun& l = layout_.lanes[v.lane];
                if (!l.segment && l.from_junction == c.junction && (l.arm_to == c.arm || l.arm_from == c.arm)) {
                    return false;
                }
                const float left = l.line.length() - v.s;
                if (l.segment == j.arms[c.arm].segment && l.to_junction == c.junction &&
                    left < v.speed * v.speed / (2 * kBrake) + 0.5f * kMetre && v.speed > kMetre) {
                    return false;
                }
            }
            return true;
        };
        if (w.waits) {
            w.waits = !free_to_cross(*way);
        }
        if (!w.waits) {
            w.s += w.speed * dt * (way->kind == Walkway::Kind::Crossing ? 1.2f : 1.0f);
        }
        if (w.s >= way->length) {
            const std::uint32_t node = w.back ? way->a : way->b;
            const auto& ways = ways_at_[node];
            std::uint32_t next = w.way;
            if (ways.size() > 1) {
                do {
                    next = ways[std::min(ways.size() - 1, static_cast<std::size_t>(random() * static_cast<float>(ways.size())))];
                } while (next == w.way);
            }
            w.way = next;
            way = &layout_.walkways[next];
            w.back = way->a != node;
            w.s = 0;
            w.waits = way->kind == Walkway::Kind::Crossing;
        }
        float at = w.back ? way->length - w.s : w.s;
        for (std::size_t i = 0; i + 1 < way->points.size(); ++i) {
            const Vec3 a = way->points[i], b = way->points[i + 1];
            const float d = distance(flat(a), flat(b));
            if (at <= d || i + 2 == way->points.size()) {
                const float t = std::clamp(at / std::max(1e-3f, d), 0.0f, 1.0f);
                w.position = {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t)};
                break;
            }
            at -= d;
        }
    }
}

} // namespace oe::roads

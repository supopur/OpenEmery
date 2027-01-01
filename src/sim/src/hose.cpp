// What mods add to hoses: settings per hose and per piece, points set by scripts, collisions with
// the map, pressure running along the hose and the surge of the water rushing in, and hoses without a
// holder (hose.hpp; docs/sim.md "Hose shape, pressure and collisions").
#include "oe/sim/hose.hpp"
#include "oe/sim/rules.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/sim/vec.hpp"

#include "vehicle_geometry.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <type_traits>

namespace oe::sim {
namespace {

constexpr float kGroundFollow = 40; // the most a moved point follows the ground up or down
constexpr float kFar = 1.0e6f; // no point lies farther from the origin, per axis
constexpr float kSurgeBar = 8;      // pressure of a full surge
constexpr float kSurgeSpread = 70000; // how fast bends relax, square units a second
constexpr float kSurgeSpeed = 500;  // units a second a point is moved by one at most
constexpr std::uint32_t kVehicleInterval = 10; // ticks between looks at the standing vehicles

struct Setting {
    const char* name;
    float (*get)(const HoseTuning&);
    void (*set)(HoseTuning&, float);
};

#define OE_HOSE(field)                                                                                             \
    Setting {                                                                                                      \
        #field, [](const HoseTuning& t) { return static_cast<float>(t.field); },                                   \
            [](HoseTuning& t, float v) {                                                                           \
                using T = decltype(t.field);                                                                       \
                if constexpr (std::is_same_v<T, bool>) {                                                           \
                    t.field = v != 0;                                                                              \
                } else {                                                                                           \
                    t.field = static_cast<T>(v);                                                                   \
                }                                                                                                  \
            }                                                                                                      \
    }

constexpr Setting kSettings[] = {
    OE_HOSE(point_spacing), OE_HOSE(max_points),     OE_HOSE(smoothing),        OE_HOSE(width),
    OE_HOSE(draw_spacing),  OE_HOSE(draw_samples),   OE_HOSE(tube_sides),       OE_HOSE(curve),
    OE_HOSE(flat_height),   OE_HOSE(round_bar),      OE_HOSE(pressure),         OE_HOSE(source_bar),
    OE_HOSE(fill_speed),    OE_HOSE(drain_seconds),  OE_HOSE(friction),         OE_HOSE(kink_angle),
    OE_HOSE(kink_loss),     OE_HOSE(nozzle_bar),     OE_HOSE(surge),            OE_HOSE(surge_straighten),
    OE_HOSE(surge_jerk),    OE_HOSE(surge_seconds),
    OE_HOSE(collide),       OE_HOSE(collide_vehicles), OE_HOSE(collide_margin), OE_HOSE(collide_height),
};
#undef OE_HOSE

struct SegmentSetting {
    const char* name;
    float HoseSegment::* field;
    float min, max;
    bool automatic; // -1 is allowed: as the hose
    bool whole;
};
constexpr SegmentSetting kSegmentSettings[] = {
    {"width", &HoseSegment::width, 0, 100, false, false},
    {"roundness", &HoseSegment::roundness, 0, 1, true, false},
    {"pressure", &HoseSegment::pressure, 0, 100, true, false},
    {"valve", &HoseSegment::valve, 0, 1, false, false},
    {"loss", &HoseSegment::loss, 0, 100, false, false},
    {"friction", &HoseSegment::friction, 0, 100, true, false},
    {"straighten", &HoseSegment::straighten, 0, 1, true, false},
    {"jerk", &HoseSegment::jerk, 0, 200, true, false},
    {"color", &HoseSegment::color, 0, 16777215, true, true},
    {"collide", &HoseSegment::collide, 0, 1, true, true},
};

const SegmentSetting* find_segment_setting(std::string_view name) {
    const auto it = std::ranges::find_if(kSegmentSettings, [&](const auto& s) { return name == s.name; });
    return it == std::end(kSegmentSettings) ? nullptr : &*it;
}

bool sane(Vec3 v) {
    return std::abs(v.x) < kFar && std::abs(v.y) < kFar && std::abs(v.z) < kFar; // false for NaN
}

float distance3(Vec3 a, Vec3 b) {
    return std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
}

float cross_xy(Vec3 a, Vec3 b) {
    return a.x * b.y - a.y * b.x;
}

Vec3 turned(float heading, Vec3 v) {
    const float c = std::cos(heading), s = std::sin(heading);
    return {v.x * c - v.y * s, v.x * s + v.y * c, v.z};
}

// Into the obstacle's own axes and back.
Vec3 local(const Obstacle& o, Vec3 p) {
    return turned(-o.heading, {p.x - o.x, p.y - o.y, p.z});
}
Vec3 world_point(const Obstacle& o, Vec3 p) {
    const Vec3 v = turned(o.heading, p);
    return {v.x + o.x, v.y + o.y, p.z};
}

bool inside(const Obstacle& o, Vec3 p) {
    const Vec3 q = local(o, p);
    return std::abs(q.x) < o.half_length && std::abs(q.y) < o.half_width;
}

// Where along a..b (0..1) the way enters the obstacle; nothing if it only touches it.
std::optional<float> entry(const Obstacle& o, Vec3 a, Vec3 b) {
    const Vec3 p = local(o, a), q = local(o, b);
    float t0 = 0, t1 = 1;
    for (const auto& [from, to, half] :
         {std::array{p.x, q.x, o.half_length}, std::array{p.y, q.y, o.half_width}}) {
        const float d = to - from;
        if (std::abs(d) < 1e-5f) {
            if (std::abs(from) >= half) return std::nullopt;
            continue;
        }
        const float u = (-half - from) / d, v = (half - from) / d;
        t0 = std::max(t0, std::min(u, v));
        t1 = std::min(t1, std::max(u, v));
    }
    return t1 - t0 > 1e-4f ? std::optional(t0) : std::nullopt;
}

// Out of the obstacle over its nearest side, a little beyond so that it no longer counts as inside.
Vec3 pushed_out(const Obstacle& o, Vec3 p) {
    Vec3 q = local(o, p);
    const float dx = o.half_length - std::abs(q.x), dy = o.half_width - std::abs(q.y);
    if (dx < dy) {
        q.x = std::copysign(o.half_length + 0.5f, q.x);
    } else {
        q.y = std::copysign(o.half_width + 0.5f, q.y);
    }
    return world_point(o, q);
}

// The shorter way from a to b round the obstacle: the corners passed, in order.
std::vector<Vec3> way_round(const Obstacle& o, Vec3 a, Vec3 b) {
    const Vec3 ab = b - a;
    std::vector<Vec3> best;
    float best_length = 0;
    for (const float side : {1.0f, -1.0f}) {
        std::vector<Vec3> corners;
        for (const auto& [sx, sy] : {std::pair{1.f, 1.f}, std::pair{1.f, -1.f}, std::pair{-1.f, 1.f},
                                     std::pair{-1.f, -1.f}}) {
            const Vec3 c = world_point(o, {sx * (o.half_length + 0.5f), sy * (o.half_width + 0.5f), 0});
            if (cross_xy(ab, c - a) * side > 0) corners.push_back(c);
        }
        const auto along = [&](Vec3 c) { return (c.x - a.x) * ab.x + (c.y - a.y) * ab.y; };
        std::ranges::sort(corners, [&](Vec3 x, Vec3 y) { return along(x) < along(y); });
        corners.push_back(b);
        // Only the corners on the outer side of the line: a tight string.
        std::vector<Vec3> hull{a};
        for (const Vec3 c : corners) {
            while (hull.size() > 1 && cross_xy(hull.back() - hull[hull.size() - 2], c - hull.back()) * side >= 0) {
                hull.pop_back();
            }
            hull.push_back(c);
        }
        float length = 0;
        for (std::size_t i = 1; i < hull.size(); ++i) length += distance_xy(hull[i - 1], hull[i]);
        if (hull.size() > 2 && (best.empty() || length < best_length)) {
            best.assign(hull.begin() + 1, hull.end() - 1);
            best_length = length;
        }
    }
    return best;
}

// The bore of a hose in metres.
float bore(HoseSize size) {
    return size == HoseSize::B ? 0.075f : size == HoseSize::D ? 0.025f : 0.042f;
}

} // namespace

// --- Settings ------------------------------------------------------------------------

std::optional<std::uint8_t> find_hose_setting(std::string_view name) {
    for (std::size_t i = 0; i < std::size(kSettings); ++i) {
        if (name == kSettings[i].name) return static_cast<std::uint8_t>(i);
    }
    return std::nullopt;
}

float hose_setting(const HoseTuning& tuning, std::uint8_t setting) {
    return setting < std::size(kSettings) ? kSettings[setting].get(tuning) : 0;
}

void set_hose_setting(HoseTuning& tuning, std::uint8_t setting, float value) {
    if (setting < std::size(kSettings)) kSettings[setting].set(tuning, value);
}

bool valid_segment_value(std::string_view name, float value) {
    const auto* s = find_segment_setting(name);
    return s && std::isfinite(value) &&
           ((s->automatic && value == -1) || (value >= s->min && value <= s->max)) &&
           (!s->whole || value == std::floor(value));
}

bool set_segment_value(HoseSegment& segment, std::string_view name, float value) {
    if (!valid_segment_value(name, value)) return false;
    segment.*find_segment_setting(name)->field = value;
    return true;
}

std::optional<float> segment_value(const HoseSegment& segment, std::string_view name) {
    const auto* s = find_segment_setting(name);
    return s ? std::optional(segment.*(s->field)) : std::nullopt;
}

void Simulation::tune_hose(Hose& hose) const {
    hose.tuning = setup_.hoses.line;
    for (const auto& [setting, value] : hose.overrides) set_hose_setting(hose.tuning, setting, value);
    hose.part_collides = std::ranges::any_of(hose.segments, [](const HoseSegment& s) { return s.collide > 0; });
    hose.dirty = true;
}

const Hose* Simulation::hose(std::uint32_t id) const {
    const auto it = std::ranges::find(hoses_, id, &Hose::id);
    return it == hoses_.end() ? nullptr : &*it;
}

float Simulation::hose_reach(const Hose& hose) const {
    return hose.metres > 0 || hose.size != HoseSize::None ? hose.metres / fire_.params().metres_per_unit
                                                          : std::max(1.0f, setup_.hoses.hose_length);
}

std::optional<Vec3> Simulation::hose_end(const Hose& hose) const {
    if (hose.loose) {
        const auto& end = hose.ends[1];
        if (!end.object) return end.offset;
        const auto slot = world_.slot(end.object);
        if (slot == World::kNoSlot) return std::nullopt;
        const auto* m = world_.mover(end.object);
        return world_.position(slot) + turned(m ? m->heading : heading_of(world_.rotation(slot)), end.offset);
    }
    if (const auto* receiver = aerial(hose.holder); receiver && hose.size == HoseSize::B) return receiver->inlet;
    const auto slot = world_.slot(hose.holder);
    if (slot == World::kNoSlot) return std::nullopt;
    const auto flags = world_.flags(slot);
    const Vec3 holder = world_.position(slot);
    // Indoors or in a vehicle it lies to the door.
    if (flags & (kInHouse | kInVehicle)) return hose.path.empty() ? holder : hose.path.back();
    if (!(flags & kHidden) || hose.size != HoseSize::None) return holder;

    // Splitter scripts leave the hidden hose holder beside the inlet and store
    // the fixture's ID on it. User data alone is arbitrary, so require a nearby
    // wheelless distributor with its body mounted as a single decorative door.
    const int link = world_.user_data(slot);
    if (link <= 0) return holder;
    const ObjectId fixture{static_cast<std::uint32_t>(link)};
    const auto target = world_.slot(fixture);
    if (fixture == hose.source || target == World::kNoSlot || world_.kind(target) != ObjectKind::Vehicle ||
        (world_.flags(target) & (kHidden | kUnplaced | kInVehicle))) return holder;
    const auto* u = unit(fixture);
    if (!u || u->wheels || u->connectors.size() < 2 || u->doors.size() != 1 ||
        u->doors.front().use != model::DoorUse::None) return holder;

    // The numbered connectors are outlets. Project the stand-in onto the
    // body's inlet axis, overlapping the coupling slightly to close the seam.
    const auto& body = u->doors.front();
    const float heading = heading_of(world_.rotation(target));
    const Vec3 mount = world_.position(target) + turned(heading, body.position);
    if (distance3(holder, mount) > 50) return holder;
    Vec3 axis = turned(heading, body.front);
    axis.z = 0;
    const float flat = length_xy(axis);
    if (flat < 0.5f) return holder;
    axis = axis * (1 / flat);
    const Vec3 delta = holder - mount;
    const float along = delta.x * axis.x + delta.y * axis.y;
    if (!(along > 0 && along <= 40)) return holder;
    return mount + axis * std::max(0.0f, along - 3.0f);
}

float Simulation::hose_laid(const Hose& hose) const {
    const auto start = hose_start(hose), end = hose_end(hose);
    if (!start || !end) return 0;
    float length = 0;
    Vec3 last = *start;
    for (const Vec3& p : hose.path) {
        length += distance_xy(last, p);
        last = p;
    }
    return length + distance_xy(last, *end);
}

// --- Points --------------------------------------------------------------------------

// Pieces for points that were added or cut off at the end; the holder's piece stays the last one.
void Simulation::sync_segments(Hose& hose) {
    const std::size_t wanted = hose.path.size() + 1;
    auto& s = hose.segments;
    if (s.empty()) s.resize(1);
    if (s.size() > wanted) {
        for (std::size_t i = wanted - 1; i + 1 < s.size(); ++i) s.back().take_fittings(s[i]);
        s.erase(s.begin() + static_cast<std::ptrdiff_t>(wanted - 1), s.end() - 1);
    } else if (s.size() < wanted) {
        HoseSegment laid; // new hose, with the water that was in the piece it came from
        laid.fill = s.back().fill;
        laid.bar = s.back().bar;
        laid.still = s.back().still;
        const std::size_t first = s.size() - 1;
        s.insert(s.end() - 1, wanted - s.size(), laid);
        s[first].take_fittings(s.back());
        s.back().clear_fittings();
    }
}

void Simulation::insert_hose_point(Hose& hose, std::size_t index, Vec3 point) {
    sync_segments(hose);
    index = std::min(index, hose.path.size());
    const auto at = static_cast<std::ptrdiff_t>(index);
    const HoseSegment half = hose.segments[index].copy(); // both halves keep the look and the water
    hose.path.insert(hose.path.begin() + at, point);
    hose.segments[index].clear_fittings();
    hose.segments.insert(hose.segments.begin() + at, half);
}

void Simulation::erase_hose_points(Hose& hose, std::size_t from, std::size_t to) {
    sync_segments(hose);
    to = std::min(to, hose.path.size());
    if (from >= to) return;
    const auto a = static_cast<std::ptrdiff_t>(from), b = static_cast<std::ptrdiff_t>(to);
    for (std::size_t i = from; i < to; ++i) hose.segments[to].take_fittings(hose.segments[i]);
    hose.path.erase(hose.path.begin() + a, hose.path.begin() + b);
    hose.segments.erase(hose.segments.begin() + a, hose.segments.begin() + b);
}

bool Simulation::drop_corners(Hose& hose, std::size_t from) {
    sync_segments(hose);
    std::size_t n = std::min(from, hose.path.size());
    for (std::size_t i = n; i < hose.path.size(); ++i) {
        if (hose.segments[i].corner) {
            hose.segments[i + 1].take_fittings(hose.segments[i]);
            continue;
        }
        hose.path[n] = hose.path[i];
        hose.segments[n] = hose.segments[i];
        ++n;
    }
    if (n == hose.path.size()) return false;
    hose.segments[n] = hose.segments.back();
    hose.path.resize(n);
    hose.segments.resize(n + 1);
    return true;
}

void Simulation::measure_hose(Hose& hose, Vec3 start, Vec3 end, std::size_t from) {
    const auto point = [&](std::size_t i) { return i < hose.path.size() ? hose.path[i] : end; };
    const float straight = std::cos(hose.tuning.kink_angle * kPi / 180);
    Vec3 last = from == 0 ? start : point(from - 1);
    Vec3 before = from < 2 ? start : point(from - 2);
    for (std::size_t i = from; i < hose.segments.size(); ++i) {
        HoseSegment& s = hose.segments[i];
        const Vec3 p = point(i);
        s.length = distance3(last, p);
        s.rise = p.z - last.z;
        s.kink = false;
        if (hose.tuning.kink_angle > 0) {
            const Vec3 a = last - before, b = p - last;
            const float both = length_xy(a) * length_xy(b);
            s.kink = both > 1 && a.x * b.x + a.y * b.y < straight * both;
        }
        before = last;
        last = p;
    }
}

Vec3 Simulation::settle_hose(Vec3 was, Vec3 now) const {
    // It stays on the level it was: only a point that lay on the ground follows the ground, and
    // never up or down a step (a floor, a bridge).
    const float ground = ground_height_near({now.x, now.y, was.z});
    const bool on_ground = std::abs(was.z - ground_height_near(was)) < 5;
    now.z = on_ground && std::abs(ground - was.z) < kGroundFollow ? ground : was.z;
    return now;
}

// --- Collisions ------------------------------------------------------------------------

// Standing vehicles as obstacles, looked at every few ticks. Only hoses that lie where one came to
// stand or drove off are laid again.
void Simulation::refresh_hose_vehicles() {
    if (tick_ % kVehicleInterval != 0) return;
    const auto minds = [](const Hose& h) {
        return h.tuning.collide_vehicles && (h.tuning.collide || h.part_collides);
    };
    if (std::ranges::none_of(hoses_, minds)) {
        if (!hose_boxes_.empty()) {
            hose_boxes_.clear();
            hose_vehicles_.clear();
        }
        return;
    }
    hose_near_.clear();
    for (const Mover& m : world_.movers()) {
        if (!m.ground_vehicle() || m.speed != 0 || (world_.flags(m.slot) & (kHidden | kUnplaced))) continue;
        Obstacle box = vehicle_box(world_.position(m.slot), m.heading, m.params);
        box.id = m.id;
        hose_near_.push_back(box);
    }
    std::ranges::sort(hose_near_, {}, &Obstacle::id);
    const auto same = [](const Obstacle& a, const Obstacle& b) {
        return a.id == b.id && a.x == b.x && a.y == b.y && a.z_min == b.z_min && a.heading == b.heading;
    };
    std::vector<Obstacle> changed;
    auto was = hose_boxes_.begin();
    for (const Obstacle& now : hose_near_) {
        while (was != hose_boxes_.end() && was->id < now.id) changed.push_back(*was++);
        const bool known = was != hose_boxes_.end() && was->id == now.id;
        if (known && same(*was, now)) {
            ++was;
            continue;
        }
        changed.push_back(now);
        if (known) changed.push_back(*was++);
    }
    changed.insert(changed.end(), was, hose_boxes_.end());
    if (changed.empty()) return;
    std::swap(hose_boxes_, hose_near_);
    hose_vehicles_.clear();
    for (const Obstacle& o : hose_boxes_) hose_vehicles_.add(o);
    for (Hose& h : hoses_) {
        if (!minds(h) || h.dirty) continue;
        const float room = h.tuning.collide_margin + h.tuning.width;
        h.dirty = std::ranges::any_of(changed, [&](const Obstacle& o) {
            const float r = o.half_length + o.half_width + room;
            return o.x + r > h.around.min.x && o.x - r < h.around.max.x && o.y + r > h.around.min.y &&
                   o.y - r < h.around.max.y;
        });
    }
}

void Simulation::hose_obstacles(const Hose& hose, Vec3 a, Vec3 b, bool first,
                                std::vector<Obstacle>& out) const {
    const HoseTuning& t = hose.tuning;
    out.clear();
    const Vec3 middle = lerp(a, b, 0.5f);
    const float room = t.collide_margin + t.width * 0.5f;
    const float radius = distance_xy(a, b) * 0.5f + room;
    const float low = std::min(a.z, b.z), high = std::max(a.z, b.z);
    const ObjectId source = hose.loose ? hose.ends[0].object : hose.source;
    const ObjectId target = hose.loose ? hose.ends[1].object : hose.holder;
    const auto add = [&](Obstacle o) {
        // The hose comes out of its source and may run to the middle of what it ends at.
        if ((first && o.id == source && source) || (o.id == target && target) || o.z_max <= low + 5 ||
            o.z_min >= high + t.collide_height) {
            return;
        }
        o.half_length += room;
        o.half_width += room;
        const bool known = std::ranges::any_of(out, [&](const Obstacle& k) {
            return k.id == o.id && k.x == o.x && k.y == o.y && k.half_length == o.half_length &&
                   k.half_width == o.half_width;
        });
        if (!known) out.push_back(o);
    };
    static_obstacles_.near(middle.x, middle.y, radius, add);
    if (t.collide_vehicles) hose_vehicles_.near(middle.x, middle.y, radius, add);
}

// Every point out of what it lies in, then round what the way between two points crosses. `all`:
// also where collisions are switched off.
bool Simulation::collide_hose(Hose& hose, Vec3 start, Vec3 end, std::size_t from, bool all) {
    sync_segments(hose);
    bool moved = false;
    const auto wants = [&](std::size_t segment) {
        const float own = hose.segments[segment].collide;
        return own < 0 ? all || hose.tuning.collide : own > 0;
    };
    std::vector<Obstacle>& near = hose_near_; // kept for its memory
    for (std::size_t i = from; i < hose.path.size(); ++i) {
        if (hose.segments[i].pinned || !wants(i)) continue;
        const Vec3 was = hose.path[i];
        Vec3 p = was;
        hose_obstacles(hose, p, p, false, near);
        // Out of one may be into its neighbour.
        for (int round = 0; round < 4; ++round) {
            const auto in = std::ranges::find_if(near, [&](const Obstacle& o) { return inside(o, p); });
            if (in == near.end()) break;
            p = pushed_out(*in, p);
            if (distance_xy(p, was) > 1) hose_obstacles(hose, p, was, false, near);
        }
        if (p.x != was.x || p.y != was.y) {
            hose.path[i] = settle_hose(was, p);
            moved = true;
        }
    }
    constexpr std::size_t kMaxCorners = 64;
    std::size_t added = 0;
    for (std::size_t i = from; i <= hose.path.size() && added < kMaxCorners;) {
        if (!wants(i)) {
            ++i;
            continue;
        }
        const Vec3 a = i == 0 ? start : hose.path[i - 1];
        const Vec3 b = i == hose.path.size() ? end : hose.path[i];
        hose_obstacles(hose, a, b, i == 0, near);
        const Obstacle* hit = nullptr;
        float nearest = 2;
        Vec3 way_from = a, way_to = b;
        for (const Obstacle& o : near) {
            // An end inside (a holder close to a wall): the way leads to the side nearest to it.
            const Vec3 a_out = inside(o, a) ? pushed_out(o, a) : a, b_out = inside(o, b) ? pushed_out(o, b) : b;
            if (const auto at = entry(o, a_out, b_out); at && *at < nearest) {
                nearest = *at;
                hit = &o;
                way_from = a_out;
                way_to = b_out;
            }
        }
        if (!hit) {
            ++i;
            continue;
        }
        const std::vector<Vec3> corners = way_round(*hit, way_from, way_to);
        if (corners.empty() || hose.path.size() + corners.size() > kMaxHosePoints) {
            ++i;
            continue;
        }
        const float whole = std::max(distance_xy(a, b), 1.0f);
        std::size_t at = i;
        for (Vec3 c : corners) {
            c.z = lerp(a, b, std::min(1.0f, distance_xy(a, c) / whole)).z;
            const float ground = ground_height_near(c);
            if (std::abs(c.z - ground) < kGroundFollow) c.z = ground;
            insert_hose_point(hose, at, c);
            hose.segments[at].corner = true;
            ++at;
        }
        // The first new piece is looked at again: something else may stand in its way.
        added += corners.size();
    }
    return moved || added > 0;
}

void Simulation::shape_hose(Hose& hose, Vec3 start, Vec3 end, float length) {
    const bool started = start != hose.laid_from;
    if (!hose.dirty && !started && end == hose.laid_to) {
        // Pulled tight round a corner it may never lie quite still.
        if (!hose.restless || ++hose.tries > 8) return;
    } else {
        hose.tries = 0;
    }
    const bool collides = hose.tuning.collide || hose.part_collides;
    const bool whole = hose.dirty || started;
    // While only the holder moves, only the end of the hose is laid again.
    if (whole || !collides) hose.settled = 0;
    bool changed = whole;
    if (collides || whole) changed |= drop_corners(hose, hose.settled);
    sync_segments(hose);
    const std::size_t laid = lay_hose(hose, start, end, length);
    hose.restless = laid != kNoHosePoint;
    changed |= hose.restless;
    std::size_t from = std::min({laid, whole ? 0 : hose.path.size(), hose.path.size()});
    if (collides) {
        hose.shaped = true;
        from = std::min(from, hose.settled);
        changed |= drop_corners(hose, from); // the hose was pulled straighter, corners and all
        changed |= collide_hose(hose, start, end, from, false);
        hose.settled = 0;
        for (std::size_t i = hose.path.size(); i-- > 0 && hose.settled == 0;) {
            if (!hose.segments[i].corner) hose.settled = i + 1;
        }
    }
    measure_hose(hose, start, end, from);
    hose.around = {start, start};
    const auto take = [&](Vec3 p) {
        hose.around.min = {std::min(hose.around.min.x, p.x), std::min(hose.around.min.y, p.y), 0};
        hose.around.max = {std::max(hose.around.max.x, p.x), std::max(hose.around.max.y, p.y), 0};
    };
    for (const Vec3& p : hose.path) take(p);
    take(end);
    hose.dirty = hose.steady = false;
    hose.laid_from = start;
    hose.laid_to = end;
    if (changed) {
        ++hose.version;
        dress_hose(hose);
    }
}

// --- Pressure --------------------------------------------------------------------------

float Simulation::hose_source_bar(const Hose& hose) const {
    if (hose.size != HoseSize::None) {
        const auto* tank = water_tank(hose.source);
        return tank && water_available(hose) ? tank->pressure : 0;
    }
    const ObjectId source = hose.loose ? hose.ends[0].object : hose.source;
    if (const auto node = supply_.nodes.find(source); node != supply_.nodes.end()) {
        return node->second.charged ? node->second.head : 0;
    }
    return hose.tuning.source_bar;
}

void Simulation::hose_pressure(Hose& hose) {
    const HoseTuning& t = hose.tuning;
    hose.flow = 0;
    if (hose.holder && !jets_.empty()) {
        const auto jet = std::ranges::find(jets_, hose.holder, &AgentJet::source);
        if (jet != jets_.end()) hose.flow = jet->flow * 60;
    }
    if (!t.pressure) {
        hose.lost_bar = 0;
        hose.charged = false;
        for (HoseSegment& s : hose.segments) s.surge = 0; // lies still at once
        return;
    }
    const float source = hose_source_bar(hose);
    // Nothing moves in it: the same water as in the last tick.
    if (hose.steady && source == hose.last_bar && hose.flow == hose.last_flow) return;
    hose.last_bar = source;
    hose.last_flow = hose.flow;
    hose.lost_bar = 0;
    sync_segments(hose);
    const float scale = fire_.params().metres_per_unit;
    const float width = bore(hose.size);
    // Darcy-Weisbach with the solver's friction factor (water_worker.cpp), bar per world unit.
    const float speed = hose.flow / 60000 / (kPi * width * width / 4);
    const float friction = 0.025f / width * 1000 * speed * speed / 2 / 100000 * scale;
    const float drained = dt_ / std::max(t.drain_seconds, dt_);
    const float calmed = dt_ / std::max(t.surge_seconds, dt_);
    float bar = source, still = source;
    float ahead = t.fill_speed * dt_; // how far the front of the water gets in this tick
    bool wet = bar > 0;
    bool moving = false, dressed = true;
    const auto step_of = [&](float value) { return std::lround(std::min(value / t.round_bar, 1.0f) * 15); };
    for (HoseSegment& s : hose.segments) {
        const float fill = s.fill, was = s.bar;
        const auto lose = [&](float lost) {
            hose.lost_bar += std::min(lost, std::max(0.0f, still));
            bar -= lost;
            still -= lost;
        };
        if (s.valve < 1) lose(std::max(0.0f, still) * (1 - s.valve));
        if (s.loss > 0) lose(s.loss);
        if (s.kink) lose(t.kink_loss);
        const float rise = s.rise * scale * 0.0981f; // a metre of water
        still -= rise;
        bar -= rise + friction * s.length * (s.friction >= 0 ? s.friction : t.friction);
        if (s.pressure >= 0) {
            // Held by a script, and what the next piece gets.
            bar = still = s.pressure;
            s.fill = s.pressure > 0 ? 1.0f : 0.0f;
            wet = s.pressure > 0;
        } else if (wet && still > 0) {
            const float missing = (1 - s.fill) * s.length;
            if (missing <= ahead) {
                s.fill = 1;
                ahead -= missing;
            } else {
                s.fill = std::min(1.0f, s.fill + ahead / s.length);
                ahead = 0;
                wet = s.fill >= 1;
            }
        } else {
            wet = false;
            s.fill = std::max(0.0f, s.fill - drained);
        }
        s.still = std::max(0.0f, still) * s.fill;
        const float surge = s.surge;
        s.surge = !t.surge ? 0 : s.fill > fill ? 1 : std::max(0.0f, surge - calmed);
        hose.surging = hose.surging || surge > 0 || s.surge > 0;
        // Eases in: the flow, and with it the friction, follows the pressure.
        const float goal = std::max(0.0f, bar) * s.fill;
        s.bar = std::abs(goal - s.bar) < 0.01f ? goal : s.bar + (goal - s.bar) * 0.25f;
        moving = moving || s.surge > 0 || s.fill != fill || s.bar != was || s.bar != goal;
        dressed = dressed && step_of(s.bar) == step_of(was);
    }
    hose.steady = !moving;
    if (!dressed) {
        ++hose.version;
        dress_hose(hose);
    }
    const HoseSegment& tail = hose.segments.back();
    const bool charged = tail.fill >= 1 && tail.still > 0;
    if (charged != hose.charged && (charged || tail.fill <= 0)) {
        hose.charged = charged;
        world_.events().raise({charged ? "HoseCharged" : "HoseDry", hose.source, hose.holder,
                               static_cast<std::int32_t>(hose.id), 0, tail.still, {}, 0});
    }
}

bool Simulation::hose_ready(const Hose& hose) const {
    const HoseTuning& t = hose.tuning;
    if (!t.pressure) return true;
    if (hose.segments.empty()) return false;
    const HoseSegment& tail = hose.segments.back();
    return tail.fill >= 1 && tail.still > 0 && tail.still >= t.nozzle_bar;
}

bool Simulation::nozzle_ready(const Mover& m) const {
    const Hose* h = (m.equipment & model::kEquipFireHose) ? hose_of(m.id) : nullptr;
    return !h || hose_ready(*h);
}

float Simulation::nozzle_share(const Mover& m) const {
    const Hose* h = (m.equipment & model::kEquipFireHose) ? hose_of(m.id) : nullptr;
    if (!h || h->segments.empty()) return 1;
    const HoseTuning& t = h->tuning;
    if (!t.pressure || t.source_bar <= 0) return 1;
    return std::clamp(std::sqrt(h->segments.back().bar / t.source_bar), 0.1f, 1.0f);
}

// --- Surge -------------------------------------------------------------------------------

// Water that rushes in makes the hose stiff and takes up its slack: bends relax as heat
// spreads, tight ones first, into round ones. Much the same whatever the spacing of the points,
// and it cannot fold. Works on the points near the front of the water; the ends stay.
void Simulation::surge_hose(Hose& hose) {
    if (!hose.surging) return;
    const HoseTuning& t = hose.tuning;
    const std::size_t pieces = hose.segments.size(), last = pieces;
    ++hose.version;
    dress_hose(hose);
    hose.surging = std::ranges::any_of(hose.segments, [](const HoseSegment& s) { return s.surge > 0; });
    if (!hose.surging) hose.surge_spacing = 0;
    if (!hose.surging || hose.path.size() + 1 != pieces) return;

    // Points 0 and `last` are the ends; piece i runs from point i to i + 1.
    std::vector<Vec3>& p = surge_points_;
    std::vector<float>& give = surge_give_;
    p.assign(1, hose.laid_from);
    p.insert(p.end(), hose.path.begin(), hose.path.end());
    p.push_back(hose.laid_to);
    give.assign(last + 1, 0);
    float most = 0;
    for (std::size_t i = 0; i < pieces; ++i) {
        const HoseSegment& s = hose.segments[i];
        const float force = s.surge * (s.straighten >= 0 ? s.straighten : t.surge_straighten) *
                            std::min(s.still / kSurgeBar, 1.0f);
        give[i] = std::max(give[i], force);
        give[i + 1] = force;
        most = std::max(most, force);
    }
    if (most < 0.01f) return;
    // The hose before and behind is dragged along.
    for (std::size_t i = 1; i <= last; ++i) give[i] = std::max(give[i], give[i - 1] * 0.6f);
    for (std::size_t i = last; i-- > 0;) give[i] = std::max(give[i], give[i + 1] * 0.6f);
    give.front() = give.back() = 0;
    // How far each point goes to the middle of its neighbours in this tick.
    if (hose.surge_spacing == 0) { // of the whole surge: a hose that got shorter does not relax faster
        for (std::size_t i = 0; i < pieces; ++i) hose.surge_spacing += distance_xy(p[i], p[i + 1]);
        hose.surge_spacing = std::max(hose.surge_spacing / static_cast<float>(pieces), 10.0f);
    }
    const float spread = kSurgeSpread * dt_ / (hose.surge_spacing * hose.surge_spacing);
    const int rounds = std::clamp(static_cast<int>(std::ceil(most * spread * 2)), 1, 24);
    for (std::size_t i = 1; i < last; ++i) {
        const bool stays = hose.segments[i - 1].pinned || give[i] < 0.01f;
        give[i] = stays ? 0 : std::min(give[i] * spread / static_cast<float>(rounds), 0.5f);
    }
    for (int round = 0; round < rounds; ++round) {
        for (std::size_t i = 1; i < last; ++i) {
            const Vec3 d = lerp(p[i - 1], p[i + 1], 0.5f) - p[i];
            p[i].x += d.x * give[i];
            p[i].y += d.y * give[i];
        }
    }
    const float limit = kSurgeSpeed * dt_;
    for (std::size_t i = 0; i < hose.path.size(); ++i) {
        if (give[i + 1] <= 0) continue;
        const Vec3 was = hose.path[i];
        Vec3 d = p[i + 1] - was;
        const float far = length_xy(d);
        if (!(far > 0.05f)) continue; // also for NaN
        if (far > limit) d = d * (limit / far);
        hose.path[i] = settle_hose(was, {was.x + d.x, was.y + d.y, was.z});
        hose.shaped = hose.dirty = true; // laid round obstacles and measured in the next tick
    }
}

// --- Hoses without a holder --------------------------------------------------------------

bool Simulation::update_loose_hose(Hose& hose) {
    const auto start = hose_start(hose), end = hose_end(hose);
    if (!start || !end) {
        world_.events().raise({"HoseRemoved", hose.ends[0].object, hose.ends[1].object,
                               static_cast<std::int32_t>(hose.id), 0, 0, {}, 0});
        return false;
    }
    shape_hose(hose, *start, *end, 0);
    hose_pressure(hose);
    surge_hose(hose);
    return true;
}

// --- For the clients ---------------------------------------------------------------------

void Simulation::dress_hose(Hose& hose) {
    const HoseTuning& t = hose.tuning;
    hose.look = {t.width, t.draw_spacing, t.draw_samples, t.tube_sides, t.curve, t.flat_height};
    sync_segments(hose);
    const std::size_t n = hose.segments.size();
    bool plain = true;
    hose.looks.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const HoseSegment& s = hose.segments[i];
        HoseSegmentLook look;
        look.width = s.width;
        look.color = static_cast<std::int32_t>(s.color);
        const float round = s.roundness >= 0 ? s.roundness : t.pressure ? std::min(s.bar / t.round_bar, 1.0f) : 1;
        // In 16 steps: every change is sent and drawn anew.
        look.round = static_cast<std::uint8_t>(std::lround(round * 15) * 17);
look.sway = std::round((s.jerk >= 0 ? s.jerk : t.surge_jerk) * s.surge * std::min(s.still / kSurgeBar, 2.0f));
        plain = plain && look == HoseSegmentLook{};
        hose.looks[i] = look;
    }
    if (plain) hose.looks.clear();
}

// --- Commands --------------------------------------------------------------------------

bool Simulation::hose_order(const cmd::HoseOrder& c) {
    if (!sane(c.point) || !sane(c.other) || !std::isfinite(c.value)) return false;
    using Op = HoseOperation;
    if (c.operation == Op::Create) {
        if (static_cast<std::size_t>(std::ranges::count_if(hoses_, &Hose::loose)) >= kMaxLooseHoses) return false;
        Hose h;
        h.id = next_hose_++;
        if (next_hose_ == 0) next_hose_ = 1;
        h.loose = h.manual = true;
        h.ends = {HoseEnd{{}, c.point}, HoseEnd{{}, c.other}};
        last_hose_ = h.id;
        tune_hose(h);
        hoses_.push_back(std::move(h));
        return true;
    }
    const auto it = std::ranges::find(hoses_, c.hose, &Hose::id);
    if (it == hoses_.end()) return false;
    Hose& h = *it;
    if (c.operation == Op::Remove) {
        release_port(h);
        hoses_.erase(it);
        return true;
    }
    sync_segments(h);
    const auto index = static_cast<std::size_t>(std::max(c.index, 0));
    const bool is_point = c.index >= 0 && index < h.path.size();
    const auto placed = [&] {
        Vec3 p = c.point;
        if (c.flag) p.z = ground_height_near(p);
        return p;
    };
    // A corner a script touches is a point like any other from now on.
    const auto keep = [&](std::size_t point) {
        if (point < h.path.size()) h.segments[point].corner = false;
    };
    const auto changed = [&] {
        h.shaped = h.dirty = true;
        return true;
    };
    switch (c.operation) {
    case Op::Create:
    case Op::Remove:
        return false;
    case Op::Anchor:
        if (!h.loose || index > 1 || c.index < 0 || (c.object && !world_.exists(c.object))) return false;
        h.ends[index] = {c.object, c.point};
        return changed();
    case Op::AddPoint:
    case Op::InsertPoint: {
        const std::size_t at = c.operation == Op::AddPoint ? h.path.size() : index;
        if (c.index < 0 || at > h.path.size() || h.path.size() >= kMaxHosePoints) return false;
        insert_hose_point(h, at, placed());
        return changed();
    }
    case Op::MovePoint:
        if (!is_point) return false;
        h.path[index] = placed();
        keep(index);
        return changed();
    case Op::RemovePoint:
        if (!is_point) return false;
        erase_hose_points(h, index, index + 1);
        return changed();
    case Op::ClearPoints:
        erase_hose_points(h, 0, h.path.size());
        return changed();
    case Op::Pin:
        if (!is_point) return false;
        h.segments[index].pinned = c.flag;
        keep(index);
        return changed();
    case Op::Manual:
        if (h.loose) return c.flag;
        h.manual = c.flag;
        return changed();
    case Op::Smooth: {
        if (c.value < 0 || c.value > 1 || c.index < 1 || c.index > 100) return false;
        const auto start = hose_start(h), end = hose_end(h);
        if (!start || !end) return false;
        drop_corners(h);
        std::vector<Vec3> next = h.path;
        for (int pass = 0; pass < c.index; ++pass) {
            for (std::size_t i = 0; i < h.path.size(); ++i) {
                if (h.segments[i].pinned) continue;
                const Vec3 a = i == 0 ? *start : h.path[i - 1];
                const Vec3 b = i + 1 == h.path.size() ? *end : h.path[i + 1];
                Vec3 to = lerp(h.path[i], lerp(a, b, 0.5f), c.value);
                to.z = h.path[i].z;
                next[i] = settle_hose(h.path[i], to);
            }
            h.path = next;
        }
        return changed();
    }
    case Op::Resample: {
        const auto start = hose_start(h), end = hose_end(h);
        if (!start || !end || c.value < 5) return false;
        drop_corners(h);
        std::vector<Vec3> path;
        std::vector<HoseSegment> segments;
        HoseSegment gone; // the fittings of points left out, for the next piece
        Vec3 last = *start;
        for (std::size_t i = 0; i <= h.path.size(); ++i) {
            const bool tail = i == h.path.size();
            const Vec3 p = tail ? *end : h.path[i];
            const float length = distance_xy(last, p);
            const bool stays = !tail && h.segments[i].pinned;
            // Points at even steps along the way; the old ones go, unless they are pinned.
            const auto pieces = std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(length / c.value)));
            if (!tail && !stays && length < c.value * 0.5f) {
                gone.take_fittings(h.segments[i]);
                continue;
            }
            for (std::size_t k = 1; k <= pieces; ++k) {
                const bool final_piece = k == pieces;
                segments.push_back(final_piece ? h.segments[i] : h.segments[i].copy());
                if (k > 1) {
                    segments.back().clear_fittings();
                } else {
                    segments.back().take_fittings(gone);
                    gone.clear_fittings();
                }
                if (tail && final_piece) break;
                Vec3 q = lerp(last, p, static_cast<float>(k) / static_cast<float>(pieces));
                if (!final_piece) q = settle_hose(p, q);
                path.push_back(q);
            }
            last = p;
        }
        if (path.size() > kMaxHosePoints) return false;
        h.path = std::move(path);
        h.segments = std::move(segments);
        return changed();
    }
    case Op::Route: {
        const auto start = hose_start(h);
        if (!start) return false;
        const Vec3 from = h.path.empty() ? *start : h.path.back();
        std::vector<Vec3> way;
        if (grid_.empty()) {
            way.push_back(c.point);
        } else {
            const auto* holder = world_.mover(h.holder);
            const auto cls = holder && !holder->vehicle_like() ? holder->params.mover_class : MoverParams{}.mover_class;
            const auto first = grid_.nearest_passable(cls, from, 500);
            GridSearchScratch scratch;
            if (!first || !grid_.find_path(cls, *first, c.point, scratch, way) || way.empty()) return false;
            if (distance_xy(from, *first) > 1) way.insert(way.begin(), *first);
        }
        if (h.path.size() + way.size() > kMaxHosePoints) return false;
        for (Vec3 p : way) {
            p.z = ground_height_near({p.x, p.y, from.z});
            insert_hose_point(h, h.path.size(), p);
        }
        return changed();
    }
    case Op::Avoid: {
        const auto start = hose_start(h), end = hose_end(h);
        if (!start || !end) return false;
        drop_corners(h);
        collide_hose(h, *start, *end, 0, true);
        for (HoseSegment& s : h.segments) s.corner = false;
        return changed();
    }
    case Op::Length:
        if (h.loose || c.value < 100 || c.value > 100000) return false;
        h.metres = c.value * fire_.params().metres_per_unit;
        return changed();
    case Op::Set: {
        const auto setting = find_hose_setting(c.name);
        const auto rule = find_rule("hose." + c.name);
        if (!setting || !rule || !valid_rule_value(*rule, c.value)) return false;
        std::erase_if(h.overrides, [&](const auto& o) { return o.first == *setting; });
        h.overrides.emplace_back(*setting, c.value);
        tune_hose(h);
        return true;
    }
    case Op::Reset: {
        const auto setting = find_hose_setting(c.name);
        if (!c.name.empty() && !setting) return false;
        std::erase_if(h.overrides, [&](const auto& o) { return !setting || o.first == *setting; });
        tune_hose(h);
        return true;
    }
    case Op::SetSegment:
        if (c.index < 0 || index >= h.segments.size() || !set_segment_value(h.segments[index], c.name, c.value)) {
            return false;
        }
        keep(index);
        if (index > 0) keep(index - 1);
        tune_hose(h);
        return true;
    case Op::ResetSegment:
        if (c.index >= static_cast<std::int32_t>(h.segments.size())) return false;
        for (std::size_t i = 0; i < h.segments.size(); ++i) {
            if (c.index >= 0 && i != index) continue;
            const HoseSegment old = h.segments[i];
            HoseSegment& s = h.segments[i] = HoseSegment{};
            s.pinned = old.pinned;
            s.corner = old.corner;
            s.fill = old.fill;
            s.bar = old.bar;
            s.still = old.still;
        }
        tune_hose(h);
        return true;
    }
    return false;
}

} // namespace oe::sim

#include "oe/roads/surfaces.hpp"

#include "oe/roads/textures.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <tuple>

namespace oe::roads {
namespace {

using model::ApproachRule;
using model::JunctionControl;
using model::RoadLane;
using model::RoadNetwork;
using model::RoadSegment;
using model::RoadSurface;

constexpr float kLift = 1;           // of a surface above the ground, world units
constexpr float kMarkingLift = 2;
constexpr float kTile = 4 * kMetre;  // one repeat of a texture
constexpr float kPavingTile = 2 * kMetre;
constexpr float kStation = 5 * kMetre;
constexpr float kKerb = 0.15f * kMetre;
constexpr float kLineWidth = 0.12f * kMetre;
constexpr float kDash = 3 * kMetre, kGap = 4.5f * kMetre;
constexpr float kDeck = 0.8f * kMetre; // how thick a bridge is
constexpr float kZebra = 0.5f * kMetre;

const char* surface_texture(RoadSurface s) {
    switch (s) {
    case RoadSurface::DarkAsphalt: return kDarkAsphalt;
    case RoadSurface::Concrete: return kConcrete;
    case RoadSurface::Cobble: return kCobble;
    case RoadSurface::Gravel: return kGravel;
    case RoadSurface::Dirt: return kDirt;
    default: return kAsphalt;
    }
}
bool painted(RoadSurface s) {
    return s == RoadSurface::Asphalt || s == RoadSurface::DarkAsphalt || s == RoadSurface::Concrete;
}

class Pieces {
  public:
    explicit Pieces(bool bridge) : bridge_(bridge) {}

    model::Mesh& mesh(const char* texture, bool marking) {
        auto& m = out_[{marking, texture}];
        if (m.materials.empty()) {
            m.materials.resize(1);
            m.materials[0].texture = texture;
            m.materials[0].name = bridge_ ? "bridge" : "road";
        }
        return m;
    }

    std::uint32_t put(model::Mesh& m, Vec2 p, float z, Vec2 uv, Vec3 normal = {0, 0, 1}) {
        m.vertices.push_back({{p.x, p.y, z}, normal, uv});
        return static_cast<std::uint32_t>(m.vertices.size() - 1);
    }
    static void face(model::Mesh& m, std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        // Facing up, whichever way round it came. Upright ones (a bridge's sides) as they are.
        const Vec3 p = m.vertices[a].position, q = m.vertices[b].position, r = m.vertices[c].position;
        const float up = (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
        if (up < 0 && m.vertices[a].normal.z > 0.5f) {
            std::swap(b, c);
        }
        m.triangles.push_back({{a, b, c}, 0});
    }

    std::vector<SurfacePiece> take() {
        std::vector<SurfacePiece> out;
        for (auto& [key, mesh] : out_) {
            if (mesh.triangles.empty()) {
                continue;
            }
            Aabb box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
            for (const auto& v : mesh.vertices) {
                box.min = {std::min(box.min.x, v.position.x), std::min(box.min.y, v.position.y),
                           std::min(box.min.z, v.position.z)};
                box.max = {std::max(box.max.x, v.position.x), std::max(box.max.y, v.position.y),
                           std::max(box.max.z, v.position.z)};
            }
            mesh.bounds = box;
            out.push_back({key.second, key.first, bridge_, std::move(mesh)});
        }
        return out;
    }
    bool bridge() const { return bridge_; }

  private:
    bool bridge_;
    std::map<std::pair<bool, std::string>, model::Mesh> out_;
};

// A line with cross-sections: strips and markings along it. `height` gives the surface at a length
// along the line and a point there.
struct Track {
    const Line& line;
    std::function<float(float, Vec2)> height;
    Pieces& out;

    std::vector<float> stations(float s0, float s1) const {
        std::vector<float> at{s0};
        const auto fill = [&](float to) {
            const float from = at.back();
            const int n = std::max(1, static_cast<int>(std::ceil((to - from) / kStation)));
            for (int i = 1; i <= n; ++i) {
                at.push_back(from + (to - from) * static_cast<float>(i) / static_cast<float>(n));
            }
        };
        for (std::size_t i = line.index(s0) + 1; i < line.points().size() && line.at(i) < s1; ++i) {
            if (line.at(i) > at.back() + 0.5f) {
                fill(line.at(i));
            }
        }
        if (s1 > at.back() + 0.01f) {
            fill(s1);
        }
        return at;
    }

    // A strip between two offsets, which may change along the way.
    void strip(const char* texture, bool marking, float s0, float s1, float l0, float r0, float l1, float r1,
               bool paving = false) const {
        if (s1 - s0 < 0.5f || (r0 - l0 < 0.01f && r1 - l1 < 0.01f)) {
            return;
        }
        model::Mesh& m = out.mesh(texture, marking);
        const float lift = marking ? kMarkingLift : kLift;
        std::uint32_t before_left = 0, before_right = 0;
        bool first = true;
        for (const float s : stations(s0, s1)) {
            const float t = (s - s0) / (s1 - s0), l = l0 + (l1 - l0) * t, r = r0 + (r1 - r0) * t;
            const Vec2 p = line.beside(s, l), q = line.beside(s, r);
            const Vec2 up = paving ? Vec2{l / kPavingTile, s / kPavingTile} : p * (1 / kTile);
            const Vec2 uq = paving ? Vec2{r / kPavingTile, s / kPavingTile} : q * (1 / kTile);
            const std::uint32_t a = out.put(m, p, height(s, p) + lift, up);
            const std::uint32_t b = out.put(m, q, height(s, q) + lift, uq);
            if (!first) {
                Pieces::face(m, before_left, before_right, b);
                Pieces::face(m, before_left, b, a);
            }
            before_left = a;
            before_right = b;
            first = false;
        }
    }
    void strip(const char* texture, bool marking, float s0, float s1, float l, float r, bool paving = false) const {
        strip(texture, marking, s0, s1, l, r, l, r, paving);
    }

    void dashes(const char* texture, float s0, float s1, float l, float r, float dash, float gap) const {
        const float whole = s1 - s0;
        const int n = static_cast<int>((whole + gap) / (dash + gap));
        if (n < 1) {
            return;
        }
        // Evenly from end to end.
        const float step = n > 1 ? (whole - dash) / static_cast<float>(n - 1) : 0;
        for (int i = 0; i < n; ++i) {
            const float at = s0 + (n > 1 ? step * static_cast<float>(i) : (whole - dash) / 2);
            strip(texture, true, at, at + dash, l, r);
        }
    }

    // `offset`: the middle of the line; its left and right are those of the track.
    void lane_line(LaneLine kind, float s0, float s1, float offset, float width = kLineWidth) const {
        const float h = width / 2, apart = width * 1.1f;
        const auto one = [&](float at, bool dashed) {
            if (dashed) {
                dashes(kWhite, s0, s1, at - h, at + h, kDash, kGap);
            } else {
                strip(kWhite, true, s0, s1, at - h, at + h);
            }
        };
        switch (kind) {
        case LaneLine::Dashed: one(offset, true); break;
        case LaneLine::Solid: one(offset, false); break;
        case LaneLine::DoubleSolid: one(offset - apart, false), one(offset + apart, false); break;
        case LaneLine::SolidDashed: one(offset - apart, false), one(offset + apart, true); break;
        case LaneLine::DashedSolid: one(offset - apart, true), one(offset + apart, false); break;
        default: break;
        }
    }

    // A painted shape. Its x is across the lane to the right of the traffic, its y along it, in metres.
    void shape(std::span<const Vec2> outline, float s, float offset, int direction, float scale = 1) const {
        const Vec2 at = line.beside(s, offset), along = line.direction(s) * static_cast<float>(direction);
        const Vec2 across = right_of(along);
        model::Mesh& m = out.mesh(kWhite, true);
        const auto base = static_cast<std::uint32_t>(m.vertices.size());
        for (const Vec2 q : outline) {
            const Vec2 p = at + across * (q.x * kMetre * scale) + along * (q.y * kMetre * scale);
            out.put(m, p, height(s, p) + kMarkingLift, p * (1 / kTile));
        }
        const auto faces = triangulate(outline);
        for (std::size_t i = 0; i + 2 < faces.size(); i += 3) {
            Pieces::face(m, base + faces[i], base + faces[i + 1], base + faces[i + 2]);
        }
    }

    void arrow(std::uint8_t turns, float s, float offset, int direction) const {
        constexpr float w = 0.08f;
        // The shaft, then a head for each way.
        const std::array<Vec2, 4> shaft{{{-w, -2.2f}, {w, -2.2f}, {w, 0.9f}, {-w, 0.9f}}};
        shape(shaft, s, offset, direction);
        if (turns & model::kTurnStraight) {
            const std::array<Vec2, 3> head{{{-0.32f, 0.9f}, {0.32f, 0.9f}, {0, 2.2f}}};
            shape(head, s, offset, direction);
        }
        for (const float side : {-1.0f, 1.0f}) {
            if (!(turns & (side < 0 ? model::kTurnLeft : model::kTurnRight))) {
                continue;
            }
            const std::array<Vec2, 4> arm{{{0, -0.75f}, {side * 0.5f, 0.15f}, {side * 0.5f, 0.42f}, {0, -0.35f}}};
            const std::array<Vec2, 3> head{{{side * 0.42f, -0.25f}, {side * 1.05f, 0.45f}, {side * 0.42f, 0.95f}}};
            shape(arm, s, offset, direction);
            shape(head, s, offset, direction);
        }
    }

    void bus_word(float s, float offset, int direction) const {
        static constexpr std::array<std::array<const char*, 7>, 3> kLetters{{
            {"####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."},
            {"#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."},
            {".####", "#....", "#....", ".###.", "....#", "....#", "####."},
        }};
        constexpr float w = 0.12f, h = 0.36f;
        for (std::size_t letter = 0; letter < kLetters.size(); ++letter) {
            for (std::size_t row = 0; row < 7; ++row) {
                const char* cells = kLetters[letter][row];
                for (std::size_t from = 0; from < 5;) {
                    if (cells[from] != '#') {
                        ++from;
                        continue;
                    }
                    std::size_t to = from;
                    while (to < 5 && cells[to] == '#') {
                        ++to;
                    }
                    const float x0 = (static_cast<float>(letter) * 6 + static_cast<float>(from) - 8.5f) * w;
                    const float x1 = x0 + static_cast<float>(to - from) * w;
                    const float y0 = (3 - static_cast<float>(row)) * h;
                    const std::array<Vec2, 4> box{{{x0, y0}, {x1, y0}, {x1, y0 + h}, {x0, y0 + h}}};
                    shape(box, s, offset, direction);
                    from = to;
                }
            }
        }
    }
};

const char* strip_texture(const RoadSegment& s, std::size_t i) {
    const RoadLane& l = s.lanes[i];
    switch (l.kind) {
    case LaneKind::Bus: return painted(s.surface) ? kBusLane : surface_texture(s.surface);
    case LaneKind::Bike: return painted(s.surface) ? kBikeLane : surface_texture(s.surface);
    case LaneKind::Median: return l.width >= 1.5f ? kGrass : kConcrete;
    case LaneKind::Verge: return kGrass;
    case LaneKind::Sidewalk: return kPaving;
    default: return surface_texture(s.surface);
    }
}

bool raised(LaneKind k) { return k == LaneKind::Median || k == LaneKind::Verge || k == LaneKind::Sidewalk; }

// The sides and the underside of a bridge.
void deck(const Track& t, float s0, float s1, float left, float right) {
    model::Mesh& m = t.out.mesh(kConcrete, false);
    std::array<std::uint32_t, 8> before{};
    bool first = true;
    for (const float s : t.stations(s0, s1)) {
        const Vec2 p = t.line.beside(s, left), q = t.line.beside(s, right), n = right_of(t.line.direction(s));
        const float zp = t.height(s, p) + kLift, zq = t.height(s, q) + kLift, u = s / kTile, d = kDeck / kTile;
        const std::array<std::uint32_t, 8> now{
            t.out.put(m, p, zp, {u, 0}, {-n.x, -n.y, 0}), t.out.put(m, p, zp - kDeck, {u, d}, {-n.x, -n.y, 0}),
            t.out.put(m, q, zq, {u, 0}, {n.x, n.y, 0}),   t.out.put(m, q, zq - kDeck, {u, d}, {n.x, n.y, 0}),
            t.out.put(m, p, zp - kDeck, p * (1 / kTile), {0, 0, -1}),
            t.out.put(m, q, zq - kDeck, q * (1 / kTile), {0, 0, -1}), 0, 0};
        if (!first) {
            // Seen from outside: the left side, the right side, from below.
            Pieces::face(m, before[0], now[0], now[1]), Pieces::face(m, before[0], now[1], before[1]);
            Pieces::face(m, before[2], now[3], now[2]), Pieces::face(m, before[2], before[3], now[3]);
            Pieces::face(m, before[4], now[4], now[5]), Pieces::face(m, before[4], now[5], before[5]);
        }
        before = now;
        first = false;
    }
}

const Arm* arm_of(const Layout& layout, std::uint32_t node, std::uint32_t segment, bool at_a) {
    const Junction* j = layout.junction(node);
    if (!j) {
        return nullptr;
    }
    for (const Arm& a : j->arms) {
        if (a.segment == segment && a.at_a == at_a) {
            return &a;
        }
    }
    return nullptr;
}

// Everything painted along a stretch whose cross-section stays the same.
void paint_lines(const Track& t, const RoadSegment& s, const Section& c, float s0, float s1, float whole,
                 float solid_a, float solid_b) {
    // The lines change where a sign says so and shortly before junctions.
    std::vector<float> cuts{s0, s1};
    for (const auto& sign : s.signs) {
        cuts.push_back(std::clamp(sign.at * whole, s0, s1));
    }
    cuts.push_back(std::clamp(solid_a, s0, s1));
    cuts.push_back(std::clamp(solid_b, s0, s1));
    std::sort(cuts.begin(), cuts.end());
    for (std::size_t i = 0; i + 1 < s.lanes.size(); ++i) {
        const RoadLane &l = s.lanes[i], &r = s.lanes[i + 1];
        // One stretch per kind of line, so that dashes run through where nothing changes.
        float from = cuts.front();
        LaneLine kind = LaneLine::None;
        const auto draw = [&](float to) {
            const bool wide = l.kind == LaneKind::Bus || r.kind == LaneKind::Bus;
            t.lane_line(kind, from, to, c.edges[i + 1], wide ? kLineWidth * 2 : kLineWidth);
            from = to;
        };
        for (std::size_t k = 0; k + 1 < cuts.size(); ++k) {
            if (cuts[k + 1] - cuts[k] < 0.5f) {
                continue;
            }
            const float middle = (cuts[k] + cuts[k + 1]) / 2;
            LaneLine now = line_at(s, i, middle / std::max(1.0f, whole));
            const bool same_way = is_driven(l.kind) && is_driven(r.kind) && l.direction == r.direction;
            if (l.line == LaneLine::Auto && same_way && now == LaneLine::Dashed &&
                (l.direction > 0 ? middle > solid_b : middle < solid_a)) {
                now = LaneLine::Solid;
            }
            if (now != kind) {
                draw(cuts[k]);
                kind = now;
            }
        }
        draw(cuts.back());
    }
    if (!painted(s.surface)) {
        return;
    }
    // The edge of a road without a kerb beside it.
    for (std::size_t i = 0; i < s.lanes.size(); ++i) {
        if (!is_driven(s.lanes[i].kind)) {
            continue;
        }
        const auto edge = [&](bool right) {
            const bool last = right ? i + 1 == s.lanes.size() : i == 0;
            const LaneKind beside = last ? LaneKind::Verge : s.lanes[right ? i + 1 : i - 1].kind;
            if (last || beside == LaneKind::Verge || (beside == LaneKind::Median && s.speed >= 70)) {
                const float at = c.edges[right ? i + 1 : i] + (right ? -1.0f : 1.0f) * 0.2f * kMetre;
                t.lane_line(LaneLine::Solid, s0, s1, at);
            }
        };
        if (count(s.lanes, LaneKind::Car, 0) + count(s.lanes, LaneKind::Bus, 0) > 0 && s.lanes[i].width >= 2.75f) {
            edge(false);
            edge(true);
        }
    }
}

void kerbs(const Track& t, const RoadSegment& s, const Section& c, float s0, float s1, bool medians) {
    for (std::size_t i = 0; i + 1 < s.lanes.size(); ++i) {
        const LaneKind l = s.lanes[i].kind, r = s.lanes[i + 1].kind;
        const bool median = l == LaneKind::Median || r == LaneKind::Median;
        if (raised(l) == raised(r) || median != medians) {
            continue;
        }
        const float at = c.edges[i + 1];
        t.strip(kKerbStone, true, s0, s1, raised(l) ? at - kKerb : at, raised(l) ? at : at + kKerb);
    }
}

} // namespace

LaneLine line_at(const RoadSegment& s, std::size_t strip, float t) {
    if (strip + 1 >= s.lanes.size()) {
        return LaneLine::None;
    }
    const RoadLane &l = s.lanes[strip], &r = s.lanes[strip + 1];
    if (l.line != LaneLine::Auto) {
        return l.line;
    }
    if (!painted(s.surface)) {
        return LaneLine::None;
    }
    if (is_driven(l.kind) && is_driven(r.kind)) {
        if (l.direction == r.direction) {
            return l.kind == r.kind ? LaneLine::Dashed : LaneLine::Solid;
        }
        const int lanes = count(s.lanes, LaneKind::Car, 0) + count(s.lanes, LaneKind::Bus, 0) +
                          count(s.lanes, LaneKind::Emergency, 0);
        if (std::min(l.width, r.width) < 2.6f) {
            return LaneLine::None; // too narrow for a line
        }
        const bool left = overtaking_at(s, l.direction, t), right = overtaking_at(s, r.direction, t);
        if (lanes > 2 && s.overtaking != model::Choice::On) {
            return LaneLine::DoubleSolid;
        }
        return left && right ? LaneLine::Dashed
               : left        ? LaneLine::DashedSolid
               : right       ? LaneLine::SolidDashed
                             : LaneLine::Solid;
    }
    if (raised(l.kind) || raised(r.kind)) {
        return LaneLine::None;
    }
    return l.kind == r.kind ? LaneLine::None : LaneLine::Solid; // bikes, parking and shoulders
}

std::vector<SurfacePiece> segment_surface(const RoadNetwork& roads, const Layout& layout, std::size_t index,
                                          const Ground& ground) {
    const RoadSegment& s = roads.segments[index];
    const SegmentShape& shape = layout.segments[index];
    if (shape.line.empty() || shape.end - shape.start < 1) {
        return {};
    }
    Pieces out(shape.lifted);
    const Track t{shape.line, [&](float at, Vec2 p) { return height_at(shape, at, p, ground); }, out};
    const Section& c = shape.section;
    const float whole = shape.line.length();
    const float m0 = std::min(shape.mark_start, shape.mark_end), m1 = std::max(m0, shape.mark_end);
    const bool visible = s.surface != RoadSurface::Hidden;
    if (visible) {
        for (std::size_t i = 0; i < s.lanes.size(); ++i) {
            const LaneKind k = s.lanes[i].kind;
            const char* texture = strip_texture(s, i);
            // The plain road under crossings and in front of the stop lines.
            const bool plain_ends = k == LaneKind::Median || k == LaneKind::Bus || k == LaneKind::Bike;
            if (plain_ends) {
                t.strip(surface_texture(s.surface), false, shape.start, m0, c.edges[i], c.edges[i + 1]);
                t.strip(texture, false, m0, m1, c.edges[i], c.edges[i + 1]);
                t.strip(surface_texture(s.surface), false, m1, shape.end, c.edges[i], c.edges[i + 1]);
            } else {
                t.strip(texture, false, shape.start, shape.end, c.edges[i], c.edges[i + 1], k == LaneKind::Sidewalk);
            }
        }
        kerbs(t, s, c, shape.start, shape.end, false);
        kerbs(t, s, c, m0, m1, true);
        if (shape.lifted) {
            deck(t, shape.start, shape.end, c.left(), c.right());
        }
    }
    const Arm *a = arm_of(layout, s.a, s.id, true), *b = arm_of(layout, s.b, s.id, false);
    const Junction *ja = layout.junction(s.a), *jb = layout.junction(s.b);
    const float solid = std::min(20 * kMetre, (m1 - m0) * 0.3f);
    paint_lines(t, s, c, m0, m1, whole, ja && ja->real() ? m0 + solid : -1e30f,
                jb && jb->real() ? m1 - solid : 1e30f);
    // Bays.
    for (std::size_t i = 0; i < s.lanes.size() && visible; ++i) {
        const LaneKind k = s.lanes[i].kind;
        if ((k != LaneKind::Parking && k != LaneKind::AngledParking) || !painted(s.surface)) {
            continue;
        }
        const float bay = (k == LaneKind::Parking ? 5.75f : 2.5f) * kMetre;
        const int n = static_cast<int>((m1 - m0) / bay);
        const float first = (m0 + m1 - static_cast<float>(n) * bay) / 2;
        for (int j = 0; j <= n && n > 0; ++j) {
            const float at = first + bay * static_cast<float>(j) - kLineWidth / 2;
            t.strip(kWhite, true, at, at + kLineWidth, c.edges[i], c.edges[i + 1]);
        }
    }
    if (!painted(s.surface)) {
        return out.take();
    }
    for (const Arm* arm : {a, b}) {
        const Junction* j = arm == a ? ja : jb;
        if (!arm || !j) {
            continue;
        }
        const auto along = [&](float from_node) { return arm->at_a ? from_node : whole - from_node; };
        // The zebra, over everything between the kerbs.
        if (arm->crossing) {
            const float s0 = along(arm->trim + kMetre), s1 = along(arm->trim + 5 * kMetre);
            const float room = c.kerb_right - c.kerb_left;
            const int n = std::max(1, static_cast<int>((room + kZebra) / (2 * kZebra)));
            const float first = (c.kerb_left + c.kerb_right - static_cast<float>(2 * n - 1) * kZebra) / 2;
            for (int i = 0; i < n; ++i) {
                const float at = first + static_cast<float>(2 * i) * kZebra;
                t.strip(kWhite, true, std::min(s0, s1), std::max(s0, s1), at, at + kZebra);
            }
        }
        // Stop and give way lines, arrows and words, per lane that comes in here.
        for (std::uint32_t i = 0; i < s.lanes.size(); ++i) {
            const RoadLane& lane = s.lanes[i];
            if (!is_driven(lane.kind) || lane.direction == 0 || (lane.direction > 0) == arm->at_a) {
                continue;
            }
            const int way = lane.direction > 0 ? 1 : -1;
            const float stop = along(arm->stop), middle = c.middle(i);
            const bool bar = j->control == JunctionControl::Signals || arm->rule == ApproachRule::Stop;
            if (j->real() && bar) {
                const float s1 = stop - static_cast<float>(way) * 0.5f * kMetre;
                t.strip(kWhite, true, std::min(stop, s1), std::max(stop, s1), c.edges[i], c.edges[i + 1]);
            } else if (j->real() && arm->rule == ApproachRule::Yield) {
                const int teeth = std::max(1, static_cast<int>(lane.width / 0.75f));
                for (int k = 0; k < teeth; ++k) {
                    const float across = (static_cast<float>(k) - static_cast<float>(teeth - 1) / 2) * 0.75f;
                    const std::array<Vec2, 3> tooth{{{across - 0.25f, 0}, {across, -0.6f}, {across + 0.25f, 0}}};
                    t.shape(tooth, stop, middle, way);
                }
            }
            const float room = m1 - m0;
            if (j->real() && room > 12 * kMetre && (arm->lanes_in >= 2 || lane.turns)) {
                std::uint8_t turns = 0;
                if (const std::uint32_t run = layout.lane(s.id, i); run != kNone) {
                    for (const std::uint32_t n : layout.lanes[run].next) {
                        turns |= layout.lanes[n].turn;
                    }
                }
                if (turns) {
                    t.arrow(turns, stop - static_cast<float>(way) * 5 * kMetre, middle, way);
                    if (room > 60 * kMetre) {
                        t.arrow(turns, stop - static_cast<float>(way) * 25 * kMetre, middle, way);
                    }
                }
            }
        }
    }
    for (std::uint32_t i = 0; i < s.lanes.size(); ++i) {
        if (s.lanes[i].kind == LaneKind::Bus && m1 - m0 > 30 * kMetre && s.lanes[i].width >= 2.5f) {
            const int n = std::max(1, static_cast<int>((m1 - m0) / (60 * kMetre)));
            for (int k = 0; k < n; ++k) {
                t.bus_word(m0 + (m1 - m0) * (static_cast<float>(k) + 0.5f) / static_cast<float>(n), c.middle(i),
                           s.lanes[i].direction >= 0 ? 1 : -1);
            }
        }
    }
    return out.take();
}

std::vector<SurfacePiece> junction_surface(const RoadNetwork& roads, const Layout& layout, std::size_t index,
                                           const Ground& ground) {
    Junction j = layout.junctions[index];
    std::erase_if(j.arms, [](const Arm& a) { return a.single; }); // they lie on the others
    const std::size_t n = j.arms.size();
    Pieces out(j.lifted);
    const auto z_at = [&](Vec2 p) { return j.lifted ? j.z : ground(p.x, p.y); };
    const auto segment = [&](const Arm& a) -> const RoadSegment& { return roads.segments[a.shape]; };
    // A place on an arm where the junction ends; `side`: to the right seen from the junction.
    const auto end = [&](const Arm& a, float side) {
        const SegmentShape& shape = layout.segments[a.shape];
        return a.at_a ? shape.line.beside(shape.start, side) : shape.line.beside(shape.end, -side);
    };
    const auto way_out = [&](const Arm& a) {
        const SegmentShape& shape = layout.segments[a.shape];
        return a.at_a ? shape.line.direction(shape.start) : shape.line.direction(shape.end) * -1.0f;
    };
    if (n == 0) {
        return {};
    }
    if (n == 1) {
        // A dead end: the pavement goes round it. Not where traffic leaves the map.
        const Arm& a = j.arms[0];
        const float pavement = std::min(a.outer_left - a.kerb_left, a.outer_right - a.kerb_right);
        if (pavement < 0.5f * kMetre || roads.nodes[index].gate.on || segment(a).surface == RoadSurface::Hidden) {
            return {};
        }
        const Vec2 d = way_out(a);
        const Line across({end(a, -a.outer_left), end(a, a.outer_right)});
        const Track t{across, [&](float, Vec2 p) { return z_at(p); }, out};
        // Behind the end: the side of `across` that looks away from the arm.
        const bool right = dot(right_of(across.direction(0)), d) < 0;
        t.strip(kPaving, false, 0, across.length(), right ? 0 : -pavement, right ? pavement : 0, true);
        const float k0 = a.outer_left - a.kerb_left, k1 = across.length() - (a.outer_right - a.kerb_right);
        t.strip(kKerbStone, true, k0, k1, right ? 0 : -kKerb, right ? kKerb : 0);
        return out.take();
    }
    // The curve between two arms' edges.
    const auto curve = [&](const Arm& a, float side_a, const Arm& b, float side_b) {
        const Vec2 p = end(a, side_a), q = end(b, side_b), dp = way_out(a) * -1.0f, dq = way_out(b) * -1.0f;
        float along_p = 0, along_q = 0;
        const float apart = distance(p, q);
        float reach_p = apart * 0.38f, reach_q = reach_p;
        if (meet(p, dp, q, dq, along_p, along_q) && along_p > 0 && along_q > 0 && along_p < apart * 3 &&
            along_q < apart * 3) {
            reach_p = along_p * 0.55f; // nearly a circle
            reach_q = along_q * 0.55f;
        }
        return Curve{p, p + dp * reach_p, q + dq * reach_q, q};
    };
    // A road that goes on with the same cross-section: its strips and lines run through.
    if (n == 2) {
        const RoadSegment &sa = segment(j.arms[0]), &sb = segment(j.arms[1]);
        const Arm &a = j.arms[0], &b = j.arms[1];
        if (a.trim + b.trim < 0.5f) {
            return {};
        }
        Lanes on = sb.lanes, in = sa.lanes;
        // Both as seen on the way in over arm a and out over arm b.
        if (a.at_a) {
            reverse(in);
        }
        if (!b.at_a) {
            reverse(on);
        }
        const bool same = in.size() == on.size() &&
                          std::equal(in.begin(), in.end(), on.begin(), [](const RoadLane& x, const RoadLane& y) {
                              return x.kind == y.kind && x.direction == y.direction &&
                                     std::abs(x.width - y.width) < 0.01f;
                          });
        if (same) {
            if (sa.surface == RoadSurface::Hidden) {
                return {};
            }
            const Line line = Line::of(curve(a, 0, b, 0));
            const Track t{line, [&](float, Vec2 p) { return z_at(p); }, out};
            const Section c = Section::of(in);
            RoadSegment through = sa;
            through.lanes = in;
            through.signs.clear();
            const float whole = line.length();
            for (std::size_t i = 0; i < in.size(); ++i) {
                t.strip(strip_texture(through, i), false, 0, whole, c.edges[i], c.edges[i + 1],
                        in[i].kind == LaneKind::Sidewalk);
            }
            kerbs(t, through, c, 0, whole, false);
            kerbs(t, through, c, 0, whole, true);
            paint_lines(t, through, c, 0, whole, whole, -1e30f, 1e30f);
            if (j.lifted) {
                deck(t, 0, whole, c.left(), c.right());
            }
            return out.take();
        }
    }
    // The carriageway: one polygon through the kerbs' curves.
    RoadSurface surface = RoadSurface::Hidden;
    int most = -1;
    for (const Arm& a : j.arms) {
        const RoadSegment& s = segment(a);
        const int lanes = a.lanes_in + a.lanes_out;
        if (s.surface != RoadSurface::Hidden && lanes > most) {
            most = lanes;
            surface = s.surface;
        }
    }
    if (surface == RoadSurface::Hidden) {
        return {};
    }
    std::vector<Vec2> outline;
    const auto add = [&](Vec2 p) {
        if (outline.empty() || distance(outline.back(), p) > 0.5f) {
            outline.push_back(p);
        }
    };
    constexpr int kSteps = 12;
    for (std::size_t i = 0; i < n; ++i) {
        const Arm &a = j.arms[i], &b = j.arms[(i + 1) % n];
        add(end(a, a.kerb_right));
        add(end(a, -a.kerb_left));
        const Curve kerb = curve(a, -a.kerb_left, b, b.kerb_right);
        const Curve outer = curve(a, -a.outer_left, b, b.outer_right);
        for (int k = 1; k < kSteps; ++k) {
            add(kerb.at(static_cast<float>(k) / kSteps));
        }
        // The pavement round the corner.
        const float wa = a.outer_left - a.kerb_left, wb = b.outer_right - b.kerb_right;
        if (wa < 1 && wb < 1) {
            continue;
        }
        const bool paved = has_strip(segment(a).lanes, LaneKind::Sidewalk) ||
                           has_strip(segment(b).lanes, LaneKind::Sidewalk);
        model::Mesh& corner = out.mesh(paved ? kPaving : kGrass, false);
        model::Mesh& stone = out.mesh(kKerbStone, true);
        std::array<std::uint32_t, 4> before{};
        for (int k = 0; k <= kSteps; ++k) {
            const float t = static_cast<float>(k) / kSteps;
            const Vec2 p = kerb.at(t), q = outer.at(t);
            const float far = distance(p, q);
            const Vec2 r = far > kKerb ? p + (q - p) * (kKerb / far) : q;
            const std::array<std::uint32_t, 4> now{
                out.put(corner, p, z_at(p) + kLift, p * (1 / kPavingTile)),
                out.put(corner, q, z_at(q) + kLift, q * (1 / kPavingTile)),
                out.put(stone, p, z_at(p) + kMarkingLift, p * (1 / kTile)),
                out.put(stone, r, z_at(r) + kMarkingLift, r * (1 / kTile))};
            if (k > 0) {
                Pieces::face(corner, before[0], before[1], now[1]), Pieces::face(corner, before[0], now[1], now[0]);
                Pieces::face(stone, before[2], before[3], now[3]), Pieces::face(stone, before[2], now[3], now[2]);
            }
            before = now;
        }
    }
    while (outline.size() > 3 && distance(outline.front(), outline.back()) <= 0.5f) {
        outline.pop_back();
    }
    model::Mesh& road = out.mesh(surface_texture(surface), false);
    const auto base = static_cast<std::uint32_t>(road.vertices.size());
    for (const Vec2 p : outline) {
        out.put(road, p, z_at(p) + kLift, p * (1 / kTile));
    }
    const auto faces = triangulate(outline);
    for (std::size_t i = 0; i + 2 < faces.size(); i += 3) {
        Pieces::face(road, base + faces[i], base + faces[i + 1], base + faces[i + 2]);
    }
    if (j.lifted) {
        // Its underside; the sides are open where the arms join and small elsewhere.
        model::Mesh& below = out.mesh(kConcrete, false);
        const auto under = static_cast<std::uint32_t>(below.vertices.size());
        for (const Vec2 p : outline) {
            out.put(below, p, j.z - kDeck, p * (1 / kTile), {0, 0, -1});
        }
        for (std::size_t i = 0; i + 2 < faces.size(); i += 3) {
            Pieces::face(below, under + faces[i], under + faces[i + 2], under + faces[i + 1]);
        }
    }
    return out.take();
}

} // namespace oe::roads

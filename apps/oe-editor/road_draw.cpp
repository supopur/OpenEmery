// What the road tools draw over the picture.
#include "road_tools.hpp"

#include "road_icons.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/pick.hpp"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

namespace oe::editor_app {

using namespace roads;
using model::RoadNode;
using model::RoadSegment;

namespace {

constexpr ImU32 kGood = IM_COL32(70, 170, 255, 255), kBad = IM_COL32(235, 70, 60, 255),
                kPicked = IM_COL32(255, 190, 60, 255), kWhiteInk = IM_COL32(255, 255, 255, 255),
                kShadow = IM_COL32(0, 0, 0, 170);

ImU32 faded(ImU32 colour, int alpha) { return (colour & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha) << IM_COL32_A_SHIFT); }

void disc(ImDrawList& d, Vec2 at, float r, ImU32 fill, ImU32 rim = kShadow) {
    d.AddCircleFilled({at.x, at.y}, r + 1.5f, rim);
    d.AddCircleFilled({at.x, at.y}, r, fill);
}

void label(ImDrawList& d, Vec2 at, ImU32 colour, const std::string& text) {
    plate_text(d, {at.x, at.y}, colour, text.c_str());
}

ImU32 link_colour(std::uint32_t seed) {
    static constexpr ImU32 kColours[] = {IM_COL32(90, 190, 255, 255),  IM_COL32(255, 170, 70, 255),
                                         IM_COL32(120, 220, 120, 255), IM_COL32(240, 120, 200, 255),
                                         IM_COL32(230, 220, 90, 255),  IM_COL32(160, 140, 255, 255)};
    return kColours[seed % std::size(kColours)];
}

} // namespace

void RoadTools::line3(ImDrawList& d, const std::vector<Vec3>& points, unsigned colour, float width) const {
    std::vector<std::pair<Vec2, Vec2>> pieces;
    editor::screen_segments(view_.view(size_), points, false, pieces);
    for (const auto& [a, b] : pieces) {
        d.AddLine({from_.x + a.x, from_.y + a.y}, {from_.x + b.x, from_.y + b.y}, colour, width);
    }
}

std::vector<float> RoadTools::stations(const Line& line, float s0, float s1) const {
    constexpr float kOff = 0.25f;                       // pixels a piece may lie beside the curve
    constexpr float kShort = 0.1f * kMetre, kGround = 3 * kMetre; // near by it follows the ground
    std::vector<float> out;
    const auto ground = view_.road_ground();
    const auto pixels = [&](float s) { // for a unit there; 0: behind the camera
        const Vec2 p = line.point(s);
        const float z = ground(p.x, p.y);
        const auto o = screen({p.x, p.y, z}), x = screen({p.x + kMetre, p.y, z}), y = screen({p.x, p.y + kMetre, z});
        if (!o || !x || !y) return 0.0f;
        const float scale = std::max(distance(*o, *x), distance(*o, *y)) / kMetre;
        const bool seen = o->x > from_.x - 100 && o->y > from_.y - 100 && o->x < from_.x + size_.x + 100 && o->y < from_.y + size_.y + 100;
        return seen ? scale : scale / 8;
    };
    for (float s = s0; s < s1 && out.size() < 1024;) {
        out.push_back(s);
        const float scale = std::max(pixels(s), 1e-4f);
        float step = std::max(kGround, 48 / scale);
        const Vec2 a = line.point(s);
        while (step > kShort) {
            const float end = std::min(s + step, s1);
            const Vec2 b = line.point(end);
            bool even = true;
            for (const float t : {0.25f, 0.5f, 0.75f}) {
                even = even && distance(line.point(std::lerp(s, end, t)), mix(a, b, t)) * scale < kOff;
            }
            if (even) break;
            step /= 2;
        }
        s += step;
    }
    out.push_back(s1);
    return out;
}

std::vector<Vec3> RoadTools::lane_points(const LaneRun& lane) const {
    std::vector<Vec3> out;
    if (lane.line.empty() || lane.points.size() < 2) return lane.points;
    for (const float s : stations(lane.line, 0, lane.line.length())) {
        const std::size_t i = std::min(lane.line.index(s), lane.points.size() - 2);
        const float a = lane.line.at(i), b = lane.line.at(i + 1);
        const Vec2 p = lane.line.point(s);
        out.push_back({p.x, p.y, std::lerp(lane.points[i].z, lane.points[i + 1].z, std::clamp((s - a) / std::max(b - a, 1e-3f), 0.0f, 1.0f)) + 4});
    }
    return out;
}

// A strip between two offsets of a line.
void RoadTools::ribbon(ImDrawList& d, const std::function<std::optional<Vec3>(float, float)>& at,
                       const std::vector<float>& along, float left, float right, unsigned colour) const {
    std::optional<Vec2> l, r;
    // Neighbours share an edge: the smoothing of their borders would show as lines.
    const ImDrawListFlags flags = d.Flags;
    d.Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (const float s : along) {
        const auto pl = at(s, left), pr = at(s, right);
        const auto nl = pl ? screen(*pl) : std::nullopt, nr = pr ? screen(*pr) : std::nullopt;
        if (l && r && nl && nr) {
            d.AddQuadFilled({l->x, l->y}, {nl->x, nl->y}, {nr->x, nr->y}, {r->x, r->y}, colour);
        }
        l = nl, r = nr;
    }
    d.Flags = flags;
}

void RoadTools::road_ribbon(ImDrawList& d, std::uint32_t id, unsigned colour) const {
    if (const SegmentShape* shape = layout().shape(id); shape && !shape->line.empty()) {
        ribbon(d, [&](float s, float offset) { return std::optional(on_road(*shape, s, offset)); },
               stations(shape->line, shape->start, std::max(shape->end, shape->start + 1)), shape->section.left(), shape->section.right(), colour);
    }
}

// Arrows along the lanes of a road.
void RoadTools::draw_lanes(ImDrawList& d, std::uint32_t id) const {
    const SegmentShape* shape = layout().shape(id);
    const RoadSegment* segment = roads().segment(id);
    if (!shape || !segment || shape->line.empty()) return;
    const float whole = shape->end - shape->start;
    const int n = std::clamp(static_cast<int>(whole / (18 * kMetre)), 1, 24);
    for (std::size_t i = 0; i < segment->lanes.size(); ++i) {
        const auto& lane = segment->lanes[i];
        if (!lane.direction) continue;
        for (int k = 0; k < n; ++k) {
            const float s = shape->start + whole * (static_cast<float>(k) + 0.5f) / static_cast<float>(n);
            const float way = static_cast<float>(lane.direction) * 1.4f * kMetre, x = shape->section.middle(i);
            const auto tip = screen(on_road(*shape, s + way, x));
            const auto a = screen(on_road(*shape, s - way, x - 0.7f * kMetre)), b = screen(on_road(*shape, s - way, x + 0.7f * kMetre));
            if (tip && a && b) {
                d.AddTriangleFilled({tip->x, tip->y}, {a->x, a->y}, {b->x, b->y},
                                    lane.kind == LaneKind::Car ? IM_COL32(255, 255, 255, 220) : IM_COL32(255, 214, 90, 230));
            }
        }
    }
}

void RoadTools::draw_stroke(ImDrawList& d) const {
    if (!cursor_ok_) return;
    if (cursor_.guide) {
        line3(d, {on_ground(cursor_.guide->first), on_ground(cursor_.guide->second)}, faded(kGood, 170), 1.5f);
    }
    if (corner_ && start_) {
        line3(d, {on_ground(start_->snap.point, start_->lift), on_ground(*corner_), on_ground(cursor_.point, settings_.lift)},
              faded(kGood, 150), 1.5f);
    }
    if (stroke_) {
        const Line line = Line::of(stroke_->curve);
        const Section section = Section::of(stroke_->style.lanes);
        const float whole = std::max(line.length(), 1.0f);
        const auto end_lift = [&](const Snap& s, float own) {
            if (const RoadNode* n = roads().node(s.node)) return n->lift;
            if (const RoadSegment* seg = roads().segment(s.segment)) return roads::lift_at(roads(), *seg, s.t);
            return own;
        };
        const float from = end_lift(stroke_->from, stroke_->lift_from), to = end_lift(stroke_->to, stroke_->lift_to);
        const auto at = [&](float s, float offset) -> std::optional<Vec3> {
            const float t = s / whole;
            return on_ground(line.beside(s, offset), from + (to - from) * t * t * (3 - 2 * t));
        };
        const bool good = why_.empty();
        const std::vector<float> along = stations(line, 0, whole);
        for (std::size_t i = 0; i < stroke_->style.lanes.size(); ++i) {
            ribbon(d, at, along, section.edges[i], section.edges[i + 1],
                   faded(good ? colour_of(stroke_->style.lanes[i].kind) : kBad, settings_.advanced ? 60 : good ? 215 : 150));
        }
        // Traced over the ground's picture, every lane's edge is wanted.
        std::vector<float> edges{section.left(), section.right()};
        if (settings_.advanced) edges = section.edges;
        for (const float edge : edges) {
            std::vector<Vec3> side;
            for (const float s : along) side.push_back(*at(s, edge));
            line3(d, side, good ? kGood : kBad, 2);
        }
        if (from > 0 || to > 0) { // pillars to the ground, to see how high it is
            for (float s = 0; s <= whole; s += std::max(15 * kMetre, whole / 40)) {
                const Vec3 top = *at(s, 0);
                line3(d, {top, on_ground(flat(top))}, faded(kWhiteInk, 120), 1);
            }
        }
        // Where it will make a junction by itself.
        for (const SegmentShape& other : layout().segments) {
            const RoadSegment* seg = roads().segment(other.id);
            for (const Crossing& c : roads::crossings(line, other.line)) {
                const float t = c.s / whole, mine = from + (to - from) * t * t * (3 - 2 * t);
                const float theirs = roads::lift_at(roads(), *seg, c.u / std::max(other.line.length(), 1.0f));
                const auto p = screen(on_ground(c.point, mine));
                if (p && std::abs(mine - theirs) < kClearance) {
                    d.AddCircle({p->x, p->y}, 13, kGood, 0, 2.5f);
                    draw_road_icon(d, RoadIcon::Junction, {p->x, p->y}, 7, kWhiteInk);
                }
            }
        }
        char text[128];
        const Vec2 way = unit(stroke_->curve.tangent(0)), out = stroke_->curve.tangent(1);
        const float turn = std::atan2(cross(way, out), dot(way, out)) * 57.29578f;
        int used = std::snprintf(text, sizeof text, "%.1f m", whole / kMetre);
        if (std::abs(turn) > 1) used += std::snprintf(text + used, sizeof text - static_cast<std::size_t>(used), "   %.0f°", std::abs(turn));
        if (std::abs(to - from) > 0.05f) {
            std::snprintf(text + used, sizeof text - static_cast<std::size_t>(used), "   %.1f %%", std::abs(to - from) / (whole / kMetre) * 100);
        }
        const Vec2 beside{from_.x + mouse_.x + 18, from_.y + mouse_.y + 14};
        label(d, beside, good ? IM_COL32(235, 235, 235, 255) : IM_COL32(255, 150, 140, 255), good ? text : why_);
    }
    if (const auto p = screen(on_ground(cursor_.point, settings_.lift))) {
        const bool held = cursor_.kind == Snap::Kind::Node || cursor_.kind == Snap::Kind::Segment;
        disc(d, *p, held ? 7.0f : 5.0f, held ? kPicked : why_.empty() ? kGood : kBad);
        if (settings_.lift > 0) {
            line3(d, {on_ground(cursor_.point, settings_.lift), on_ground(cursor_.point)}, faded(kWhiteInk, 160), 1.5f);
            if (!stroke_) {
                char text[32];
                std::snprintf(text, sizeof text, "+%.1f m", settings_.lift);
                label(d, {p->x + 14, p->y + 12}, kWhiteInk, text);
            }
        }
    }
    if (start_) {
        if (const auto p = screen(on_ground(start_->snap.point, start_->lift))) disc(d, *p, 6, kGood);
    }
    if (pen_from_) {
        if (const auto tip = ground_under(mouse_, settings_.lift)) {
            const Vec2 other = *pen_from_ * 2.0f - *tip;
            line3(d, {on_ground(other), on_ground(*pen_from_), on_ground(*tip)}, kPicked, 1.5f);
            for (const Vec2 q : {other, *tip}) {
                if (const auto p = screen(on_ground(q))) d.AddRectFilled({p->x - 4, p->y - 4}, {p->x + 4, p->y + 4}, kPicked);
            }
        }
    }
}

void RoadTools::draw_lane_tool(ImDrawList& d) const {
    const auto strip = [&](std::uint32_t segment, std::uint32_t lane, unsigned colour) {
        const SegmentShape* shape = layout().shape(segment);
        if (!shape || lane + 1 >= shape->section.edges.size()) return;
        ribbon(d, [&](float s, float o) { return std::optional(on_road(*shape, s, o)); },
               stations(shape->line, shape->start, shape->end), shape->section.edges[lane], shape->section.edges[lane + 1], colour);
    };
    if (lane_over_) strip(lane_over_->segment, lane_over_->strip, faded(kGood, 70));
    if (lane_.from) strip(lane_.from->segment, lane_.from->strip, faded(kPicked, 60));
    for (const LaneRun& lane : layout().lanes) { // the lanes that end openly
        if (!lane.segment || lane.points.empty()) continue;
        for (const bool end : {false, true}) {
            const std::uint32_t j = end ? lane.to_junction : lane.from_junction;
            if (j == kNone || layout().junctions[j].arms.size() != 1) continue;
            if (const auto p = screen(end ? lane.points.back() : lane.points.front())) disc(d, *p, 5.5f, end ? kPicked : kWhiteInk);
        }
    }
    LaneDraw next = lane_;
    if (lane_cursor_ && !next.points.empty() && distance(next.points.back().at, *lane_cursor_) > 1) {
        next.points.push_back({*lane_cursor_, settings_.lift});
        next.to = lane_over_;
    }
    const bool good = why_.empty();
    float half = 1.6f * kMetre, whole = 0;
    if (const RoadSegment* s = next.from ? roads().segment(next.from->segment) : next.to ? roads().segment(next.to->segment) : nullptr) {
        half = s->lanes[next.from ? next.from->strip : next.to->strip].width * kMetre / 2;
    }
    std::size_t i = 0;
    for (const Curve& c : roads::lane_curves(roads(), next)) {
        const Line line = Line::of(c);
        if (line.empty()) continue;
        const float a = next.points[i].lift, b = next.points[i + 1].lift;
        const auto at = [&](float s, float o) { return std::optional(on_ground(line.beside(s, o), std::lerp(a, b, s / line.length()))); };
        const std::vector<float> along = stations(line, 0, line.length());
        ribbon(d, at, along, -half, half, faded(good ? kGood : kBad, 60));
        for (const float side : {-half, half}) {
            std::vector<Vec3> edge;
            for (const float s : along) edge.push_back(*at(s, side));
            line3(d, edge, good ? kGood : kBad, 2);
        }
        whole += line.length();
        ++i;
    }
    for (const auto& p : next.points) {
        if (const auto x = screen(on_ground(p.at, p.lift))) disc(d, *x, 5, kGood);
    }
    if (lane_cursor_) {
        const float lift = settings_.lift;
        if (const auto p = screen(lane_over_ ? on_ground(*lane_cursor_) : on_ground(*lane_cursor_, lift)))
            disc(d, *p, lane_over_ ? 8.0f : 5.0f, lane_over_ ? kPicked : kGood);
    }
    if (whole > 0) {
        char text[32];
        std::snprintf(text, sizeof text, "%.1f m", whole / kMetre);
        label(d, {from_.x + mouse_.x + 18, from_.y + mouse_.y + 14}, good ? IM_COL32(235, 235, 235, 255) : IM_COL32(255, 150, 140, 255), good ? text : why_);
    }
}

void RoadTools::draw_nodes(ImDrawList& d) const {
    const bool ends = settings_.tool == RoadTool::Gate, junctions = settings_.tool == RoadTool::Junction || settings_.tool == RoadTool::Links;
    for (const Junction& j : layout().junctions) {
        if ((ends && j.arms.size() != 1) || (junctions && !j.joins())) continue;
        const auto p = screen(node_at(j.node));
        if (!p) continue;
        const bool picked = j.node == node_, over = j.node == over_node_;
        const RoadNode* n = roads().node(j.node);
        if (ends) {
            disc(d, *p, over ? 13.0f : 11.0f, n->gate.on ? IM_COL32(46, 140, 80, 255) : IM_COL32(70, 72, 78, 255),
                 picked ? kPicked : kShadow);
            draw_road_icon(d, RoadIcon::Gate, {p->x, p->y}, 7, kWhiteInk);
        } else if (settings_.tool == RoadTool::Junction) {
            disc(d, *p, over || picked ? 14.0f : 12.0f, IM_COL32(48, 50, 56, 240), picked ? kPicked : kShadow);
            draw_road_icon(d, icon_of(j.control), {p->x, p->y}, 8.5f, kWhiteInk);
        } else {
            disc(d, *p, over || picked ? 7.0f : 5.0f, picked ? kPicked : over ? kGood : kWhiteInk);
        }
    }
}

void RoadTools::draw_handles(ImDrawList& d) const {
    if (!settings_.advanced || segments_.size() != 1) return;
    const RoadSegment* s = roads().segment(segments_.front());
    if (!s) return;
    const Curve c = curve_of(roads(), *s);
    const RoadNode &a = *roads().node(s->a), &b = *roads().node(s->b);
    line3(d, {on_ground(c.p0, a.lift), on_ground(c.p1, a.lift)}, kPicked, 1.5f);
    line3(d, {on_ground(c.p3, b.lift), on_ground(c.p2, b.lift)}, kPicked, 1.5f);
    for (const auto& [at, lift] : {std::pair{c.p1, a.lift}, {c.p2, b.lift}}) {
        if (const auto p = screen(on_ground(at, lift))) {
            d.AddRectFilled({p->x - 6, p->y - 6}, {p->x + 6, p->y + 6}, kShadow);
            d.AddRectFilled({p->x - 4.5f, p->y - 4.5f}, {p->x + 4.5f, p->y + 4.5f}, kPicked);
        }
    }
}

void RoadTools::draw_links(ImDrawList& d) const {
    const Layout& l = layout();
    const auto found = l.junction_of.find(node_);
    if (!node_ || found == l.junction_of.end()) return;
    const std::uint32_t index = found->second;
    const auto chosen = link_from_ ? l.lane(link_from_->first, link_from_->second) : kNone;
    for (const LaneRun& way : l.lanes) {
        if (way.segment || way.from_junction != index || way.from == kNone) continue;
        const bool mine = chosen == kNone || way.from == chosen;
        const ImU32 colour = link_colour(way.from);
        const std::vector<Vec3> points = lane_points(way);
        line3(d, points, faded(colour, mine ? 255 : 45), mine ? 3.0f : 1.5f);
    }
    for (std::uint32_t i = 0; i < l.lanes.size(); ++i) {
        const LaneRun& lane = l.lanes[i];
        if (!lane.segment || lane.points.empty()) continue;
        if (lane.to_junction == index) {
            if (const auto p = screen(lane.points.back())) disc(d, *p, i == chosen ? 9.0f : 6.5f, link_colour(i), i == chosen ? kWhiteInk : kShadow);
        }
        if (lane.from_junction == index) {
            if (const auto p = screen(lane.points.front())) {
                disc(d, *p, chosen != kNone ? 7.0f : 4.5f, IM_COL32(40, 42, 46, 255), chosen != kNone ? kWhiteInk : kShadow);
            }
        }
    }
}

void RoadTools::draw_loose(ImDrawList& d) const {
    const Vec2 pointer = from_ + mouse_;
    for (const Loose& l : layout().loose) {
        const RoadNode* n = roads().node(l.node);
        const auto p = screen(on_ground(l.at, n ? n->lift : 0));
        if (!p) continue;
        const bool over = settings_.tool == RoadTool::Junction && distance(*p, pointer) < 15;
        disc(d, *p, over ? 14.0f : 12.0f, kBad, over ? kWhiteInk : kShadow);
        draw_road_icon(d, RoadIcon::Plus, {p->x, p->y}, 7, kWhiteInk);
    }
}

void RoadTools::draw_signs(ImDrawList& d) const {
    for (const RoadSegment& s : roads().segments) {
        for (std::size_t i = 0; i < s.signs.size(); ++i) {
            const auto p = screen(sign_at(s, s.signs[i]));
            if (!p) continue;
            const bool picked = sign_ && sign_->first == s.id && sign_->second == i;
            const float r = picked ? 14.0f : 11.0f;
            d.AddLine({p->x, p->y + r}, {p->x, p->y + r + 10}, IM_COL32(200, 200, 200, 255), 2);
            if (picked) d.AddCircle({p->x, p->y}, r + 3, kPicked, 0, 2.5f);
            if (s.signs[i].kind == model::RoadSignKind::Speed) {
                d.AddCircleFilled({p->x, p->y}, r, IM_COL32(222, 62, 56, 255));
                d.AddCircleFilled({p->x, p->y}, r * 0.76f, IM_COL32(245, 245, 245, 255));
                char text[16];
                std::snprintf(text, sizeof text, "%.0f", s.signs[i].value);
                const float px = r * 0.95f;
                const ImVec2 size = ImGui::GetFont()->CalcTextSizeA(px, 1e9f, 0, text);
                d.AddText(ImGui::GetFont(), px, {p->x - size.x / 2, p->y - size.y / 2}, IM_COL32(28, 28, 30, 255), text);
            } else {
                draw_road_icon(d, icon_of(s.signs[i].kind), {p->x, p->y}, r, kWhiteInk);
            }
        }
    }
}

void RoadTools::draw_badges(ImDrawList& d) const {
    const Vec2 pointer = from_ + mouse_;
    for (const BadgeAt& b : badges()) {
        const Arm& arm = layout().junction(b.node)->arms[b.arm];
        const bool over = distance(b.at, pointer) < 13;
        disc(d, b.at, over ? 14.0f : 12.0f, IM_COL32(48, 50, 56, 235), over ? kWhiteInk : kShadow);
        if (b.badge == Badge::Rule) {
            draw_road_icon(d, layout().junction(b.node)->control == model::JunctionControl::Signals ? RoadIcon::Signals : icon_of(arm.rule),
                           {b.at.x, b.at.y}, 8.5f, kWhiteInk);
        } else {
            draw_road_icon(d, RoadIcon::Crossing, {b.at.x, b.at.y}, 8.5f, arm.crossing ? kWhiteInk : IM_COL32(255, 255, 255, 80));
            if (!arm.crossing) d.AddLine({b.at.x - 8, b.at.y + 8}, {b.at.x + 8, b.at.y - 8}, kBad, 2);
        }
        if (over) {
            label(d, {b.at.x + 16, b.at.y + 8}, kWhiteInk,
                  b.badge == Badge::Rule ? "Right of way" : arm.crossing ? "Remove crossing" : "Add crossing");
        }
    }
}

void RoadTools::draw_traffic(ImDrawList& d) const {
    if (!traffic_) return;
    struct Face {
        std::array<ImVec2, 4> q;
        ImU32 colour;
        float far;
    };
    std::vector<Face> faces;
    const editor::PickView view = view_.view(size_);
    const editor::Ray eye = editor::view_ray(view, {size_.x / 2, size_.y / 2});
    static constexpr ImU32 kPaint[] = {IM_COL32(226, 228, 232, 255), IM_COL32(60, 64, 72, 255), IM_COL32(168, 46, 44, 255),
                                       IM_COL32(48, 88, 150, 255),   IM_COL32(150, 154, 160, 255), IM_COL32(52, 104, 78, 255)};
    const auto box = [&](Vec3 at, float heading, float length, float width, float bottom, float top, ImU32 colour) {
        const Vec2 f{std::cos(heading), std::sin(heading)}, r = right_of(f);
        std::array<ImVec2, 8> c;
        for (int i = 0; i < 8; ++i) {
            const float x = (i == 0 || i == 3 || i == 4 || i == 7) ? -length / 2 : length / 2;
            const float y = i % 4 < 2 ? -width / 2 : width / 2;
            const Vec2 p = flat(at) + f * x + r * y;
            const auto s = editor::project(view, {p.x, p.y, at.z + (i < 4 ? bottom : top)});
            if (!s) return;
            c[static_cast<std::size_t>(i)] = {from_.x + s->x, from_.y + s->y};
        }
        const auto dark = [](ImU32 col, float by) {
            ImVec4 v = ImGui::ColorConvertU32ToFloat4(col);
            v.x *= by, v.y *= by, v.z *= by;
            return ImGui::ColorConvertFloat4ToU32(v);
        };
        const float far = (at.x - eye.origin.x) * eye.direction.x + (at.y - eye.origin.y) * eye.direction.y +
                          (at.z + bottom - eye.origin.z) * eye.direction.z;
        const auto face = [&](std::size_t i, std::size_t j, std::size_t k, std::size_t l, float shade, float nearer) {
            faces.push_back({{c[i], c[j], c[k], c[l]}, dark(colour, shade), far - nearer});
        };
        // The sides turned to the eye; the top last.
        const Vec2 to = Vec2{eye.origin.x, eye.origin.y} - flat(at);
        dot(to, r) < 0 ? face(0, 1, 5, 4, 0.72f, 1) : face(3, 2, 6, 7, 0.72f, 1);
        dot(to, f) < 0 ? face(0, 3, 7, 4, 0.58f, 1) : face(1, 2, 6, 5, 0.58f, 1);
        face(4, 5, 6, 7, 1, 2);
    };
    for (const Preview::Vehicle& v : traffic_->vehicles()) {
        if (traffic_models_.drawn(v)) continue;
        const bool car = v.kind == Preview::Kind::Car;
        const ImU32 paint = car                                  ? kPaint[v.tint % std::size(kPaint)]
                            : v.kind == Preview::Kind::Bus       ? IM_COL32(232, 180, 50, 255)
                                                                 : IM_COL32(210, 40, 36, 255);
        const float width = (car ? 1.8f : 2.4f) * kMetre;
        if (car) {
            box(v.position, v.heading, v.length, width, 0.3f * kMetre, 0.9f * kMetre, paint);
            box(v.position, v.heading, v.length * 0.5f, width * 0.86f, 0.9f * kMetre, 1.45f * kMetre, IM_COL32(44, 50, 58, 255));
        } else {
            box(v.position, v.heading, v.length, width, 0.35f * kMetre, 2.8f * kMetre, paint);
        }
        if (v.braking) {
            const Vec2 back = flat(v.position) - Vec2{std::cos(v.heading), std::sin(v.heading)} * (v.length / 2);
            if (const auto p = screen({back.x, back.y, v.position.z + 0.8f * kMetre})) {
                d.AddCircleFilled({p->x, p->y}, 2.5f, IM_COL32(255, 60, 50, 255));
            }
        }
    }
    for (const Preview::Walker& w : traffic_->walkers()) {
        box(w.position, 0, 0.5f * kMetre, 0.5f * kMetre, 0, 1.75f * kMetre, w.waits ? IM_COL32(240, 170, 70, 255) : IM_COL32(130, 200, 240, 255));
    }
    std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) { return a.far > b.far; });
    for (const Face& f : faces) {
        d.AddConvexPolyFilled(f.q.data(), 4, f.colour);
    }
    for (std::uint32_t i = 0; i < layout().junctions.size(); ++i) {
        const Junction& j = layout().junctions[i];
        for (std::uint32_t a = 0; a < j.arms.size(); ++a) {
            const auto light = traffic_->light(i, a);
            if (light == Preview::Light::None) continue;
            const Vec2 mid = mix(j.arms[a].stop_left, j.arms[a].stop_right, 0.5f);
            if (const auto p = screen(on_ground(mid, roads().node(j.node)->lift + 1))) {
                disc(d, *p, 5.5f, light == Preview::Light::Green    ? IM_COL32(80, 220, 110, 255)
                                  : light == Preview::Light::Yellow ? IM_COL32(250, 204, 60, 255)
                                                                    : IM_COL32(230, 60, 50, 255));
            }
        }
    }
}

void RoadTools::draw(ImDrawList& d, Vec2 from, Vec2 size) {
    from_ = from;
    size_ = size;
    if (!view_.loaded()) return;
    if (traffic_) {
        if (traffic_revision_ != view_.roads_revision()) {
            traffic_revision_ = view_.roads_revision();
            traffic_->rebuild(roads(), layout());
        }
        traffic_->set_density(settings_.density);
        const float dt = std::min(ImGui::GetIO().DeltaTime, 0.1f);
        if (traffic_models_.load(*traffic_)) {
            traffic_->step(dt);
            traffic_models_.show(*traffic_, dt);
            draw_traffic(d);
        }
    }
    if (settings_.advanced) {
        draw_trace(d);
    }
    // Roads without a surface of their own are seen only here.
    for (const auto& segment : roads().segments) {
        if (!settings_.advanced && segment.surface == model::RoadSurface::Hidden) {
            road_ribbon(d, segment.id, faded(kGood, 36));
            draw_lanes(d, segment.id);
        }
    }
    const RoadTool tool = settings_.tool;
    if (over_ && !drag_ && tool != RoadTool::Draw && tool != RoadTool::Lane && tool != RoadTool::Gate && tool != RoadTool::Junction && tool != RoadTool::Links) {
        road_ribbon(d, over_->id, faded(tool == RoadTool::Bulldoze ? kBad : kGood, tool == RoadTool::Bulldoze ? 130 : 70));
        if (tool != RoadTool::Bulldoze) draw_lanes(d, over_->id);
    }
    for (const std::uint32_t id : segments_) {
        road_ribbon(d, id, faded(kPicked, settings_.advanced ? 30 : 60));
        draw_lanes(d, id);
    }
    if (strip_ >= 0 && segments_.size() == 1) { // the strip that is edited
        const SegmentShape* shape = layout().shape(segments_.front());
        if (shape && static_cast<std::size_t>(strip_) + 1 < shape->section.edges.size()) {
            const auto i = static_cast<std::size_t>(strip_);
            ribbon(d, [&](float s, float o) { return std::optional(on_road(*shape, s, o)); },
                   stations(shape->line, shape->start, shape->end),
                   shape->section.edges[i], shape->section.edges[i + 1], faded(kPicked, settings_.advanced ? 70 : 120));
        }
    }
    if (tool == RoadTool::Edit || tool == RoadTool::Gate || tool == RoadTool::Junction || (tool == RoadTool::Links && !node_)) {
        draw_nodes(d);
    }
    if (tool == RoadTool::Draw || tool == RoadTool::Edit || tool == RoadTool::Junction) {
        draw_loose(d);
    }
    switch (tool) {
    case RoadTool::Draw: draw_stroke(d); break;
    case RoadTool::Edit: draw_handles(d); break;
    case RoadTool::Links: draw_links(d); break;
    case RoadTool::Lane: draw_lane_tool(d); break;
    case RoadTool::Junction: draw_badges(d); break;
    case RoadTool::Roundabout: {
        std::optional<Vec2> p;
        if (drag_) {
            p = drag_->grab;
        } else if (const auto at = hovered_ && !ring_at_ ? ground_under(mouse_, 0) : std::nullopt) {
            p = ring_centre(*at);
        }
        if (p) {
            const float r = ring_radius(*p), half = std::min(total_width(settings_.style.lanes) * kMetre / 4, r / 2);
            for (const float radius : {std::max(r - half, 1.0f), r + half}) {
                std::vector<Vec3> ring;
                for (int i = 0; i <= 48; ++i) {
                    const float a = 0.1308997f * static_cast<float>(i);
                    ring.push_back(on_ground(*p + Vec2{std::cos(a), std::sin(a)} * radius));
                }
                line3(d, ring, kGood, 2.5f);
            }
            char text[32];
            std::snprintf(text, sizeof text, "%.1f m", r / kMetre);
            label(d, {from_.x + mouse_.x + 16, from_.y + mouse_.y + 12}, kWhiteInk, text);
        }
        break;
    }
    default: break;
    }
    if (settings_.advanced) {
        draw_signs(d);
        draw_numbers(d);
    }
    if (keys_shown_) draw_keys(d);
}

} // namespace oe::editor_app

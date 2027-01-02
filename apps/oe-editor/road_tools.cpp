#include "road_tools.hpp"

#include "road_icons.hpp"
#include "ui_script.hpp"
#include "widgets.hpp"

#include "oe/editor/landscape.hpp"
#include "oe/editor/pick.hpp"
#include "oe/render/math.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace oe::editor_app {

using model::JunctionControl;
using model::RoadNetwork;
using model::RoadNode;
using model::RoadSegment;
using roads::kMetre;
using namespace roads; // Vec2 operators

namespace {
constexpr float kClick = 5;        // pixels: a press that moved less is a click
constexpr float kDragOut = 14;     // pixels: a press that moved more draws from there to where it ends
constexpr float kNodeReach = 13;   // pixels
constexpr float kBadgeReach = 13;
float apart(Vec2 a, Vec2 b) { return distance(a, b); }
} // namespace

RoadTools::RoadTools(MapView& view, editor::MapEdit& edit, RoadSettings& settings, Log& log) :
    view_(view), edit_(edit), settings_(settings), log_(log), traffic_models_(view) {}

void RoadTools::start() {
    active_ = true;
    view_.document()->selection().clear();
    if (settings_.style.lanes.empty()) {
        settings_.style = settings_.advanced ? traced() : RoadStyle::of(presets().front().presets.front(), hand());
        if (settings_.advanced) settings_.shape = RoadShapeMode::Pen;
    }
}

void RoadTools::stop() {
    cancel_drag();
    active_ = false;
    start_.reset(), corner_.reset(), stroke_.reset(), pressed_.reset(), pen_from_.reset();
    traffic_.reset();
    traffic_models_.hide();
    clear_selection();
}

bool RoadTools::change(const std::string& label, const std::function<void(RoadNetwork&)>& how, std::uint64_t gesture) {
    const auto held = [&](RoadNetwork& r) {
        how(r);
        roads::hold_lanes(r);
    };
    const bool changed = edit_.edit_roads(held, label, gesture);
    if (changed) {
        view_.sync();
        prune();
    }
    return changed;
}

bool RoadTools::styling_selection() const { return settings_.tool == RoadTool::Edit && !segments_.empty(); }

RoadStyle RoadTools::style() const {
    if (styling_selection()) {
        if (const RoadSegment* s = roads().segment(segments_.front())) {
            return RoadStyle::of(*s);
        }
    }
    return settings_.style;
}

void RoadTools::change_style(const std::string& label, const std::function<void(RoadStyle&)>& how,
                             std::uint64_t gesture) {
    if (!styling_selection()) {
        how(settings_.style);
        style_set_ = true;
        return;
    }
    change(label,
           [&](RoadNetwork& r) {
               for (const std::uint32_t id : segments_) {
                   if (const RoadSegment* s = r.segment(id)) {
                       RoadStyle next = RoadStyle::of(*s);
                       how(next);
                       roads::set_style(r, id, next);
                   }
               }
           },
           gesture);
}

void RoadTools::set_tool(RoadTool tool) {
    cancel_drag();
    start_.reset(), corner_.reset(), stroke_.reset(), pen_from_.reset(), link_from_.reset();
    laid_ = 0;
    lane_ = {}, lane_over_.reset(), lane_cursor_.reset();
    settings_.tool = tool;
    if (tool != RoadTool::Edit) {
        segments_.clear();
        strip_ = -1;
    }
    if (tool != RoadTool::Edit && tool != RoadTool::Junction && tool != RoadTool::Gate && tool != RoadTool::Links) {
        node_ = 0;
    }
    if (tool != RoadTool::Sign) {
        sign_.reset();
    }
}

void RoadTools::prune() {
    const RoadNetwork& r = roads();
    std::erase_if(segments_, [&](std::uint32_t id) { return !r.segment(id); });
    if (node_ && !r.node(node_)) {
        node_ = 0;
    }
    if (sign_) {
        const RoadSegment* s = r.segment(sign_->first);
        if (!s || sign_->second >= s->signs.size()) {
            sign_.reset();
        }
    }
    if (link_from_) {
        const RoadSegment* s = r.segment(link_from_->first);
        if (!s || link_from_->second >= s->lanes.size()) {
            link_from_.reset();
        }
    }
    if (const RoadSegment* s = segments_.empty() ? nullptr : r.segment(segments_.front());
        s && strip_ >= static_cast<int>(s->lanes.size())) {
        strip_ = -1;
    }
    if ((lane_.from && (!r.segment(lane_.from->segment) || (lane_.from->node && !r.node(lane_.from->node)))) ||
        (lane_over_ && !r.segment(lane_over_->segment))) {
        lane_ = {}, lane_over_.reset();
    }
    if (start_ && ((start_->snap.node && !r.node(start_->snap.node)) ||
                   (start_->snap.segment && !r.segment(start_->snap.segment)))) {
        start_.reset(), corner_.reset(), stroke_.reset();
        laid_ = 0;
    }
    if (start_ && start_->lane && !r.segment(start_->lane->segment)) start_->lane.reset();
    if (cursor_lane_ && !r.segment(cursor_lane_->segment)) cursor_lane_.reset();
}

void RoadTools::select_segment(std::uint32_t id, bool add) {
    const auto at = std::find(segments_.begin(), segments_.end(), id);
    if (!add) {
        if (segments_.size() != 1 || segments_.front() != id) strip_ = -1;
        segments_.assign(1, id);
    } else if (at != segments_.end()) {
        segments_.erase(at);
    } else {
        segments_.push_back(id);
    }
    node_ = 0;
}

void RoadTools::select_whole(const std::vector<std::uint32_t>& from) {
    std::vector<std::uint32_t> all;
    for (const std::uint32_t id : from) {
        for (const std::uint32_t other : roads::whole_road(roads(), id)) {
            if (std::find(all.begin(), all.end(), other) == all.end()) all.push_back(other);
        }
    }
    segments_ = std::move(all);
    node_ = 0;
    strip_ = -1;
}

void RoadTools::select_node(std::uint32_t id) {
    if (id != node_) link_from_.reset();
    segments_.clear();
    strip_ = -1;
    node_ = id;
}

void RoadTools::clear_selection() {
    segments_.clear();
    node_ = 0;
    strip_ = -1;
    sign_.reset(), link_from_.reset();
}

void RoadTools::remove_selected() {
    if (sign_) {
        const auto [segment, index] = *sign_;
        change("Remove sign", [&](RoadNetwork& r) {
            auto& signs = r.segment(segment)->signs;
            signs.erase(signs.begin() + static_cast<std::ptrdiff_t>(index));
        });
        sign_.reset();
    } else if (!segments_.empty()) {
        const auto gone = segments_;
        change(gone.size() == 1 ? "Remove road" : "Remove roads", [&](RoadNetwork& r) {
            for (const std::uint32_t id : gone) roads::remove_segment(r, id);
        });
    } else if (node_ && settings_.tool == RoadTool::Edit) {
        const std::uint32_t gone = node_;
        change("Remove node", [&](RoadNetwork& r) { roads::remove_node(r, gone); });
    }
}

// --- Where things are --------------------------------------------------------------------------

std::optional<Vec2> RoadTools::screen(Vec3 p) const {
    const auto s = editor::project(view_.view(size_), p);
    return s ? std::optional(Vec2{from_.x + s->x, from_.y + s->y}) : std::nullopt;
}

Vec3 RoadTools::on_road(const SegmentShape& shape, float s, float offset) const {
    const Vec2 p = shape.line.beside(s, offset);
    return {p.x, p.y, roads::height_at(shape, s, p, view_.road_ground()) + 4};
}

Vec3 RoadTools::on_ground(Vec2 p, float lift) const {
    return {p.x, p.y, view_.terrain_height(p.x, p.y).value_or(0) + lift * kMetre + 4};
}

Vec3 RoadTools::node_at(std::uint32_t id) const {
    const RoadNode* n = roads().node(id);
    return n ? on_ground(n->position, n->lift) : Vec3{};
}

std::optional<Vec2> RoadTools::ground_under(Vec2 mouse, float lift) const {
    const auto hit = view_.terrain_at(mouse, size_);
    if (!hit) {
        return std::nullopt;
    }
    Vec2 p = flat(*hit);
    if (lift > 0) { // where the ray passes that far above the ground
        const editor::Ray ray = editor::view_ray(view_.view(size_), mouse);
        if (ray.direction.z < -0.02f) {
            for (int i = 0; i < 6; ++i) {
                const float z = view_.terrain_height(p.x, p.y).value_or(hit->z) + lift * kMetre;
                const float t = (z - ray.origin.z) / ray.direction.z;
                p = {ray.origin.x + ray.direction.x * t, ray.origin.y + ray.direction.y * t};
            }
        }
    }
    return p;
}

std::optional<RoadTools::SegmentHit> RoadTools::segment_under(Vec2 mouse) const {
    const auto hit = view_.terrain_at(mouse, size_);
    const editor::Ray ray = editor::view_ray(view_.view(size_), mouse);
    const Ground ground = view_.road_ground();
    std::optional<SegmentHit> best;
    float top = -1e30f;
    for (const SegmentShape& shape : layout().segments) {
        if (shape.line.empty()) continue;
        Vec2 p;
        if (shape.lifted) {
            if (ray.direction.z > -0.02f) continue;
            float z = (shape.z_a + shape.z_b) / 2;
            for (int i = 0; i < 4; ++i) {
                const float t = (z - ray.origin.z) / ray.direction.z;
                p = {ray.origin.x + ray.direction.x * t, ray.origin.y + ray.direction.y * t};
                const auto near = shape.line.nearest(p);
                z = roads::height_at(shape, near.s, near.distance < 100 * kMetre ? shape.line.point(near.s) : p, ground);
            }
        } else if (hit) {
            p = flat(*hit);
        } else {
            continue;
        }
        const auto near = shape.line.nearest(p);
        const float spare = 0.6f * kMetre;
        if (near.distance > std::max(shape.section.right(), -shape.section.left()) + spare ||
            near.side < shape.section.left() - spare || near.side > shape.section.right() + spare) {
            continue;
        }
        const Vec3 at = on_road(shape, near.s, near.side);
        if (at.z > top) {
            top = at.z;
            best = SegmentHit{shape.id, near.s, near.s / std::max(shape.line.length(), 1.0f), near.side, at};
        }
    }
    return best;
}

std::uint32_t RoadTools::node_under(Vec2 mouse, bool junctions_only) const {
    std::uint32_t best = 0;
    float reach = kNodeReach;
    const Vec2 pointer = from_ + mouse;
    const float want = settings_.tool == RoadTool::Draw ? cursor_lift_ : settings_.lift;
    for (const Junction& j : layout().junctions) {
        if (junctions_only && !j.joins()) continue;
        const RoadNode* n = roads().node(j.node);
        if (!n || std::abs(n->lift - want) >= roads::kClearance) continue;
        if (const auto p = screen(node_at(j.node))) {
            if (const float d = apart(*p, pointer); d < reach) {
                reach = d;
                best = j.node;
            }
        }
    }
    if (best || !junctions_only) {
        return best;
    }
    for (const Junction& j : layout().junctions) { // anywhere on it
        if (!j.real()) continue;
        const RoadNode* n = roads().node(j.node);
        if (!n || std::abs(n->lift - want) >= roads::kClearance) continue;
        if (const auto p = ground_under(mouse, n->lift); p && distance(*p, j.centre) < j.radius) {
            return j.node;
        }
    }
    return 0;
}

Vec3 RoadTools::sign_at(const RoadSegment& segment, const model::RoadSign& sign) const {
    const SegmentShape* shape = layout().shape(segment.id);
    if (!shape || shape->line.empty()) return {};
    const bool right = (sign.direction > 0) == (hand() > 0);
    const float beside = right ? shape->section.kerb_right + kMetre : shape->section.kerb_left - kMetre;
    Vec3 p = on_road(*shape, sign.at * shape->line.length(), beside);
    p.z += 1.6f * kMetre;
    return p;
}

std::vector<RoadTools::BadgeAt> RoadTools::badges() const {
    std::vector<BadgeAt> out;
    const bool all = settings_.tool == RoadTool::Junction;
    for (const Junction& j : layout().junctions) {
        if (!j.ruled() || !(j.node == node_ || (all && j.node == over_node_))) continue;
        for (std::uint32_t a = 0; a < j.arms.size(); ++a) {
            const Arm& arm = j.arms[a];
            const SegmentShape& shape = layout().segments[arm.shape];
            const float along = arm.trim + 3.5f * kMetre;
            const float s = arm.at_a ? along : shape.line.length() - along;
            if (s < 0 || s > shape.line.length()) continue;
            if (arm.lanes_in > 0) {
                if (const auto p = screen(on_road(shape, s, 0))) out.push_back({Badge::Rule, j.node, a, *p});
            }
            const float beside = (arm.at_a ? -1.0f : 1.0f) * static_cast<float>(hand());
            const float edge = beside > 0 ? shape.section.right() : shape.section.left();
            if (!j.real() || arm.single) continue;
            if (const auto p = screen(on_road(shape, s, edge))) out.push_back({Badge::Crossing, j.node, a, *p});
        }
    }
    return out;
}

// --- Drawing roads -----------------------------------------------------------------------------

bool RoadTools::follow_deck() const {
    return start_ && !start_->manual_height && settings_.lift == 0 && !ImGui::GetIO().KeyCtrl;
}

void RoadTools::settle_slip() {
    slip_.reset();
    if (!stroke_ || !start_) return;
    if (follow_deck()) {
        roads::find_deck(roads(), *stroke_, [&](Vec3 p) { return view_.ground_height(p, {}); });
    }
    if (!settings_.advanced || stroke_->deck_t > 0) return;
    slip_ = roads::slip(roads(), *stroke_, start_->lane, cursor_lane_);
    if (slip_) stroke_->curve = slip_->curve;
}

void RoadTools::update_stroke() {
    if (pen_from_) return; // the point and its height stay while its handle is pulled
    stroke_.reset(), slip_.reset();
    why_.clear();
    auto p = hovered_ || pressed_ ? ground_under(mouse_, settings_.lift) : std::nullopt;
    cursor_ok_ = p.has_value();
    if (!p) {
        return;
    }
    SnapOptions options = settings_.snap;
    if (ImGui::GetIO().KeyCtrl) { // free while it is held
        options.roads = options.nodes = options.angle = options.length = options.guides = options.grid = false;
    }
    // A reach on the ground that looks the same from near and far.
    if (const auto q = ground_under({mouse_.x + 14, mouse_.y}, settings_.lift)) {
        options.reach = std::clamp(distance(*p, *q), 1.5f * kMetre, 12 * kMetre);
    }
    const RoadNetwork& r = roads();
    const Ground ground = view_.road_ground();
    cursor_lift_ = settings_.lift;
    if (follow_deck()) {
        // The terrain hit can be well behind the bridge in an oblique view. Test where the ray
        // crosses the approach's level instead, before a snap to the road underneath can win.
        const editor::Ray ray = editor::view_ray(view_.view(size_), mouse_);
        const Vec2 a = start_->snap.point;
        const float z = ground(a.x, a.y) + start_->lift * kMetre;
        if (ray.direction.z < -0.02f && ray.origin.z > z) {
            const Vec2 at = flat(ray.origin) + flat(ray.direction) * ((z - ray.origin.z) / ray.direction.z);
            const float lift = roads::deck_lift({a.x, a.y, z}, at, ground,
                                                [&](Vec3 q) { return view_.ground_height(q, {}); });
            if (lift > 0) {
                p = at;
                cursor_lift_ = lift;
            }
        }
    }
    const std::optional<Vec2> from = corner_ ? corner_ : start_ ? std::optional(start_->snap.point) : std::nullopt;
    const std::optional<Vec2> along =
        corner_ && start_ ? std::optional(unit(*corner_ - start_->snap.point)) : start_ ? start_->along : std::nullopt;
    if (settings_.shape == RoadShapeMode::Smooth || settings_.shape == RoadShapeMode::Pen) {
        options.angle = options.angle && !along;
    }
    const bool deck = cursor_lift_ != settings_.lift;
    const SnapLevel level{ground, ground(p->x, p->y) + cursor_lift_ * kMetre,
                          !start_ && cursor_lift_ == 0 ? over_node_ : 0};
    cursor_ = roads::snap(r, *p, options, from, along, level);
    if (cursor_.node) {
        cursor_lift_ = r.node(cursor_.node)->lift;
    } else if (cursor_.segment) {
        cursor_lift_ = roads::lift_at(r, *r.segment(cursor_.segment), cursor_.t, ground);
    }
    if (deck && !cursor_.node && !cursor_.segment) { // the surface was confirmed here, not on a guide
        cursor_ = {};
        cursor_.point = *p;
    }
    cursor_lane_ = settings_.advanced && (cursor_.node || cursor_.segment) ? lane_under(mouse_) : std::nullopt;
    if (!start_) {
        return;
    }
    Draw d;
    d.from = start_->snap;
    d.to = cursor_;
    d.lift_from = start_->lift;
    d.lift_to = cursor_lift_;
    d.ground = ground;
    d.style = settings_.style;
    const Vec2 a = start_->snap.point, b = cursor_.point;
    if (distance(a, b) < 1) {
        return;
    }
    switch (settings_.shape) {
    case RoadShapeMode::Straight: d.curve = straight(a, b); break;
    case RoadShapeMode::Curve: d.curve = corner_ ? bend(a, *corner_, b) : straight(a, b); break;
    case RoadShapeMode::Smooth: d.curve = start_->along ? onwards(a, *start_->along, b) : straight(a, b); break;
    case RoadShapeMode::Pen: d.curve = pen_curve(b); break;
    }
    stroke_ = d;
    settle_slip();
    why_ = slip_ ? roads::check(r, slip_->lane) : roads::check(r, *stroke_);
}

// A spline through the points, but where a handle was pulled out of one.
Curve RoadTools::pen_curve(Vec2 to) const {
    const Vec2 a = start_->snap.point;
    if (start_->handle) {
        Curve c = spline(a, to, unit(*start_->handle));
        c.p1 = a + *start_->handle;
        return c;
    }
    if (const RoadSegment* s = roads().segment(start_->before)) {
        const RoadNode* far = roads().node(s->a == start_->snap.node ? s->b : s->a);
        if (far) return spline(a, to, spline_direction(far->position, a, to));
    }
    return spline(a, to, start_->along);
}

// A point was set: by a click, or where a drag ended. `handle`: pulled out of it by the pen.
void RoadTools::place_point(Vec2 handle) {
    if (!start_) {
        Anchor a;
        a.snap = cursor_;
        a.lift = cursor_lift_;
        a.lane = cursor_lane_;
        a.along = cursor_.node ? roads::way_on(roads(), cursor_.node) : std::nullopt;
        if (length(handle) > kMetre) {
            a.handle = handle;
            a.along = unit(handle);
        }
        start_ = a;
        take_style(cursor_.node);
        return;
    }
    if (settings_.shape == RoadShapeMode::Curve && !corner_) {
        if (distance(start_->snap.point, cursor_.point) > kMetre) corner_ = cursor_.point;
        return;
    }
    if (stroke_ && length(handle) > kMetre && !(slip_ && slip_->lane.to)) { // a lane has its own way there
        stroke_->curve.p2 = stroke_->curve.p3 - handle;
        if (!start_->handle && !start_->along) stroke_->curve.p1 = mix(stroke_->curve.p0, stroke_->curve.p2, 1.0f / 3);
        if (slip_) slip_->curve = stroke_->curve;
        else if (follow_deck()) {
            roads::find_deck(roads(), *stroke_, [&](Vec3 p) { return view_.ground_height(p, {}); });
        }
        why_ = slip_ ? roads::check(roads(), slip_->lane) : roads::check(roads(), *stroke_);
    }
    if (stroke_ && lay() && length(handle) > kMetre && start_) {
        start_->handle = handle;
        start_->before = 0;
        start_->along = unit(handle);
    }
}

// What is drawn on from a road's end is that road, unless another one was set up for it.
void RoadTools::take_style(std::uint32_t node) {
    const auto at = segments_at(roads(), node);
    if (!settings_.advanced || style_set_ || at.size() != 1) return;
    const RoadSegment& s = *roads().segment(at.front());
    settings_.style = RoadStyle::of(s);
    if (s.a == node) roads::reverse(settings_.style.lanes);
}

void RoadTools::continue_from(std::uint32_t node) {
    const RoadNode* n = roads().node(node);
    if (!n) return;
    const Vec2 at = n->position;
    const float lift = n->lift;
    set_tool(RoadTool::Draw);
    style_set_ = false;
    take_style(node);
    settings_.lift = lift;
    Anchor a;
    a.snap.kind = Snap::Kind::Node;
    a.snap.node = node;
    a.snap.point = at;
    a.lift = lift;
    a.along = roads::way_on(roads(), node);
    start_ = a;
}

void RoadTools::edit_under(Vec2 mouse) {
    const std::uint32_t node = node_under(mouse);
    const auto road = node ? std::nullopt : segment_under(mouse);
    if (!node && !road) return;
    set_tool(RoadTool::Edit);
    if (node) {
        select_node(node);
        return;
    }
    select_segment(road->id, false);
    if (const SegmentShape* shape = layout().shape(road->id); shape && settings_.advanced) {
        const auto& edges = shape->section.edges;
        const auto after = std::upper_bound(edges.begin(), edges.end(), road->side);
        strip_ = std::clamp(static_cast<int>(after - edges.begin()) - 1, 0, static_cast<int>(edges.size()) - 2);
    }
}

bool RoadTools::lay() {
    const Draw stroke = *stroke_;
    const std::optional<Slip> slip = std::exchange(slip_, {});
    Drawn drawn;
    std::string problem;
    const bool level = settings_.level_ground, pen = settings_.shape == RoadShapeMode::Pen;
    const std::uint32_t before = pen && !start_->handle ? start_->before : 0, at = start_->snap.node;
    const auto junctions = [&] {
        return std::count_if(layout().junctions.begin(), layout().junctions.end(), [](const Junction& j) { return j.real(); });
    };
    const auto had = junctions();
    if (level) edit_.history().begin("Draw road");
    const bool done = change("Draw road", [&](RoadNetwork& r) {
        if (auto made = slip ? roads::draw(r, stroke, *slip) : roads::draw(r, stroke)) {
            drawn = std::move(*made);
            if (before) roads::aim(r, before, at, stroke.curve.tangent(0) * -1.0f); // one curve through the point
        } else {
            problem = made.error().message;
        }
    });
    if (level) {
        if (done) grade(drawn.segments);
        edit_.history().end();
        view_.sync();
    }
    if (!done) {
        log_.add("Road: " + (problem.empty() ? std::string("nothing to draw") : problem));
        return false;
    }
    if (const auto made = junctions() - had; made > 0) {
        log_.add(std::to_string(made) + (made == 1 ? " junction made" : " junctions made"));
    } else if (segments_at(roads(), drawn.last).size() > 1) {
        log_.add("Roads joined");
    }
    ++laid_;
    stroke_.reset();
    corner_.reset();
    // On from there, unless it met another road.
    const RoadNode* last = roads().node(drawn.last);
    style_set_ = false;
    if (!last || segments_at(roads(), drawn.last).size() > 1) {
        start_.reset();
        laid_ = 0;
        return true;
    }
    Anchor next;
    next.snap.kind = Snap::Kind::Node;
    next.snap.node = drawn.last;
    next.snap.point = last->position;
    next.lift = last->lift;
    next.along = stroke.curve.tangent(1);
    if (pen && !drawn.segments.empty()) next.before = drawn.segments.back();
    start_ = next;
    return true;
}

// The lane under the pointer; a road's end is taken from a little beyond it.
std::optional<LanePlace> RoadTools::lane_under(Vec2 mouse) const {
    const auto hit = segment_under(mouse);
    if (!hit) {
        return {};
    }
    const SegmentShape* shape = layout().shape(hit->id);
    return shape ? roads::lane_place(roads(), layout(), hit->id, hit->s, hit->side) : std::nullopt;
}

void RoadTools::update_lane() {
    why_.clear();
    lane_over_.reset(), lane_cursor_.reset();
    if (!hovered_ && !pressed_) return;
    if (!ImGui::GetIO().KeyCtrl) lane_over_ = lane_under(mouse_);
    lane_cursor_ = lane_over_ ? std::optional(lane_over_->point) : ground_under(mouse_, settings_.lift);
    if (lane_cursor_ && !lane_.points.empty() && distance(lane_.points.back().at, *lane_cursor_) > 1) {
        LaneDraw next = lane_;
        next.points.push_back({*lane_cursor_, settings_.lift});
        next.to = lane_over_;
        why_ = roads::check(roads(), next);
    }
}

void RoadTools::lane_point() {
    if (!lane_cursor_) return;
    if (lane_.points.empty()) {
        lane_.from = lane_over_;
        lane_.style = settings_.style;
        lane_.ground = view_.road_ground();
        lane_.points = {{*lane_cursor_, settings_.lift}};
        return;
    }
    if (distance(lane_.points.back().at, *lane_cursor_) < 1) return;
    if (!why_.empty()) {
        log_.add("Lane: " + why_);
        return;
    }
    lane_.points.push_back({*lane_cursor_, settings_.lift});
    if (lane_over_) { // from lane to lane: done
        lane_.to = lane_over_;
        finish_lane();
    }
}

void RoadTools::finish_lane() {
    const LaneDraw lane = std::exchange(lane_, {});
    if (lane.points.size() < 2) return;
    std::string problem;
    const bool done = change("Draw lane", [&](RoadNetwork& r) {
        if (const auto made = roads::draw(r, lane); !made) problem = made.error().message;
    });
    log_.add(!done ? "Lane: " + problem : lane.from && lane.to ? "Lanes connected" : "Lane added");
}

// Cuts and fills the ground to a smooth bed for roads that lie on it.
void RoadTools::grade(const std::vector<std::uint32_t>& ids) {
    std::vector<model::MapEntity> beds;
    for (const std::uint32_t id : ids) {
        const SegmentShape* shape = layout().shape(id);
        if (!shape || shape->lifted || shape->line.empty()) continue;
        const float whole = shape->line.length();
        const int n = std::max(2, static_cast<int>(whole / (4 * kMetre)));
        std::vector<Vec3> points;
        for (int i = 0; i <= n; ++i) {
            const Vec2 p = shape->line.point(whole * static_cast<float>(i) / static_cast<float>(n));
            points.push_back({p.x, p.y, view_.terrain_height(p.x, p.y).value_or(0)});
        }
        // The heights evened out over some 40 m, the ends as they are.
        for (int pass = 0; pass < 12; ++pass) {
            auto next = points;
            for (std::size_t i = 1; i + 1 < points.size(); ++i) {
                next[i].z = (points[i - 1].z + 2 * points[i].z + points[i + 1].z) / 4;
            }
            points = std::move(next);
        }
        model::MapEntity bed;
        bed.kind = model::MapEntityKind::Street;
        const float half = std::max(shape->section.right(), -shape->section.left());
        bed.widths.assign(points.size(), half / 2); // stored as a quarter of the width
        bed.points = std::move(points);
        beds.push_back(std::move(bed));
    }
    for (const auto& bed : beds) {
        editor::grade_road(edit_, bed, 0.5f * kMetre, 4 * kMetre);
    }
}

void RoadTools::step_lift(float by) {
    if (settings_.tool == RoadTool::Edit && node_) {
        change("Node height",
               [&](RoadNetwork& r) {
                   RoadNode& n = *r.node(node_);
                   n.lift = std::clamp(n.lift + by * settings_.lift_step, 0.0f, kMaxLift);
               });
        return;
    }
    settings_.lift = std::clamp(settings_.lift + by * settings_.lift_step, 0.0f, kMaxLift);
    if (start_) start_->manual_height = true;
}

// --- The pointer -------------------------------------------------------------------------------

bool RoadTools::viewport(Vec2 mouse, Vec2 size, bool hovered, bool pressed, bool right_clicked) {
    const ImGuiIO& io = ImGui::GetIO();
    mouse_ = mouse;
    size_ = size;
    hovered_ = hovered;
    if (!view_.loaded()) {
        return false;
    }
    prune();
    if (ring_at_ && apart(*ring_at_, mouse) > kNodeReach) ring_at_.reset();
    const bool down = io.MouseDown[ImGuiMouseButton_Left];
    if (right_clicked) {
        if (start_ || drag_) {
            cancel_drag();
            start_.reset(), corner_.reset(), stroke_.reset(), pen_from_.reset();
            laid_ = 0;
        } else if (!lane_.points.empty()) {
            finish_lane();
        } else if (segments_.empty() && !node_ && !sign_ && !link_from_) {
            edit_under(mouse);
        } else {
            clear_selection();
        }
        return false;
    }
    if (hovered && !drag_ && ImGui::IsMouseReleased(ImGuiMouseButton_Middle) &&
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Middle] < 16) { // a click; a drag moves the view
        pick_road();
    }
    if (!drag_) {
        over_node_ = hovered ? node_under(mouse, settings_.tool == RoadTool::Junction || settings_.tool == RoadTool::Links) : 0;
        over_ = hovered && !over_node_ ? segment_under(mouse) : std::nullopt;
    }
    if (settings_.tool == RoadTool::Draw) {
        update_stroke();
    } else if (settings_.tool == RoadTool::Lane) {
        update_lane();
    }
    if (pressed) {
        pressed_ = mouse;
        started_now_ = false;
        press();
    } else if (pressed_ && down) {
        if (drag_ && (drag_->moved || apart(*pressed_, mouse) > kClick)) {
            drag_->moved = true;
            drag_to();
        }
    }
    if (pressed_ && !down) {
        const bool clicked = apart(*pressed_, mouse) <= kClick;
        release(clicked);
        pressed_.reset();
        drag_.reset();
        pen_from_.reset();
    }
    return pressed_.has_value();
}

void RoadTools::begin_drag(Drag::Kind kind, std::uint32_t id, std::size_t index, float t) {
    drag_.emplace();
    drag_->kind = kind;
    drag_->id = id;
    drag_->index = index;
    drag_->t = t;
    drag_->gesture = edit_.new_gesture();
    drag_->before = roads();
    drag_->screen = mouse_;
    drag_->grab = ground_under(mouse_, 0).value_or(Vec2{});
}

void RoadTools::press() {
    switch (settings_.tool) {
    case RoadTool::Draw:
        if (!cursor_ok_) return;
        if (settings_.shape == RoadShapeMode::Pen) {
            pen_from_ = cursor_.point;
        } else if (!start_) {
            place_point({});
            started_now_ = true;
        }
        break;
    case RoadTool::Edit: {
        if (settings_.advanced && segments_.size() == 1) { // the handles of the curve
            const RoadSegment& s = *roads().segment(segments_.front());
            const Curve c = curve_of(roads(), s);
            const RoadNode &a = *roads().node(s.a), &b = *roads().node(s.b);
            const Vec2 pointer = from_ + mouse_;
            for (const bool first : {true, false}) {
                const auto p = screen(on_ground(first ? c.p1 : c.p2, first ? a.lift : b.lift));
                if (p && apart(*p, pointer) < kNodeReach) {
                    begin_drag(first ? Drag::Kind::HandleA : Drag::Kind::HandleB, s.id);
                    return;
                }
            }
        }
        if (over_node_) {
            begin_drag(Drag::Kind::Node, over_node_);
        } else if (over_) {
            const RoadSegment& s = *roads().segment(over_->id);
            begin_drag(Drag::Kind::Bend, over_->id, 0,
                       std::clamp(parameter_near(curve_of(roads(), s), flat(over_->point)), 0.15f, 0.85f));
        }
        break;
    }
    case RoadTool::Upgrade:
    case RoadTool::Bulldoze:
        if (ImGui::GetIO().KeyShift && settings_.tool == RoadTool::Bulldoze) {
            if (over_) {
                const auto gone = roads::whole_road(roads(), over_->id);
                change("Remove roads", [&](RoadNetwork& to) {
                    for (const std::uint32_t id : gone) roads::remove_segment(to, id);
                });
                over_.reset();
            }
        } else if (!ImGui::GetIO().KeyShift || settings_.tool == RoadTool::Bulldoze) {
            begin_drag(Drag::Kind::Paint, 0);
            drag_to();
        }
        break;
    case RoadTool::Roundabout:
        begin_drag(Drag::Kind::Radius, over_node_);
        drag_->grab = ring_centre(drag_->grab);
        break;
    case RoadTool::Sign: {
        const Vec2 pointer = from_ + mouse_;
        for (const RoadSegment& s : roads().segments) {
            for (std::size_t i = 0; i < s.signs.size(); ++i) {
                if (const auto p = screen(sign_at(s, s.signs[i])); p && apart(*p, pointer) < kBadgeReach) {
                    sign_ = {s.id, i};
                    begin_drag(Drag::Kind::Sign, s.id, i);
                    return;
                }
            }
        }
        break;
    }
    default: break;
    }
}

void RoadTools::drag_to() {
    Drag& d = *drag_;
    const auto apply = [&](const char* label, const std::function<void(RoadNetwork&)>& how) {
        const RoadNetwork before = d.before; // always from where it was, so that nothing adds up
        change(label,
               [&](RoadNetwork& r) {
                   r = before;
                   how(r);
               },
               d.gesture);
    };
    switch (d.kind) {
    case Drag::Kind::Node: {
        const RoadNode* n = d.before.node(d.id);
        auto p = n ? ground_under(mouse_, n->lift) : std::nullopt;
        if (!p) return;
        if (!ImGui::GetIO().KeyCtrl) {
            SnapOptions options = settings_.snap;
            options.angle = options.length = options.roads = false;
            options.reach = 2 * kMetre;
            RoadNetwork others = d.before; // guides of its own roads would hold it where it is
            for (const std::uint32_t id : segments_at(d.before, d.id)) {
                std::erase_if(others.segments, [&](const RoadSegment& s) { return s.id == id; });
            }
            const Ground ground = view_.road_ground();
            const SnapLevel level{ground, ground(p->x, p->y) + n->lift * kMetre, 0, *p};
            *p = roads::snap(others, *p, options, {}, {}, level).point;
            if (segments_at(d.before, d.id).size() == 1 && settings_.snap.roads) { // an end onto a road
                RoadNetwork there = others;
                SnapOptions onto;
                onto.angle = onto.guides = false;
                onto.reach = 2 * kMetre;
                const auto on = ground_under(mouse_, n->lift);
                const float onto_z = on ? ground(on->x, on->y) + n->lift * kMetre : level.z;
                const SnapLevel onto_level{ground, onto_z, 0, on.value_or(*p)};
                const Snap s = roads::snap(there, on.value_or(*p), onto, {}, {}, onto_level);
                const RoadSegment* road = there.segment(s.segment);
                if (road && std::abs(roads::lift_at(there, *road, s.t, view_.road_ground()) - n->lift) < 1) {
                    *p = s.point;
                }
            }
            for (const RoadNode& other : d.before.nodes) { // onto another node: they become one
                if (other.id != d.id && std::abs(other.lift - n->lift) < 1 && distance(other.position, *p) < 4 * kMetre) {
                    *p = other.position;
                }
            }
        }
        apply("Move node", [&](RoadNetwork& to) { roads::move_node(to, d.id, *p); });
        break;
    }
    case Drag::Kind::HandleA:
    case Drag::Kind::HandleB: {
        const bool first = d.kind == Drag::Kind::HandleA;
        const RoadSegment* s = d.before.segment(d.id);
        const RoadNode* n = s ? d.before.node(first ? s->a : s->b) : nullptr;
        const auto p = n ? ground_under(mouse_, n->lift) : std::nullopt;
        if (!p) return;
        apply("Bend road", [&](RoadNetwork& to) {
            RoadSegment& seg = *to.segment(d.id);
            const Curve bent = curve_of(d.before, *s);
            const Vec2 handle = *p - (d.kind == Drag::Kind::HandleA ? bent.p0 : bent.p3);
            (first ? seg.handle_a : seg.handle_b) = handle;
            // The road on the other side of a plain node stays smooth; with Shift or at a junction not.
            const auto around = segments_at(to, n->id);
            if (around.size() == 2 && !ImGui::GetIO().KeyShift) {
                RoadSegment& other = *to.segment(around[0] == d.id ? around[1] : around[0]);
                Vec2& theirs = other.a == n->id ? other.handle_a : other.handle_b;
                if (length(handle) > 1) theirs = unit(handle) * -length(theirs);
            }
        });
        break;
    }
    case Drag::Kind::Bend: {
        const auto p = ground_under(mouse_, 0);
        if (!p) return;
        apply("Bend road", [&](RoadNetwork& to) {
            RoadSegment& s = *to.segment(d.id);
            // So that the point that was taken stays under the pointer.
            const float u = 1 - d.t;
            const Vec2 by = (*p - d.grab) * (1 / (3 * d.t * u * (u * u + d.t * d.t)));
            s.handle_a = s.handle_a + by * u;
            s.handle_b = s.handle_b + by * d.t;
        });
        break;
    }
    case Drag::Kind::Sign: {
        const SegmentShape* shape = layout().shape(d.id);
        const auto p = ground_under(mouse_, 0);
        if (!shape || !p) return;
        const auto near = shape->line.nearest(*p);
        apply("Move sign", [&](RoadNetwork& to) {
            model::RoadSign& sign = to.segment(d.id)->signs[d.index];
            sign.at = std::clamp(near.s / std::max(shape->line.length(), 1.0f), 0.0f, 1.0f);
            sign.direction = static_cast<std::int8_t>((near.side > 0) == (hand() > 0) ? 1 : -1);
        });
        break;
    }
    case Drag::Kind::Paint: {
        const auto hit = segment_under(mouse_);
        if (!hit || std::find(d.done.begin(), d.done.end(), hit->id) != d.done.end()) return;
        d.done.push_back(hit->id);
        const std::uint32_t id = hit->id;
        if (settings_.tool == RoadTool::Bulldoze) {
            change("Remove road", [&](RoadNetwork& to) { roads::remove_segment(to, id); }, d.gesture);
        } else {
            change("Change road",
                   [&](RoadNetwork& to) {
                       // The first lane's direction of a one-way road is kept: it is only its look that changes.
                       RoadStyle next = settings_.style;
                       const auto old = RoadStyle::of(*to.segment(id));
                       if (one_way(next.lanes) && one_way(old.lanes)) {
                           const auto way = [](const Lanes& lanes) {
                               for (const auto& l : lanes) {
                                   if (is_driven(l.kind) && l.direction) return static_cast<int>(l.direction);
                               }
                               return 1;
                           };
                           if (way(next.lanes) != way(old.lanes)) roads::reverse(next.lanes);
                       }
                       roads::set_style(to, id, next);
                   },
                   d.gesture);
        }
        over_.reset();
        break;
    }
    case Drag::Kind::Radius:
        if (const auto p = ground_under(mouse_, 0)) {
            settings_.radius = std::clamp(distance(*p, d.grab) / kMetre, kLeastRing, kLargestRing);
        }
        break;
    }
}

void RoadTools::release(bool clicked) {
    const bool add = ImGui::GetIO().KeyShift;
    switch (settings_.tool) {
    case RoadTool::Draw:
        if (pen_from_) {
            const auto p = ground_under(mouse_, cursor_lift_);
            const Vec2 handle = p && !clicked ? *p - *pen_from_ : Vec2{};
            pen_from_.reset();
            place_point(handle);
        } else if (cursor_ok_ && start_) {
            // Dragged out from the first point, or clicked after it.
            if (started_now_ ? apart(*pressed_, mouse_) > kDragOut : clicked || apart(*pressed_, mouse_) > kClick) {
                place_point({});
            }
        }
        break;
    case RoadTool::Edit:
        if (drag_ && drag_->moved) {
            if (drag_->kind == Drag::Kind::Node) { // dropped on another node
                const std::uint32_t id = drag_->id;
                const RoadNode* n = roads().node(id);
                std::uint32_t into = 0;
                for (const RoadNode& other : roads().nodes) {
                    if (n && other.id != id && std::abs(other.lift - n->lift) < 1 && distance(other.position, n->position) < 1) {
                        into = other.id;
                    }
                }
                if (into) {
                    change("Join nodes", [&](RoadNetwork& r) { roads::merge_nodes(r, id, into); }, drag_->gesture);
                } else { // or on a road
                    const Ground ground = view_.road_ground();
                    for (const Loose& l : roads::loose_places(roads(), ground)) {
                        if (l.node != id || distance(l.at, n->position) > kMetre) continue;
                        const Loose place = l;
                        change("Join roads", [&](RoadNetwork& r) { into = roads::connect(r, place, ground); },
                               drag_->gesture);
                        if (into) log_.add("Roads joined");
                        break;
                    }
                }
                select_node(into ? into : id);
            }
            edit_.history().seal();
            break;
        }
        if (over_node_) {
            select_node(over_node_);
        } else if (over_) {
            if (settings_.advanced && ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] == 2) {
                const std::uint32_t id = over_->id;
                const float t = parameter_near(curve_of(roads(), *roads().segment(id)), flat(over_->point));
                std::uint32_t made = 0;
                change("Add node", [&](RoadNetwork& r) {
                    made = roads::split(r, id, t, true, view_.road_ground());
                });
                if (made) select_node(made);
            } else {
                select_segment(over_->id, add);
                if (ImGui::GetIO().KeyCtrl || (!settings_.advanced && ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] == 2)) {
                    if (segments_.empty()) segments_.push_back(over_->id);
                    select_whole(segments_);
                    break;
                }
                const SegmentShape* shape = layout().shape(over_->id);
                if (settings_.advanced && !add && shape) { // the lane under the pointer
                    const auto& edges = shape->section.edges;
                    const auto after = std::upper_bound(edges.begin(), edges.end(), over_->side);
                    strip_ = std::clamp(static_cast<int>(after - edges.begin()) - 1, 0, static_cast<int>(edges.size()) - 2);
                }
            }
        } else if (!add) {
            clear_selection();
        }
        break;
    case RoadTool::Upgrade:
        if (!drag_ && over_) { // Shift: takes the road under the pointer
            settings_.style = RoadStyle::of(*roads().segment(over_->id));
        }
        edit_.history().seal();
        break;
    case RoadTool::Bulldoze: edit_.history().seal(); break;
    case RoadTool::Lane: // a click, or dragged out from the lane
        if (!clicked && lane_.points.empty()) {
            const auto here = std::exchange(mouse_, *pressed_);
            update_lane();
            lane_point();
            mouse_ = here;
            update_lane();
        }
        lane_point();
        break;
    case RoadTool::Roundabout: place_roundabout(); break;
    case RoadTool::Junction:
        if (clicked) click_junction();
        break;
    case RoadTool::Gate:
        if (clicked) click_gate();
        break;
    case RoadTool::Links:
        if (clicked) click_link();
        break;
    case RoadTool::Sign:
        if (drag_) {
            edit_.history().seal();
        } else if (clicked && over_) {
            const std::uint32_t id = over_->id;
            model::RoadSign sign = settings_.sign;
            sign.at = over_->t;
            sign.direction = static_cast<std::int8_t>((over_->side > 0) == (hand() > 0) ? 1 : -1);
            const std::size_t index = roads().segment(id)->signs.size();
            change("Add sign", [&](RoadNetwork& r) { r.segment(id)->signs.push_back(sign); });
            sign_ = {id, index};
        } else if (clicked) {
            sign_.reset();
        }
        break;
    }
}

void RoadTools::cancel_drag() {
    if (drag_ && drag_->moved && drag_->kind != Drag::Kind::Radius && drag_->kind != Drag::Kind::Paint) {
        const RoadNetwork before = drag_->before;
        change("Cancelled", [&](RoadNetwork& r) { r = before; }, drag_->gesture);
        edit_.history().seal();
    }
    drag_.reset();
    pressed_.reset();
}

Vec2 RoadTools::ring_centre(Vec2 at) const {
    if (over_node_) return roads().node(over_node_)->position;
    if (ImGui::GetIO().KeyCtrl) return at;
    // A ring that only grazes a road joins it badly.
    float best = 1.5f * ring_radius(at);
    std::optional<Vec2> junction;
    for (const RoadNode& n : roads().nodes) {
        const float d = distance(n.position, at);
        if (d < best && std::abs(n.lift - settings_.lift) < roads::kClearance &&
            segments_at(roads(), n.id).size() >= 3)
            best = d, junction = n.position;
    }
    if (junction) return *junction;
    const Ground ground = view_.road_ground();
    const SnapLevel level{ground, ground(at.x, at.y) + settings_.lift * kMetre, 0, at};
    const auto road = roads::segment_near(roads(), at, 1.5f * ring_radius(at), level);
    return road ? road->point : at;
}

float RoadTools::ring_radius(Vec2 centre) const {
    if (settings_.radius <= 0) return roads::roundabout_radius(roads(), centre, settings_.style);
    return std::max(settings_.radius * kMetre, roads::least_ring(settings_.style, hand()));
}

void RoadTools::place_roundabout() {
    if (!drag_) return;
    const Vec2 centre = drag_->grab;
    std::string problem;
    const float radius = ring_radius(centre);
    const bool done = change("Roundabout", [&](RoadNetwork& r) {
        if (auto made = roads::roundabout(r, centre, radius, settings_.style); !made) {
            problem = made.error().message;
        }
    });
    if (done) {
        ring_at_ = mouse_;
    } else if (!problem.empty()) {
        log_.add("Roundabout: " + problem);
    }
}

void RoadTools::click_junction() {
    const Vec2 pointer = from_ + mouse_;
    for (const BadgeAt& b : badges()) {
        if (apart(b.at, pointer) > kBadgeReach) continue;
        const Junction* j = layout().junction(b.node);
        const Arm arm = j->arms[b.arm];
        if (b.badge == Badge::Crossing) {
            change(arm.crossing ? "Remove crossing" : "Add crossing", [&](RoadNetwork& r) {
                approach(r, b.node, arm.segment).crossing = arm.crossing ? model::Choice::Off : model::Choice::On;
            });
        } else {
            change("Right of way", [&](RoadNetwork& r) {
                auto& rule = approach(r, b.node, arm.segment).rule;
                rule = static_cast<model::ApproachRule>((static_cast<int>(rule) + 1) %
                                                        static_cast<int>(model::ApproachRule::Count));
            });
        }
        node_ = b.node;
        return;
    }
    for (const Loose& l : layout().loose) {
        const RoadNode* n = roads().node(l.node);
        const auto p = screen(on_ground(l.at, n ? n->lift : 0));
        if (!p || apart(*p, pointer) > kBadgeReach) continue;
        const Loose place = l;
        std::uint32_t made = 0;
        change("Join roads", [&](RoadNetwork& r) { made = roads::connect(r, place, view_.road_ground()); });
        if (made) {
            log_.add("Roads joined");
            select_node(made);
        }
        return;
    }
    node_ = over_node_;
}

void RoadTools::click_gate() {
    if (!over_node_ || segments_at(roads(), over_node_).size() != 1) {
        node_ = 0;
        if (over_node_) log_.add("Traffic enters where a road ends");
        return;
    }
    const std::uint32_t id = over_node_;
    if (!roads().node(id)->gate.on || node_ == id) {
        change(roads().node(id)->gate.on ? "Close road end" : "Traffic enters here",
               [&](RoadNetwork& r) { r.node(id)->gate.on = !r.node(id)->gate.on; });
    }
    node_ = id;
}

void RoadTools::click_link() {
    const Vec2 pointer = from_ + mouse_;
    const Layout& l = layout();
    const auto found = l.junction_of.find(node_);
    if (node_ && found != l.junction_of.end()) {
        const std::uint32_t index = found->second;
        for (const LaneRun& lane : l.lanes) {
            if (!lane.segment || lane.points.empty()) continue;
            const bool in = lane.to_junction == index, out = lane.from_junction == index;
            if (in) {
                if (const auto p = screen(lane.points.back()); p && apart(*p, pointer) < kNodeReach) {
                    const std::pair at{lane.segment, lane.strip};
                    link_from_ = link_from_ == at ? std::nullopt : std::optional(at);
                    return;
                }
            }
            if (out && link_from_) {
                const auto p = screen(lane.points.front());
                if (!p || apart(*p, pointer) >= kNodeReach) continue;
                toggle_link(*link_from_, lane.segment, lane.strip);
                return;
            }
        }
    }
    select_node(over_node_);
}

// From a lane that comes in to one that leaves: joined, or no longer.
void RoadTools::toggle_link(std::pair<std::uint32_t, std::uint32_t> at, std::uint32_t to_segment, std::uint32_t to_strip) {
    const Layout& l = layout();
    const auto found = l.junction_of.find(node_);
    if (found == l.junction_of.end()) return;
    const auto [segment, strip] = at;
    const std::uint32_t from = l.lane(segment, strip);
    std::vector<model::RoadLink> links;
    bool had = false;
    bool own = false; // some way that is not a single lane's
    for (const LaneRun& way : l.lanes) { // as it is now, made by itself or by hand
        if (way.segment || way.from != from || way.from_junction != found->second || way.to == kNone) continue;
        const LaneRun& to = l.lanes[way.to];
        if (to.segment == to_segment && to.strip == to_strip) {
            had = true;
        } else {
            links.push_back({segment, strip, to.segment, to.strip});
        }
    }
    if (!had) links.push_back({segment, strip, to_segment, to_strip});
    for (const auto& x : links) own = own || !roads::holds_a_lane(roads(), x, node_);
    if (!own) links.push_back({segment, strip, 0, 0}); // it ends here
    change("Connect lanes", [&](RoadNetwork& r) {
        auto& all = r.node(node_)->links;
        std::erase_if(all, [&](const model::RoadLink& x) { return x.from == at.first && x.from_lane == at.second; });
        all.insert(all.end(), links.begin(), links.end());
    });
}

// --- Keys --------------------------------------------------------------------------------------

void RoadTools::keys() {
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (drag_) {
            cancel_drag();
        } else if (corner_) {
            corner_.reset();
        } else if (start_) {
            start_.reset(), stroke_.reset();
            laid_ = 0;
        } else if (!lane_.points.empty()) {
            finish_lane();
        } else if (link_from_) {
            link_from_.reset();
        } else if (!segments_.empty() || node_ || sign_) {
            clear_selection();
        }
        return; // never out of the road tools: the next click would take hold of a building
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
        start_.reset(), corner_.reset(), stroke_.reset();
        laid_ = 0;
        finish_lane();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) step_lift(1);
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) step_lift(-1);
    shortcuts();
}

bool RoadTools::run(Action action) {
    switch (action) {
    case Action::Undo:
        if (!lane_.points.empty()) {
            lane_.points.pop_back();
            if (lane_.points.empty()) lane_ = {};
            return true;
        }
        if (corner_) {
            corner_.reset();
            return true;
        }
        if (start_ && laid_ == 0) {
            start_.reset(), stroke_.reset();
            return true;
        }
        edit_.history().undo();
        view_.sync();
        start_.reset(), stroke_.reset(); // the point it went on from may be another one now
        laid_ = 0;
        prune();
        return true;
    case Action::Redo:
        edit_.history().redo();
        view_.sync();
        prune();
        return true;
    case Action::Delete:
        if (start_ || !lane_.points.empty()) return run(Action::Undo);
        // With nothing selected, what the pointer is at; not for Backspace, which only takes points back.
        if (!sign_ && segments_.empty() && !node_ && hovered_ && !ImGui::IsKeyDown(ImGuiKey_Backspace)) {
            if (const std::uint32_t node = settings_.tool == RoadTool::Edit ? node_under(mouse_) : 0) {
                change("Remove node", [&](RoadNetwork& r) { roads::remove_node(r, node); });
            } else if (const auto hit = segment_under(mouse_)) {
                change("Remove road", [&](RoadNetwork& r) { roads::remove_segment(r, hit->id); });
            }
            over_.reset();
            prune();
            return true;
        }
        remove_selected();
        return true;
    // Q and E: lower and higher, as Page down and Page up, which a small keyboard lacks. From the menu
    // they are the tools' own actions and end the road tools.
    case Action::ToolSelect:
        if (!ImGui::IsKeyDown(ImGuiKey_Q)) return false;
        step_lift(-1);
        return true;
    case Action::ToolRotate:
        if (!ImGui::IsKeyDown(ImGuiKey_E)) return false;
        step_lift(1);
        return true;
    // Nothing of the map's objects is selected or moved while roads are drawn.
    case Action::PreviousObject:
    case Action::NextObject:
    case Action::ModalGrab:
    case Action::ModalRotate:
    case Action::ModalScale:
    case Action::DuplicateGrab:
    case Action::Cut:
    case Action::Duplicate: return true;
    case Action::SelectAll: { // the whole road: from junction to junction
        std::vector<std::uint32_t> from = segments_;
        if (from.empty()) {
            if (const auto hit = hovered_ ? segment_under(mouse_) : std::nullopt) from = {hit->id};
        }
        if (from.empty()) return true;
        if (settings_.tool != RoadTool::Edit) set_tool(RoadTool::Edit);
        select_whole(from);
        return true;
    }
    case Action::Copy: {
        const auto hit = hovered_ && segments_.empty() ? segment_under(mouse_) : std::nullopt;
        copied_ = hit ? RoadStyle::of(*roads().segment(hit->id)) : style();
        log_.add("Road copied");
        return true;
    }
    case Action::Paste: {
        if (!copied_) return true;
        const RoadStyle style = *copied_;
        const auto hit = hovered_ && !styling_selection() ? segment_under(mouse_) : std::nullopt;
        if (hit && !start_) {
            change("Change road", [&](RoadNetwork& r) { roads::set_style(r, hit->id, style); });
        } else {
            change_style("Change road", [&](RoadStyle& s) { s = style; });
        }
        return true;
    }
    case Action::FrameSelection: {
        Aabb box{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        const auto add = [&](Vec3 p) {
            box.min = {std::min(box.min.x, p.x), std::min(box.min.y, p.y), std::min(box.min.z, p.z)};
            box.max = {std::max(box.max.x, p.x), std::max(box.max.y, p.y), std::max(box.max.z, p.z)};
        };
        for (const std::uint32_t id : segments_) {
            if (const SegmentShape* s = layout().shape(id)) {
                for (const Vec2 p : s->line.points()) add(on_ground(p));
            }
        }
        if (node_) {
            const Vec3 p = node_at(node_), reach{15 * kMetre, 15 * kMetre, 0};
            add(render::operator-(p, reach)), add(render::operator+(p, reach));
        }
        if (box.min.x <= box.max.x) view_.frame_box(box);
        return true;
    }
    default: return false;
    }
}

std::string RoadTools::hint() const {
    const auto text = [&]() -> const char* {
        switch (settings_.tool) {
        case RoadTool::Draw: return start_ ? "Backspace: undo point · Esc: finish" : "Right-click: edit road · Alt+wheel: lanes";
        case RoadTool::Edit: return node_ ? "Alt+wheel: height" : strip_ >= 0 ? "Alt+wheel: lane width" : "Alt+wheel: lanes · A: whole road";
        case RoadTool::Upgrade: return "Shift+click: copy style";
        case RoadTool::Junction: return node_ ? "Alt+wheel: control" : "Click a junction";
        case RoadTool::Roundabout: return "Drag or Alt+wheel: size";
        case RoadTool::Gate: return "Click a road end";
        case RoadTool::Links: return !node_ ? "Click a junction" : link_from_ ? "Click a target lane" : "Click an incoming lane";
        case RoadTool::Sign: return "Click a roadside · Alt+wheel: speed";
        case RoadTool::Lane: return lane_.points.empty() ? "Click a lane" : "Click a target lane · Esc: finish";
        case RoadTool::Bulldoze: return "Shift+click: whole road";
        }
        return "";
    };
    return std::string(text()) + " · F1: keys";
}

} // namespace oe::editor_app

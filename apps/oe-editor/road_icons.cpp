#include "road_icons.hpp"

#include "ui_script.hpp"
#include "widgets.hpp"

#include <algorithm>
#include <cmath>

namespace oe::editor_app {
namespace {

constexpr ImU32 kRed = IM_COL32(222, 62, 56, 255), kYellow = IM_COL32(250, 204, 60, 255),
                kGreen = IM_COL32(92, 200, 110, 255), kBlue = IM_COL32(70, 130, 220, 255),
                kPaper = IM_COL32(245, 245, 245, 255), kInk = IM_COL32(28, 28, 30, 255);

struct Pen {
    ImDrawList& d;
    ImVec2 c;
    float r;
    ImU32 col;
    float t;

    ImVec2 p(float x, float y) const { return {c.x + x * r, c.y + y * r}; }
    void line(float x0, float y0, float x1, float y1, float w = 1) const {
        d.AddLine(p(x0, y0), p(x1, y1), col, t * w);
    }
    void box(float x0, float y0, float x1, float y1) const { d.AddRect(p(x0, y0), p(x1, y1), col, 0, 0, t); }
    void fill(float x0, float y0, float x1, float y1, float round = 0) const {
        d.AddRectFilled(p(x0, y0), p(x1, y1), col, round * r);
    }
    void dot(float x, float y, float size) const { d.AddCircleFilled(p(x, y), size * r, col); }
    void ring(float x, float y, float size, float w = 1) const { d.AddCircle(p(x, y), size * r, col, 0, t * w); }
    void head(float x, float y, float dx, float dy, float s = 0.3f) const {
        d.AddTriangleFilled(p(x + dx * s * 1.2f, y + dy * s * 1.2f), p(x - dy * s, y + dx * s), p(x + dy * s, y - dx * s),
                            col);
    }
    void bezier(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, float w = 1) const {
        d.AddBezierCubic(p(x0, y0), p(x1, y1), p(x2, y2), p(x3, y3), col, t * w);
    }
    void arc(float x, float y, float size, float from, float to, float w = 1) const {
        d.PathArcTo(p(x, y), size * r, from, to, 24);
        d.PathStroke(col, 0, t * w);
    }
    void letter(const char* text, float size, ImU32 colour, float y = 0) const {
        ImFont* font = ImGui::GetFont();
        const float px = size * r;
        const ImVec2 s = font->CalcTextSizeA(px, 1e9f, 0, text);
        d.AddText(font, px, {c.x - s.x / 2, c.y - s.y / 2 + y * r}, colour, text);
    }
    Pen with(ImU32 colour) const { return {d, c, r, colour, t}; }
    // The same drawing, smaller and elsewhere.
    Pen at(float x, float y, float scale) const { return {d, p(x, y), r * scale, col, t}; }
};

void car(const Pen& p, bool side) { // from behind, or from the side
    if (side) {
        p.fill(-0.9f, -0.1f, 0.9f, 0.4f, 0.12f);
        const ImVec2 roof[] = {p.p(-0.55f, -0.08f), p.p(-0.35f, -0.5f), p.p(0.3f, -0.5f), p.p(0.55f, -0.08f)};
        p.d.AddConvexPolyFilled(roof, 4, p.col);
        p.dot(-0.5f, 0.42f, 0.2f), p.dot(0.5f, 0.42f, 0.2f);
        return;
    }
    const ImVec2 roof[] = {p.p(-0.62f, -0.05f), p.p(-0.42f, -0.62f), p.p(0.42f, -0.62f), p.p(0.62f, -0.05f)};
    p.d.AddPolyline(roof, 4, p.col, 0, p.t);
    p.fill(-0.8f, -0.05f, 0.8f, 0.45f, 0.15f);
    p.fill(-0.7f, 0.45f, -0.4f, 0.72f), p.fill(0.4f, 0.45f, 0.7f, 0.72f);
}

void person(const Pen& p) {
    p.dot(0, -0.68f, 0.2f);
    p.line(0, -0.4f, 0, 0.2f, 1.6f);
    p.line(0, -0.25f, -0.38f, 0.08f), p.line(0, -0.25f, 0.38f, 0.02f);
    p.line(0, 0.18f, -0.34f, 0.82f), p.line(0, 0.18f, 0.34f, 0.82f);
}

void octagon(const Pen& p, float size, ImU32 fill) {
    ImVec2 q[8];
    for (int i = 0; i < 8; ++i) {
        const float a = 0.3927f + 0.7854f * static_cast<float>(i);
        q[i] = p.p(std::cos(a) * size, std::sin(a) * size);
    }
    p.d.AddConvexPolyFilled(q, 8, fill);
}

void lamp(const Pen& p) {
    p.d.AddRectFilled(p.p(-0.38f, -0.95f), p.p(0.38f, 0.95f), kInk, p.r * 0.2f);
    p.d.AddRect(p.p(-0.38f, -0.95f), p.p(0.38f, 0.95f), p.col, p.r * 0.2f, 0, p.t * 0.8f);
    p.with(kRed).dot(0, -0.58f, 0.23f), p.with(kYellow).dot(0, 0, 0.23f), p.with(kGreen).dot(0, 0.58f, 0.23f);
}

void round_sign(const Pen& p, ImU32 rim) {
    p.d.AddCircleFilled(p.c, p.r * 0.95f, rim);
    p.d.AddCircleFilled(p.c, p.r * 0.72f, kPaper);
}

void two_cars(const Pen& p, ImU32 left) {
    car(p.with(left).at(-0.33f, 0, 0.32f), false);
    car(p.with(kInk).at(0.33f, 0, 0.32f), false);
}

void ended(const Pen& p) { // the grey stroke through a sign that ends a rule
    p.d.AddCircleFilled(p.c, p.r * 0.95f, IM_COL32(120, 120, 120, 255));
    p.d.AddCircleFilled(p.c, p.r * 0.85f, kPaper);
}

void turn(const Pen& p, int side) {
    if (side == 0) {
        p.line(0, 0.85f, 0, -0.4f, 1.5f), p.head(0, -0.5f, 0, -1, 0.36f);
        return;
    }
    const float s = static_cast<float>(side);
    p.bezier(-0.35f * s, 0.85f, -0.35f * s, 0.1f, -0.3f * s, -0.25f, 0.35f * s, -0.25f, 1.5f);
    p.head(0.42f * s, -0.25f, s, 0, 0.36f);
}

void junction_arms(const Pen& p) {
    for (int i = 0; i < 4; ++i) {
        const float x = i == 0 || i == 3 ? -1.0f : 1.0f, y = i < 2 ? -1.0f : 1.0f;
        p.line(x * 0.36f, y * 0.9f, x * 0.36f, y * 0.36f), p.line(x * 0.36f, y * 0.36f, x * 0.9f, y * 0.36f);
    }
}

} // namespace

void draw_road_icon(ImDrawList& d, RoadIcon icon, ImVec2 c, float r, ImU32 col) {
    const Pen p{d, c, r, col, std::max(1.0f, r * 0.16f)};
    using I = RoadIcon;
    switch (icon) {
    case I::Draw: // a road that grows a plus
        p.line(-0.9f, 0.9f, -0.35f, -0.8f), p.line(0.35f, 0.9f, 0.2f, 0.35f);
        p.line(-0.32f, 0.85f, -0.22f, 0.45f), p.line(-0.14f, 0.1f, -0.06f, -0.25f);
        p.line(0.5f, -0.85f, 0.5f, 0.05f, 1.4f), p.line(0.05f, -0.4f, 0.95f, -0.4f, 1.4f);
        break;
    case I::Edit:
        p.bezier(-0.7f, 0.6f, -0.5f, -0.6f, 0.3f, 0.6f, 0.65f, -0.55f);
        p.dot(-0.7f, 0.6f, 0.24f), p.ring(0.68f, -0.6f, 0.24f);
        break;
    case I::Upgrade:
        p.line(-0.85f, 0.9f, -0.4f, -0.85f), p.line(0.2f, 0.9f, 0, 0.1f), p.line(-0.28f, 0.85f, -0.2f, 0.4f);
        p.line(0.5f, 0.75f, 0.5f, -0.35f, 1.5f), p.head(0.5f, -0.45f, 0, -1, 0.36f);
        break;
    case I::Bulldoze:
        p.fill(-0.3f, -0.15f, 0.7f, 0.3f), p.box(-0.05f, -0.75f, 0.5f, -0.15f);
        p.d.AddRect(p.p(-0.4f, 0.4f), p.p(0.85f, 0.82f), col, r * 0.2f, 0, p.t);
        p.line(-0.8f, -0.15f, -0.65f, 0.35f, 1.6f), p.line(-0.65f, 0.35f, -0.95f, 0.8f, 1.6f);
        p.line(-0.65f, 0.3f, -0.3f, 0.15f);
        break;
    case I::Junction: junction_arms(p); break;
    case I::Roundabout:
        p.ring(0, 0, 0.62f, 1.6f), p.ring(0, 0, 0.2f);
        p.head(0.02f, -0.62f, -1, 0, 0.26f), p.head(-0.02f, 0.62f, 1, 0, 0.26f);
        break;
    case I::Gate: // cars come over the map's edge
        p.line(-0.85f, -0.85f, -0.85f, 0.85f, 1.4f);
        p.line(-0.6f, -0.35f, 0.4f, -0.35f), p.head(0.5f, -0.35f, 1, 0);
        p.line(-0.2f, 0.4f, 0.85f, 0.4f), p.head(-0.3f, 0.4f, -1, 0);
        break;
    case I::Links:
        p.dot(-0.75f, -0.45f, 0.18f), p.dot(-0.75f, 0.45f, 0.18f), p.dot(0.75f, -0.45f, 0.18f), p.dot(0.75f, 0.45f, 0.18f);
        p.bezier(-0.7f, -0.45f, 0.1f, -0.45f, -0.1f, 0.45f, 0.7f, 0.45f);
        p.bezier(-0.7f, 0.45f, 0.1f, 0.45f, -0.1f, -0.45f, 0.7f, -0.45f);
        break;
    case I::Lane: // one lane out of a road
        p.line(-0.8f, -0.95f, -0.8f, 0.95f), p.line(-0.25f, -0.95f, -0.25f, -0.1f), p.line(-0.25f, 0.65f, -0.25f, 0.95f);
        p.bezier(-0.52f, 0.85f, -0.5f, 0.1f, 0.55f, 0.3f, 0.6f, -0.5f), p.head(0.6f, -0.85f, 0, -1);
        break;
    case I::Sign:
        p.d.AddCircle(p.p(0, -0.35f), r * 0.55f, col, 0, p.t * 1.3f);
        p.line(0, 0.2f, 0, 0.95f, 1.3f), p.line(-0.2f, -0.35f, 0.2f, -0.35f, 1.4f);
        break;
    case I::Play: {
        const ImVec2 q[] = {p.p(-0.5f, -0.75f), p.p(0.8f, 0), p.p(-0.5f, 0.75f)};
        d.AddConvexPolyFilled(q, 3, col);
        break;
    }
    case I::Stop: p.fill(-0.6f, -0.6f, 0.6f, 0.6f, 0.1f); break;
    case I::Straight: p.line(-0.7f, 0.7f, 0.7f, -0.7f, 1.3f), p.dot(-0.7f, 0.7f, 0.2f), p.dot(0.7f, -0.7f, 0.2f); break;
    case I::Curve:
        p.bezier(-0.75f, 0.7f, -0.65f, -0.3f, -0.3f, -0.65f, 0.7f, -0.75f, 1.3f);
        p.dot(-0.75f, 0.7f, 0.2f), p.dot(0.72f, -0.75f, 0.2f), p.ring(-0.65f, -0.65f, 0.16f);
        break;
    case I::Smooth:
        p.bezier(-0.9f, 0.2f, -0.3f, -1.1f, 0.0f, 1.3f, 0.75f, -0.1f, 1.3f), p.head(0.78f, -0.2f, 0.4f, -0.92f);
        break;
    case I::Pen: {
        const ImVec2 q[] = {p.p(0, -0.9f), p.p(0.45f, 0.1f), p.p(0.22f, 0.5f), p.p(-0.22f, 0.5f), p.p(-0.45f, 0.1f)};
        d.AddPolyline(q, 5, col, ImDrawFlags_Closed, p.t);
        p.line(0, -0.85f, 0, -0.1f), p.dot(0, -0.02f, 0.13f), p.fill(-0.28f, 0.62f, 0.28f, 0.88f);
        break;
    }
    case I::SnapRoads:
        p.line(-0.9f, -0.2f, 0.9f, -0.2f), p.line(-0.9f, 0.2f, 0.9f, 0.2f), p.dot(0, 0, 0.34f);
        break;
    case I::SnapAngle:
        p.line(-0.8f, 0.7f, 0.85f, 0.7f), p.line(-0.8f, 0.7f, 0.4f, -0.75f), p.arc(-0.8f, 0.7f, 0.9f, -0.88f, 0);
        break;
    case I::SnapLength:
        p.line(-0.85f, -0.4f, -0.85f, 0.4f), p.line(0.85f, -0.4f, 0.85f, 0.4f), p.line(-0.6f, 0, 0.6f, 0);
        p.head(-0.55f, 0, -1, 0, 0.24f), p.head(0.55f, 0, 1, 0, 0.24f);
        break;
    case I::SnapGuides:
        for (int i = -1; i <= 1; ++i) {
            p.line(-0.75f + static_cast<float>(i) * 0.12f + 0.62f * static_cast<float>(i), 0.8f,
                   -0.6f + 0.74f * static_cast<float>(i) + 0.5f, 0.1f);
        }
        p.line(-0.9f, -0.45f, -0.5f, -0.45f), p.line(-0.2f, -0.45f, 0.2f, -0.45f), p.line(0.5f, -0.45f, 0.9f, -0.45f);
        break;
    case I::SnapGrid:
        for (const float v : {-0.4f, 0.4f}) {
            p.line(v, -0.85f, v, 0.85f), p.line(-0.85f, v, 0.85f, v);
        }
        break;
    case I::Up: p.line(0, 0.75f, 0, -0.3f, 1.4f), p.head(0, -0.4f, 0, -1, 0.4f); break;
    case I::Down: p.line(0, -0.75f, 0, 0.3f, 1.4f), p.head(0, 0.4f, 0, 1, 0.4f); break;
    case I::Level: // hills cut flat
        p.bezier(-0.95f, 0.3f, -0.7f, -0.7f, -0.5f, 0.0f, -0.45f, 0.25f), p.line(-0.45f, 0.25f, 0.45f, 0.25f, 2);
        p.bezier(0.45f, 0.25f, 0.5f, -0.4f, 0.75f, -0.9f, 0.95f, -0.3f), p.head(0, -0.1f, 0, 1, 0.26f);
        p.line(0, -0.75f, 0, -0.2f);
        break;
    case I::Car: car(p, false); break;
    case I::Bus:
        d.AddRect(p.p(-0.65f, -0.8f), p.p(0.65f, 0.6f), col, r * 0.2f, 0, p.t);
        p.line(-0.65f, 0, 0.65f, 0), p.fill(-0.5f, 0.6f, -0.25f, 0.88f), p.fill(0.25f, 0.6f, 0.5f, 0.88f);
        p.dot(-0.36f, 0.3f, 0.12f), p.dot(0.36f, 0.3f, 0.12f);
        break;
    case I::Emergency: // a beacon
        p.d.PathArcTo(p.p(0, 0.35f), r * 0.45f, 3.1416f, 6.2832f, 16);
        p.d.PathFillConvex(kBlue);
        p.fill(-0.65f, 0.4f, 0.65f, 0.7f);
        p.line(0, -0.5f, 0, -0.85f), p.line(-0.55f, -0.25f, -0.82f, -0.5f), p.line(0.55f, -0.25f, 0.82f, -0.5f);
        break;
    case I::Bike:
        p.ring(-0.52f, 0.3f, 0.36f), p.ring(0.52f, 0.3f, 0.36f);
        p.line(-0.52f, 0.3f, -0.18f, -0.3f), p.line(-0.18f, -0.3f, 0.38f, -0.3f), p.line(0.52f, 0.3f, 0.3f, -0.55f);
        p.line(-0.52f, 0.3f, 0.02f, 0.3f), p.line(0.02f, 0.3f, 0.38f, -0.3f), p.line(-0.32f, -0.45f, -0.05f, -0.45f);
        break;
    case I::Parking:
        d.AddRectFilled(p.p(-0.8f, -0.8f), p.p(0.8f, 0.8f), kBlue, r * 0.2f);
        p.letter("P", 1.5f, kPaper);
        break;
    case I::AngledParking:
        for (int i = -1; i <= 1; ++i) {
            const float x = static_cast<float>(i) * 0.6f;
            p.line(x - 0.25f, 0.7f, x + 0.25f, -0.7f, 1.3f);
        }
        break;
    case I::Shoulder:
        p.line(-0.3f, -0.85f, -0.3f, 0.85f, 1.6f);
        for (int i = 0; i < 3; ++i) {
            const float y = -0.5f + 0.5f * static_cast<float>(i);
            p.line(0.05f, y + 0.2f, 0.7f, y - 0.2f);
        }
        break;
    case I::Median:
        p.fill(-0.16f, -0.85f, 0.16f, 0.85f, 0.1f), p.line(-0.8f, -0.85f, -0.8f, 0.85f), p.line(0.8f, -0.85f, 0.8f, 0.85f);
        break;
    case I::Verge: // a tree
        p.with(kGreen).dot(0, -0.3f, 0.52f), p.line(0, 0.1f, 0, 0.75f, 1.6f), p.line(-0.7f, 0.8f, 0.7f, 0.8f);
        break;
    case I::Sidewalk: person(p); break;
    case I::OneWay:
        d.AddRectFilled(p.p(-0.95f, -0.45f), p.p(0.95f, 0.45f), kBlue, r * 0.1f);
        p.with(kPaper).line(-0.65f, 0, 0.35f, 0, 1.4f), p.with(kPaper).head(0.4f, 0, 1, 0, 0.27f);
        break;
    case I::LeftHand:
        p.line(-0.4f, 0.85f, -0.4f, -0.5f, 1.5f), p.head(-0.4f, -0.55f, 0, -1, 0.32f);
        p.line(0.4f, -0.85f, 0.4f, 0.5f, 0.8f), p.head(0.4f, 0.55f, 0, 1, 0.24f), p.line(0, -0.8f, 0, 0.8f, 0.5f);
        break;
    case I::Reverse:
        p.line(-0.7f, -0.35f, 0.45f, -0.35f), p.head(0.55f, -0.35f, 1, 0), p.line(0.7f, 0.35f, -0.45f, 0.35f),
            p.head(-0.55f, 0.35f, -1, 0);
        break;
    case I::Mirror: {
        const ImVec2 a[] = {p.p(-0.2f, -0.6f), p.p(-0.2f, 0.6f), p.p(-0.85f, 0.6f)},
                     b[] = {p.p(0.2f, -0.6f), p.p(0.85f, 0.6f), p.p(0.2f, 0.6f)};
        d.AddConvexPolyFilled(a, 3, col), d.AddPolyline(b, 3, col, ImDrawFlags_Closed, p.t);
        p.line(0, -0.9f, 0, 0.9f, 0.6f);
        break;
    }
    case I::Minus: p.line(-0.6f, 0, 0.6f, 0, 1.5f); break;
    case I::Plus: p.line(-0.6f, 0, 0.6f, 0, 1.5f), p.line(0, -0.6f, 0, 0.6f, 1.5f); break;
    case I::Delete:
        p.box(-0.5f, -0.4f, 0.5f, 0.85f), p.line(-0.75f, -0.55f, 0.75f, -0.55f), p.line(-0.25f, -0.8f, 0.25f, -0.8f);
        p.line(-0.17f, -0.1f, -0.17f, 0.55f), p.line(0.17f, -0.1f, 0.17f, 0.55f);
        break;
    case I::Advanced: // sliders
        for (int i = 0; i < 3; ++i) {
            const float y = -0.6f + 0.6f * static_cast<float>(i), x = i == 1 ? 0.35f : -0.3f;
            p.line(-0.85f, y, 0.85f, y), p.dot(x, y, 0.2f);
        }
        break;
    case I::Reset: p.arc(0, 0, 0.65f, -0.9f, 4.0f), p.head(0.35f, -0.62f, -0.8f, -0.6f); break;
    case I::Copy: p.box(-0.75f, -0.4f, 0.25f, 0.8f), p.box(-0.25f, -0.8f, 0.75f, 0.4f); break;
    case I::Pick: p.line(-0.75f, 0.75f, 0.1f, -0.1f, 1.4f), p.line(-0.15f, -0.4f, 0.4f, 0.15f, 1.4f), p.dot(0.45f, -0.45f, 0.36f); break;
    case I::AddPoint: p.line(-0.9f, 0.35f, 0.9f, 0.35f), p.dot(0, 0.35f, 0.24f), p.line(0, -0.85f, 0, -0.15f), p.line(-0.35f, -0.5f, 0.35f, -0.5f); break;
    case I::Convert:
        p.line(-0.9f, 0.6f, -0.55f, -0.6f, 0.7f), p.line(-0.15f, 0, 0.2f, 0), p.head(0.25f, 0, 1, 0, 0.24f);
        p.line(0.55f, 0.7f, 0.65f, -0.7f, 1.6f), p.line(0.95f, 0.7f, 0.9f, -0.7f, 1.6f);
        break;
    case I::Keys:
        p.box(-0.95f, -0.6f, 0.95f, 0.6f), p.line(-0.45f, 0.28f, 0.45f, 0.28f);
        for (const float x : {-0.6f, -0.2f, 0.2f, 0.6f}) p.dot(x, -0.2f, 0.11f);
        break;
    case I::Auto: p.letter("A", 1.7f, col); break;
    case I::NoControl: p.ring(0, 0, 0.7f), p.line(-0.5f, 0.5f, 0.5f, -0.5f); break;
    case I::RightHand: {
        const ImVec2 q[] = {p.p(0, -0.9f), p.p(0.95f, 0.75f), p.p(-0.95f, 0.75f)};
        d.AddTriangleFilled(q[0], q[1], q[2], kRed);
        d.AddTriangleFilled(p.p(0, -0.45f), p.p(0.6f, 0.55f), p.p(-0.6f, 0.55f), kPaper);
        p.with(kInk).line(-0.2f, -0.05f, 0.2f, 0.45f), p.with(kInk).line(0.2f, -0.05f, -0.2f, 0.45f);
        break;
    }
    case I::Priority:
    case I::Main: {
        const auto diamond = [&](float s, ImU32 colour) {
            const ImVec2 q[] = {p.p(0, -s), p.p(s, 0), p.p(0, s), p.p(-s, 0)};
            d.AddConvexPolyFilled(q, 4, colour);
        };
        diamond(1, kPaper), diamond(0.72f, kYellow);
        break;
    }
    case I::Yield:
        d.AddTriangleFilled(p.p(0, 0.95f), p.p(-0.95f, -0.7f), p.p(0.95f, -0.7f), kRed);
        d.AddTriangleFilled(p.p(0, 0.45f), p.p(-0.55f, -0.46f), p.p(0.55f, -0.46f), kPaper);
        break;
    case I::StopSign:
    case I::AllWay:
        octagon(p, 1, kPaper), octagon(p, 0.88f, kRed);
        if (icon == I::AllWay) p.letter("4", 1.1f, kPaper);
        else p.with(kPaper).line(-0.45f, 0, 0.45f, 0, 2);
        break;
    case I::Signals: lamp(p); break;
    case I::Crossing:
        for (int i = 0; i < 4; ++i) {
            const float x = -0.85f + 0.5f * static_cast<float>(i);
            p.fill(x, 0.35f, x + 0.27f, 0.95f);
        }
        person(p.at(0, -0.32f, 0.62f));
        break;
    case I::WalkLight:
        d.AddRectFilled(p.p(-0.55f, -0.95f), p.p(0.55f, 0.95f), kInk, r * 0.2f);
        d.AddRect(p.p(-0.55f, -0.95f), p.p(0.55f, 0.95f), col, r * 0.2f, 0, p.t * 0.8f);
        person(p.with(kGreen).at(0, 0, 0.72f));
        break;
    case I::Speed: round_sign(p, kRed), p.letter("50", 0.95f, kInk); break;
    case I::SpeedEnd: ended(p), p.letter("50", 0.95f, IM_COL32(120, 120, 120, 255)), p.with(kInk).line(-0.6f, 0.6f, 0.6f, -0.6f); break;
    case I::NoOvertaking: round_sign(p, kRed), two_cars(p, kRed); break;
    case I::OvertakingEnd: ended(p), two_cars(p, IM_COL32(120, 120, 120, 255)), p.with(kInk).line(-0.6f, 0.6f, 0.6f, -0.6f); break;
    case I::NoEntry: d.AddCircleFilled(c, r * 0.95f, kRed), p.with(kPaper).fill(-0.62f, -0.18f, 0.62f, 0.18f); break;
    case I::Left: turn(p, -1); break;
    case I::Ahead: turn(p, 0); break;
    case I::Right: turn(p, 1); break;
    }
}

bool road_button(const char* mark, RoadIcon icon, bool on, const char* tooltip, float size, bool enabled) {
    const float side = size > 0 ? size : ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(mark, ImVec2(side, side));
    ImDrawList& d = *ImGui::GetWindowDrawList();
    const ImGuiCol fill = ImGui::IsItemActive() || on ? ImGuiCol_ButtonActive
                          : ImGui::IsItemHovered()    ? ImGuiCol_ButtonHovered
                                                      : ImGuiCol_Button;
    d.AddRectFilled(at, {at.x + side, at.y + side}, ImGui::GetColorU32(fill), ImGui::GetStyle().FrameRounding);
    draw_road_icon(d, icon, {at.x + side / 2, at.y + side / 2}, side * 0.34f,
                   ImGui::GetColorU32(ImGuiCol_Text, enabled ? 1.0f : 0.35f));
    ImGui::EndDisabled();
    ui_mark(mark);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", tooltip);
    }
    return pressed && enabled;
}

RoadIcon icon_of(model::LaneKind kind) {
    return static_cast<RoadIcon>(static_cast<int>(RoadIcon::Car) + static_cast<int>(kind));
}
RoadIcon icon_of(model::JunctionControl control) {
    return static_cast<RoadIcon>(static_cast<int>(RoadIcon::Auto) + static_cast<int>(control));
}
RoadIcon icon_of(model::ApproachRule rule) {
    return rule == model::ApproachRule::Auto ? RoadIcon::Auto
                                             : static_cast<RoadIcon>(static_cast<int>(RoadIcon::Main) + static_cast<int>(rule) - 1);
}
RoadIcon icon_of(model::RoadSignKind kind) {
    return static_cast<RoadIcon>(static_cast<int>(RoadIcon::Speed) + static_cast<int>(kind));
}

ImU32 colour_of(model::LaneKind kind) {
    using K = model::LaneKind;
    switch (kind) {
    case K::Bus: return IM_COL32(150, 62, 52, 255);
    case K::Emergency: return IM_COL32(52, 82, 150, 255);
    case K::Bike: return IM_COL32(56, 122, 78, 255);
    case K::Parking:
    case K::AngledParking: return IM_COL32(84, 88, 104, 255);
    case K::Shoulder: return IM_COL32(94, 94, 94, 255);
    case K::Median: return IM_COL32(88, 128, 66, 255);
    case K::Verge: return IM_COL32(84, 130, 66, 255);
    case K::Sidewalk: return IM_COL32(168, 164, 156, 255);
    default: return IM_COL32(70, 72, 76, 255);
    }
}

void draw_cross_section(ImDrawList& d, ImVec2 from, ImVec2 to, std::span<const model::RoadLane> lanes, bool detailed,
                        std::vector<float>* edges) {
    const float width = to.x - from.x, height = to.y - from.y;
    const float total = std::max(roads::total_width(lanes), 0.1f);
    // Narrow roads are not stretched over the whole box.
    const float scale = std::min(width / total, width / (detailed ? 10.0f : 12.0f));
    const float left = from.x + (width - total * scale) / 2;
    const float road = to.y - height * (detailed ? 0.3f : 0.24f);
    const float kerb = std::max(2.0f, height * 0.06f);
    if (edges) edges->assign(1, left);
    float x = left;
    for (const model::RoadLane& l : lanes) {
        const float next = x + l.width * scale, mid = (x + next) / 2;
        const bool high = !roads::is_carriageway(l.kind) || l.kind == model::LaneKind::Median;
        d.AddRectFilled({x, high ? road - kerb : road}, {std::max(next - 0.5f, x + 0.5f), to.y}, colour_of(l.kind));
        const float room = std::min((next - x) * 0.45f, (road - from.y) * 0.46f);
        if (room > 2.5f) {
            const ImU32 ink = IM_COL32(235, 235, 235, 235);
            const float base = (high ? road - kerb : road) - room;
            using K = model::LaneKind;
            if (l.kind == K::Median || l.kind == K::Shoulder) {
                // nothing stands there
            } else {
                draw_road_icon(d, icon_of(l.kind == K::AngledParking ? K::Parking : l.kind), {mid, base}, room * 0.95f, ink);
            }
        }
        if (l.direction != 0 && (detailed || next - x > 7)) {
            // The way it runs: up is away from the viewer.
            const float y = (road + to.y) / 2, s = std::min({(next - x) * 0.3f, (to.y - road) * 0.32f, 9.0f});
            const float way = l.direction > 0 ? -1.0f : 1.0f;
            d.AddTriangleFilled({mid, y + way * s}, {mid - s * 0.9f, y - way * s * 0.7f}, {mid + s * 0.9f, y - way * s * 0.7f},
                                l.direction > 0 ? IM_COL32(240, 240, 240, 255) : IM_COL32(250, 204, 60, 255));
        }
        x = next;
        if (edges) edges->push_back(x);
    }
}

} // namespace oe::editor_app

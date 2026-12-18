#pragma once
// Lines in the world drawn with ImGui over the picture, for the debug panels.
#include "scene.hpp"

#include "oe/render/math.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace oe::viewer {

using namespace oe::render; // vector operators

inline constexpr float kLift = 20; // above the ground

// World to screen, and lines clipped at the near side.
struct Painter {
    Mat4 m;
    ImVec2 size;
    float near_w = 1;
    ImDrawList* list = nullptr;

    // Draws behind the debug windows, through everything in the scene.
    static Painter over(const Scene& scene, ImVec2 size) {
        Painter p;
        p.m = scene.camera.projection(size.x / size.y) * scene.camera.view();
        p.size = size;
        p.near_w = std::max(scene.camera.near_plane(), 0.01f);
        p.list = ImGui::GetBackgroundDrawList();
        return p;
    }

    struct Clip {
        float x, y, w;
    };
    Clip clip(Vec3 p) const {
        const auto row = [&](int r) {
            return m.m[r][0] * p.x + m.m[r][1] * p.y + m.m[r][2] * p.z + m.m[r][3];
        };
        return {row(0), row(1), row(3)};
    }
    ImVec2 screen(Clip c) const {
        return {(c.x / c.w * 0.5f + 0.5f) * size.x, (0.5f - c.y / c.w * 0.5f) * size.y};
    }
    void line(Vec3 a, Vec3 b, ImU32 color, float width) const {
        Clip p = clip(a), q = clip(b);
        if (p.w < near_w && q.w < near_w) {
            return;
        }
        if (p.w < near_w || q.w < near_w) {
            const float t = (near_w - p.w) / (q.w - p.w);
            const Clip cut{p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, near_w};
            (p.w < near_w ? p : q) = cut;
        }
        list->AddLine(screen(p), screen(q), color, width);
    }
    void dot(Vec3 p, ImU32 color, float radius) const {
        const Clip c = clip(p);
        if (c.w >= near_w) {
            const ImVec2 at = screen(c);
            list->AddRectFilled({at.x - radius, at.y - radius}, {at.x + radius, at.y + radius}, color);
        }
    }
    void text(Vec3 p, ImU32 color, const char* what) const {
        const Clip c = clip(p);
        if (c.w >= near_w) {
            list->AddText(screen(c), color, what);
        }
    }
    void path(const std::vector<Vec3>& points, ImU32 color, float width) const {
        const Vec3 up{0, 0, kLift};
        for (std::size_t i = 1; i < points.size(); ++i) {
            line(points[i - 1] + up, points[i] + up, color, width);
        }
        for (const Vec3& p : points) {
            dot(p + up, color, width);
        }
    }
    // A rectangle on the ground, `length` along `heading`, with a mark at its front.
    void box(Vec3 centre, float heading, float length, float width, ImU32 color, float line_width) const {
        const Vec3 along{std::cos(heading) * length * 0.5f, std::sin(heading) * length * 0.5f, 0};
        const Vec3 across{std::sin(heading) * width * 0.5f, -std::cos(heading) * width * 0.5f, 0};
        const Vec3 c = centre + Vec3{0, 0, kLift};
        const Vec3 corner[4] = {c + along + across, c + along - across, c - along - across, c - along + across};
        for (int i = 0; i < 4; ++i) {
            line(corner[i], corner[(i + 1) % 4], color, line_width);
        }
        line(corner[0], c + along * 1.35f, color, line_width);
        line(corner[1], c + along * 1.35f, color, line_width);
    }
    void circle(Vec3 centre, float radius, ImU32 color, float width) const {
        constexpr int kSegments = 24;
        const Vec3 c = centre + Vec3{0, 0, kLift};
        Vec3 last = c + Vec3{radius, 0, 0};
        for (int i = 1; i <= kSegments; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kSegments;
            const Vec3 next = c + Vec3{std::cos(a), std::sin(a), 0} * radius;
            line(last, next, color, width);
            last = next;
        }
    }
};

} // namespace oe::viewer

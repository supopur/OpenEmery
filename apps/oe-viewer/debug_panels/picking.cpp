// Sim/Picking: the shapes the pointer's ray is tested against (docs/debug-hud.md "Picking").
#include "debug_hud.hpp"
#include "game_link.hpp"
#include "painter.hpp"
#include "panels.hpp"
#include "pick_shapes.hpp"
#include "sim_view.hpp"
#include "scene.hpp"

#include "oe/render/graphics_settings.hpp"

#include "imgui.h"

#include <memory>

namespace oe::viewer {
namespace {

struct State {
    bool units = true, scenery = true, flames = true;
    float range = 3000; // boxes this far from the view's middle
};

void box(const Painter& paint, const Aabb& b, ImU32 color, float width) {
    const auto corner = [&](int i) {
        return Vec3{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z};
    };
    for (int i = 0; i < 8; ++i) {
        for (const int bit : {1, 2, 4}) {
            if ((i & bit) == 0) {
                paint.line(corner(i), corner(i | bit), color, width);
            }
        }
    }
}

void shapes(const Painter& paint, std::span<const model::CollisionShape> list, Vec3 position,
            const Mat3& rotation, ImU32 color, float width) {
    for (const model::CollisionShape& s : list) {
        const auto corner = [&](int i) {
            const Vec3 local{(i & 1) ? s.half.x : -s.half.x, (i & 2) ? s.half.y : -s.half.y,
                             (i & 4) ? s.half.z : -s.half.z};
            return position + turned(rotation, s.centre + turned(s.rotation, local));
        };
        for (int i = 0; i < 8; ++i) {
            for (const int bit : {1, 2, 4}) {
                if ((i & bit) == 0) {
                    paint.line(corner(i), corner(i | bit), color, width);
                }
            }
        }
    }
}

// Three circles; `centre` is the sphere's own centre.
void sphere(const Painter& paint, Vec3 centre, float radius, ImU32 color, float width) {
    constexpr int kSegments = 24;
    for (int plane = 0; plane < 3; ++plane) {
        Vec3 last{};
        for (int i = 0; i <= kSegments; ++i) {
            const float a = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kSegments;
            const float c = std::cos(a) * radius, s = std::sin(a) * radius;
            const Vec3 at = centre + (plane == 0 ? Vec3{c, s, 0} : plane == 1 ? Vec3{c, 0, s} : Vec3{0, c, s});
            if (i > 0) {
                paint.line(last, at, color, width);
            }
            last = at;
        }
    }
}

void draw_panel(State& s, DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game || !ctx.stream) {
        ImGui::TextDisabled("Simulation not running (start with --sim).");
        return;
    }
    if (ctx.graphics) {
        ImGui::Checkbox("Vehicle mesh picking", &ctx.graphics->vehicle_mesh_picking);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Off uses bounding boxes. Save in View/Graphics to keep this choice.");
    }
    ImGui::Checkbox("Unit bounds (green)", &s.units);
    ImGui::Checkbox("Scenery (grey; cyan: collision shapes)", &s.scenery);
    ImGui::Checkbox("Flames (spheres, orange)", &s.flames);
    ImGui::SliderFloat("Range", &s.range, 500, 20000, "%.0f");

    const GameLink::View view = game->view();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (!view.latest || size.x <= 0 || size.y <= 0) {
        return;
    }
    SimView::Hovered hit;
    if (!ImGui::GetIO().WantCaptureMouse && ImGui::IsMousePosValid()) {
        const ImVec2 mouse = ImGui::GetMousePos();
        hit = ctx.sim.hovered(ctx.scene, *ctx.stream, mouse.x, mouse.y, static_cast<std::uint32_t>(size.x),
                              static_cast<std::uint32_t>(size.y));
    }
    if (hit.hits.selection) ImGui::Text("Selection  #%u", hit.hits.selection.value);
    else ImGui::TextUnformatted("Selection  -");
    if (hit.hits.order) ImGui::Text("Order      #%u", hit.hits.order.value);
    else ImGui::TextUnformatted("Order      -");

    const Painter paint = Painter::over(ctx.scene, size);
    const Vec3 middle = ctx.scene.camera.pivot;
    const auto near = [&](Vec3 p) {
        const float dx = p.x - middle.x, dy = p.y - middle.y;
        return dx * dx + dy * dy <= s.range * s.range;
    };
    const ImU32 marked = IM_COL32(255, 255, 40, 255);
    if (s.scenery) {
        for (const auto& [id, b] : ctx.stream->pick_boxes()) {
            const bool is_hit = hit.scenery && hit.id.value == id;
            if (is_hit || near((b.min + b.max) * 0.5f)) {
                box(paint, b, is_hit ? marked : IM_COL32(190, 190, 190, 110), is_hit ? 3.0f : 1.0f);
            }
        }
    }
    if (s.scenery) {
        for (std::size_t i = 0; i < ctx.stream->static_count(); ++i) {
            const auto object = ctx.stream->static_object(i);
            const Vec3 position{object.world.m[0][3], object.world.m[1][3], object.world.m[2][3]};
            if (!object.prototype || !near(position)) {
                continue;
            }
            Mat3 rotation;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    rotation.m[r][c] = object.world.m[r][c];
                }
            }
            shapes(paint, object.prototype->collision, position, rotation, IM_COL32(60, 220, 255, 150), 1);
        }
    }
    if (s.units) {
        for (const sim::ObjectState& o : view.latest->objects) {
            if ((o.flags & (sim::kHidden | sim::kInVehicle)) || (o.pose.bits & sim::kPoseStretcher) ||
                !near(o.position)) {
                continue;
            }
            const bool is_hit = !hit.scenery && hit.id == o.id;
            if (const auto* pick = ctx.sim.pick_box(o.id)) {
                shapes(paint, std::span{&pick->shape, 1}, pick->position, pick->rotation,
                       is_hit ? marked : IM_COL32(60, 255, 90, 170), is_hit ? 3.0f : 1.0f);
            }
        }
    }
    if (s.flames) {
        for (const sim::FireEmitter& e : view.latest->fire_emitters) {
            const float radius = std::max(e.size, 60.0f);
            if (e.object && !e.inside && near(e.position)) {
                sphere(paint, e.position + Vec3{0, 0, radius}, radius, IM_COL32(255, 150, 30, 200), 1);
            }
        }
    }
}

} // namespace

void add_picking_panels(DebugHud& hud) {
    auto state = std::make_shared<State>();
    hud.add_panel("Sim/Picking", [state](DebugContext& ctx) { draw_panel(*state, ctx); });
}

} // namespace oe::viewer

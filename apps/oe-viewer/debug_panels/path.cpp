// Sim/Pathfinding: what the pathfinder decided for one unit, drawn over the world
// (docs/debug-hud.md "Pathfinding"). The server records it (net::RequestPathDebug); the lines
// are drawn with ImGui over the picture, so they show through buildings.
#include "debug_hud.hpp"
#include "game_link.hpp"
#include "painter.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/render/math.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <memory>
#include <numbers>
#include <string>

namespace oe::viewer {
namespace {

using namespace oe::render; // vector operators

constexpr double kRequestEvery = 0.1;   // seconds
constexpr std::size_t kKeptPlans = 16;
constexpr std::size_t kKeptEvents = 40;

struct State {
    sim::ObjectId unit;
    bool locked = false;
    bool explored = true, raw = true, route = true, box = true, blocked = true, others = true;
    std::deque<sim::PathPlan> plans; // oldest first
    std::uint32_t selected = 0;      // the serial of the plan drawn; 0: the newest
    sim::PathLive live;
    std::deque<std::string> events; // changes in what holds the unit up
    std::uint64_t seen = 0;         // the last answer taken in
    double next_request = 0;
};

const char* planner_name(sim::PathPlanner p) {
    switch (p) {
    case sim::PathPlanner::Walk:
        return "walk";
    case sim::PathPlanner::Vehicle:
        return "vehicle";
    case sim::PathPlanner::MapPath:
        return "map path";
    case sim::PathPlanner::Air:
        return "air";
    }
    return "?";
}

void note_changes(State& s, const sim::PathLive& now) {
    const sim::PathLive& was = s.live;
    auto event = [&](std::string text) {
        if (s.events.size() >= kKeptEvents) {
            s.events.pop_front();
        }
        s.events.push_back(std::move(text));
    };
    if ((now.gap >= 0) != (was.gap >= 0)) {
        event(now.gap >= 0 ? "Vehicle ahead (#" + std::to_string(now.blocker.value) + ")" : "Way ahead clear");
    }
    if (now.queued != was.queued) {
        event(now.queued ? "Held back" : "Moves on");
    }
    if ((now.overtake_time > 0) != (was.overtake_time > 0)) {
        event(now.overtake_time > 0 ? "Overtaking in the oncoming lane" : "Overtaking over");
    }
    if ((now.reverse_time > 0) != (was.reverse_time > 0) || now.backing != was.backing) {
        event(now.reverse_time > 0 || now.backing ? "Backs up" : "Drives forwards again");
    }
    if ((now.ghost_time > 0) != (was.ghost_time > 0)) {
        event(now.ghost_time > 0 ? "Passes through the blocker (gridlock)" : "Passing through over");
    }
    if (now.phasing != was.phasing) {
        event(now.phasing ? "Stuck: drives through everything" : "Unstuck");
    }
}

void take_answer(State& s, const net::PathDebug& answer) {
    if (answer.object != s.unit) {
        return;
    }
    note_changes(s, answer.live);
    s.live = answer.live;
    for (const sim::PathPlan& plan : answer.plans) {
        if (!s.plans.empty() && plan.serial <= s.plans.back().serial) {
            continue;
        }
        if (s.plans.size() >= kKeptPlans) {
            s.plans.pop_front();
        }
        s.plans.push_back(plan);
    }
}

const sim::PathPlan* shown_plan(const State& s) {
    for (const sim::PathPlan& plan : s.plans) {
        if (plan.serial == s.selected) {
            return &plan;
        }
    }
    return s.plans.empty() ? nullptr : &s.plans.back();
}

void draw_overlay(const State& s, const Scene& scene) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (size.x <= 0 || size.y <= 0 || !s.live.exists) {
        return;
    }
    const Painter paint = Painter::over(scene, size);

    const sim::PathLive& live = s.live;
    if (s.blocked && live.cell_size > 0) {
        const float h = live.cell_size * 0.45f;
        const ImU32 color = IM_COL32(255, 70, 70, 130);
        for (const Vec3& c : live.blocked_cells) {
            const Vec3 p = c + Vec3{0, 0, kLift * 0.5f};
            paint.line(p + Vec3{-h, -h, 0}, p + Vec3{h, h, 0}, color, 1);
            paint.line(p + Vec3{-h, h, 0}, p + Vec3{h, -h, 0}, color, 1);
        }
    }
    if (s.blocked) {
        for (const sim::PathBox& o : live.obstacles) {
            const ImU32 color = IM_COL32(60, 220, 255, 200);
            const Vec3 top = o.position + Vec3{0, 0, o.height};
            paint.box(o.position, o.heading, o.length, o.width, color, 1);
            paint.box(top, o.heading, o.length, o.width, color, 1);
            const Vec3 along{std::cos(o.heading) * o.length * 0.5f, std::sin(o.heading) * o.length * 0.5f, 0};
            const Vec3 across{std::sin(o.heading) * o.width * 0.5f, -std::cos(o.heading) * o.width * 0.5f, 0};
            for (const Vec3& corner : {along + across, along - across, -1.0f * along + across,
                                       -1.0f * along - across}) {
                const Vec3 lift{0, 0, kLift}; // as box() draws
                paint.line(o.position + corner + lift, top + corner + lift, color, 1);
            }
        }
    }
    if (const sim::PathPlan* plan = shown_plan(s)) {
        if (s.explored) {
            for (const Vec3& p : plan->explored) {
                paint.dot(p + Vec3{0, 0, kLift * 0.5f}, IM_COL32(90, 150, 255, 150), 2);
            }
        }
        if (s.raw) {
            paint.path(plan->raw, IM_COL32(255, 160, 30, 220), 2);
        }
        if (s.route) {
            paint.path(plan->route, IM_COL32(230, 90, 255, 200), 2);
        }
        paint.circle(plan->target, 50, IM_COL32(255, 255, 255, 255), 2);
        paint.text(plan->target + Vec3{0, 0, kLift}, IM_COL32_WHITE, plan->ok ? "target" : "target (no path)");
    }
    if (s.route && live.next < live.route.size()) { // what is left of it
        std::vector<Vec3> rest{live.position};
        rest.insert(rest.end(), live.route.begin() + live.next, live.route.end());
        paint.path(rest, IM_COL32(60, 255, 90, 255), 3);
    }
    if (s.box) {
        const ImU32 color = IM_COL32(255, 235, 40, 255);
        if (live.vehicle && live.length > 0) {
            paint.box(live.position, live.heading, live.length, live.width, color, 2);
        } else {
            paint.circle(live.position, std::max(live.radius, 10.0f), color, 2);
            if (live.cell_size > 0) { // the walk search sees a person as a point in a cell
                paint.box(live.position, 0, live.cell_size, live.cell_size, IM_COL32(255, 235, 40, 110), 1);
            }
        }
    }
    if (s.others) {
        for (const sim::PathBox& other : live.others) {
            const bool blocker = live.gap >= 0 && other.id == live.blocker;
            paint.box(other.position, other.heading, other.length, other.width,
                      blocker ? IM_COL32(255, 40, 40, 255) : IM_COL32(180, 180, 180, 170), blocker ? 3.0f : 1.0f);
        }
    }
}

void draw_path_panel(State& s, DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextDisabled("Simulation not running (start with --sim).");
        return;
    }
    if (!game->client().host()) {
        ImGui::TextDisabled("Only the host may ask for this.");
        return;
    }

    const sim::ObjectId selected =
        ctx.sim.selection().empty() ? sim::kNoObject : ctx.sim.selection().front();
    if (!s.locked && selected && selected != s.unit) {
        s.unit = selected;
        s.plans.clear();
        s.events.clear();
        s.live = {};
        s.selected = 0;
        s.next_request = 0;
    }
    if (!s.unit) {
        ImGui::TextUnformatted("Select a vehicle or person.");
        return;
    }

    if (const std::uint64_t serial = game->client().path_debug_serial(); serial != s.seen) {
        s.seen = serial;
        take_answer(s, game->client().path_debug());
    }
    if (const double now = ImGui::GetTime(); now >= s.next_request) {
        s.next_request = now + kRequestEvery;
        game->client().send(net::RequestPathDebug{s.unit, s.plans.empty() ? 0 : s.plans.back().serial});
    }

    ImGui::Text("Unit #%u", s.unit.value);
    ImGui::SameLine();
    ImGui::Checkbox("Lock", &s.locked);
    ImGui::Checkbox("Searched (blue)", &s.explored);
    ImGui::SameLine();
    ImGui::Checkbox("Raw (orange)", &s.raw);
    ImGui::SameLine();
    ImGui::Checkbox("Route (violet, green)", &s.route);
    ImGui::Checkbox("Collision box (yellow)", &s.box);
    ImGui::SameLine();
    ImGui::Checkbox("Blocked (red, cyan)", &s.blocked);
    ImGui::SameLine();
    ImGui::Checkbox("Vehicles near", &s.others);

    const sim::PathLive& live = s.live;
    if (!live.exists) {
        ImGui::TextDisabled("This object does not move.");
        return;
    }
    draw_overlay(s, ctx.scene);

    ImGui::SeparatorText("Now");
    if (live.vehicle) {
        ImGui::Text("Box %.0f x %.0f, speed %.0f, waypoint %u of %zu", live.length, live.width, live.speed,
                    live.next, live.route.size());
        if (live.gap >= 0) {
            ImGui::Text("Vehicle ahead: #%u, %.0f free", live.blocker.value, live.gap);
        } else {
            ImGui::TextUnformatted("Nothing ahead.");
        }
        ImGui::Text("Lane offset %.0f, blocked %.1f s, jammed %.1f s", live.lane_offset, live.blocked_time,
                    live.jam_time);
        ImGui::Text("%s%s%s%s%s%s", live.queued ? "held back  " : "",
                    live.overtake_time > 0 ? "overtaking  " : "", live.reverse_time > 0 ? "reversing  " : "",
                    live.backing ? "backing  " : "", live.ghost_time > 0 ? "passing through  " : "",
                    live.phasing ? "unsticking" : "");
    } else {
        ImGui::Text("Radius %.0f, speed %.0f, waypoint %u of %zu", live.radius, live.speed, live.next,
                    live.route.size());
    }

    ImGui::SeparatorText("Plans");
    if (s.plans.empty()) {
        ImGui::TextDisabled("None yet: give the unit an order.");
    }
    for (auto it = s.plans.rbegin(); it != s.plans.rend(); ++it) {
        const sim::PathPlan& plan = *it;
        const std::string label = "#" + std::to_string(plan.serial) + "  tick " + std::to_string(plan.tick) +
                                  "  " + planner_name(plan.planner) + (plan.ok ? "" : "  FAILED");
        const bool active = shown_plan(s) == &plan;
        if (ImGui::Selectable(label.c_str(), active)) {
            s.selected = it == s.plans.rbegin() ? 0 : plan.serial; // the newest: keep following
        }
    }
    if (const sim::PathPlan* plan = shown_plan(s)) {
        ImGui::SeparatorText("Decisions");
        for (const std::string& line : plan->log) {
            ImGui::Bullet();
            ImGui::TextWrapped("%s", line.c_str());
        }
        ImGui::Text("%.2f ms, %zu points", plan->milliseconds, plan->route.size());
    }
    if (!s.events.empty() && ImGui::CollapsingHeader("While moving")) {
        for (auto it = s.events.rbegin(); it != s.events.rend(); ++it) {
            ImGui::TextUnformatted(it->c_str());
        }
    }
}

} // namespace

void add_path_panels(DebugHud& hud) {
    auto state = std::make_shared<State>();
    hud.add_panel("Sim/Pathfinding", [state](DebugContext& ctx) { draw_path_panel(*state, ctx); });
}

} // namespace oe::viewer

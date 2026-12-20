#include "debug_hud.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"

#include "oe/sim/commands.hpp"
#include "oe/sim/nav_grid.hpp"
#include "oe/sim/road_graph.hpp"
#include "game_link.hpp"

#include "imgui.h"

#include <algorithm>
#include <iterator>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace oe::viewer {
namespace {

void help_marker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

const char* service_name(model::Service s) {
    switch (s) {
    case model::Service::Fire:
        return "Fire";
    case model::Service::Police:
        return "Police";
    case model::Service::Ambulance:
        return "Ambulance";
    case model::Service::Technical:
        return "Technical";
    case model::Service::Count:
        break;
    }
    return "Other";
}

void draw_sim_panel(DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextDisabled("Simulation not running (start with --sim).");
        return;
    }

    const GameLink::View view = game->view();
    if (!view.latest) {
        ImGui::TextDisabled("Waiting for first snapshot...");
        return;
    }
    const sim::Snapshot& snap = *view.latest;

    if (auto* lan = ctx.sim.lan(); lan && ImGui::CollapsingHeader("LAN", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Player %u (%s)", game->client().player().value,
                    game->client().host() ? "host" : "guest");
        if (ctx.sim.disconnected()) {
            ImGui::TextUnformatted("Connection lost. Retrying for up to one minute.");
        }
        if (game->client().host()) {
            ImGui::TextWrapped("Host fingerprint %s", lan->fingerprint().c_str());
            ImGui::TextDisabled(ctx.sim.online() ? "Guest IPs observed by the directory"
                                                : "Guest IPs observed by this host");
            int row = 0;
            for (const auto& address : lan->guests()) {
                ImGui::PushID(row++);
                ImGui::TextUnformatted(address.c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Ban IP for session")) {
                    (void)lan->ban(address);
                }
                ImGui::PopID();
            }
        }
    }

    // --- Execution & Speed ---
    if (ImGui::CollapsingHeader("Execution & Speed", ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool paused = game->paused();
        if (ImGui::Button(paused ? "Resume" : "Pause")) {
            game->set_paused(!paused);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(!paused);
        if (ImGui::Button("Step 1 tick")) {
            game->step();
        }
        ImGui::EndDisabled();
        help_marker("Pause stops the simulation thread; Step advances one fixed tick while paused.");

        float time_scale = static_cast<float>(game->time_scale());
        if (ImGui::SliderFloat("Viewer time scale", &time_scale, 0.01f, 16.0f, "%.2fx",
                               ImGuiSliderFlags_Logarithmic)) {
            game->set_time_scale(static_cast<double>(time_scale));
        }
        help_marker("Viewer-side tick rate multiplier (--sim-speed). Does not affect sim game_speed.");
        for (const float preset : {0.5f, 1.0f, 2.0f, 4.0f}) {
            ImGui::SameLine();
            char label[32];
            std::snprintf(label, sizeof(label), "%gx##ts", preset);
            if (ImGui::SmallButton(label)) {
                game->set_time_scale(preset);
            }
        }

        float game_speed = snap.game_speed;
        if (ImGui::SliderFloat("Game speed", &game_speed, 0.0f, 8.0f, "%.1fx")) {
            game->submit(sim::cmd::SetGameSpeed{game_speed});
        }
        help_marker("Simulation game speed (0 = in-game pause, commands still apply; 1 = normal; max 8).");
        for (const float preset : {0.0f, 1.0f, 2.0f, 4.0f}) {
            ImGui::SameLine();
            char label[32];
            std::snprintf(label, sizeof(label), "%g##gs", preset);
            if (ImGui::SmallButton(label)) {
                game->submit(sim::cmd::SetGameSpeed{preset});
            }
        }
    }

    // --- Time & Economy ---
    if (ImGui::CollapsingHeader("Time & Economy", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Tick: %" PRIu64 "  |  Sim time: %.1f s  |  %s", snap.tick, snap.time,
                    snap.night ? "Night" : "Day");

        float tod = static_cast<float>(snap.time_of_day);
        const int total_sec = static_cast<int>(std::floor(tod)) % 86400;
        const int hh = total_sec / 3600;
        const int mm = (total_sec % 3600) / 60;
        const int ss = total_sec % 60;
        char tod_fmt[32];
        std::snprintf(tod_fmt, sizeof(tod_fmt), "%02d:%02d:%02d", hh, mm, ss);
        if (ImGui::SliderFloat("Time of day", &tod, 0.0f, 86399.0f, tod_fmt)) {
            set_time_of_day(ctx, static_cast<double>(tod));
        }
        help_marker("Seconds after midnight [0, 86400).");

        int money = snap.money;
        if (ImGui::InputInt("Money", &money, 1000, 10000, ImGuiInputTextFlags_EnterReturnsTrue)) {
            game->submit(sim::cmd::SetMoney{money});
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+1k")) {
            game->submit(sim::cmd::AddMoney{1000});
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("+10k")) {
            game->submit(sim::cmd::AddMoney{10000});
        }
    }

    // --- Traffic, Squad & Overlays ---
    if (ImGui::CollapsingHeader("World, Traffic & Overlays", ImGuiTreeNodeFlags_DefaultOpen)) {
        bool traffic = snap.traffic_enabled;
        if (ImGui::Checkbox("Traffic spawners", &traffic)) {
            game->submit(sim::cmd::SetTrafficEnabled{traffic});
        }
        help_marker("Enable or disable map NPC traffic spawners (--traffic).");

        ImGui::SameLine();
        if (ImGui::Button("Spawn squad")) {
            ctx.sim.spawn_squad();
        }
        help_marker("Spawn test squad near the camera (--squad).");

        bool roads = ctx.sim.roads_shown();
        if (ImGui::Checkbox("Roads overlay (G)", &roads)) {
            ctx.sim.show_roads(ctx.scene, roads);
        }
        ImGui::SameLine();
        bool route = ctx.sim.route_shown();
        if (ImGui::Checkbox("Route overlay", &route)) {
            ctx.sim.show_route(route);
        }
        help_marker("Draw the selected unit's planned route.");
    }

    // --- Tick Cost Statistics ---
    if (ImGui::CollapsingHeader("Tick Cost Statistics", ImGuiTreeNodeFlags_DefaultOpen)) {
        const sim::TickStats st = game->last_stats();
        const float budget_ms = game->dt() * 1000.0f;
        ImGui::Text("Total: %.2f ms / %.0f ms budget", st.total_ms, budget_ms);
        ImGui::Text("  Commands: %.2f ms (%u applied)", st.commands_ms, st.commands);
        ImGui::Text("  Movement: %.2f ms (plan %.2f ms, %u routes, %u moving)", st.movement_ms,
                    st.planning_ms, st.routes_planned, st.moving);
        ImGui::Text("  Fire: %.2f ms  |  Physics: %.2f ms (%u bodies)", st.fire_ms, st.physics_ms, st.bodies);
        if (ImGui::TreeNodeEx("Profile (ms per tick, smoothed)", ImGuiTreeNodeFlags_DefaultOpen)) {
            struct Row {
                const char* name;
                double ms;
            };
            const Row rows[] = {{"timers (scripts)", st.timers_ms}, {"mission/doomed", st.mission_ms},
                                {"lod + vehicle index", st.lod_ms}, {"combat/gangsters/pursuits", st.combat_ms},
                                {"step movers", st.step_ms}, {"carry/stretchers/struggles", st.carry_ms},
                                {"ladders/hoses/lights", st.equipment_ms}, {"traffic", st.traffic_ms},
                                {"fire", st.fire_ms}, {"persons", st.persons_ms}, {"physics", st.physics_ms},
                                {"behaviour", st.behaviour_ms}, {"sounds/camera", st.sound_ms},
                                {"events dispatch", st.events_ms}};
            static double smooth[std::size(rows)] = {};
            for (std::size_t i = 0; i < std::size(rows); ++i) {
                smooth[i] += (rows[i].ms - smooth[i]) * 0.1;
                ImGui::ProgressBar(static_cast<float>(smooth[i] / std::max(0.01, double(budget_ms))),
                                   ImVec2(160, 0), "");
                ImGui::SameLine();
                ImGui::Text("%6.3f  %s", smooth[i], rows[i].name);
            }
            ImGui::TreePop();
        }
        ImGui::Text("Traffic tick: +%u spawned, -%u arrived, %u stuck", st.traffic_spawned,
                    st.traffic_arrived, st.traffic_stuck);
    }

    // --- Object Counts ---
    if (ImGui::CollapsingHeader("Object Counts", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto& kc = snap.kind_counts;
        ImGui::Text("World: %u Objects, %u Houses, %u OpenHouses, %u Vehicles, %u Persons", kc[0], kc[1],
                    kc[2], kc[3], kc[4]);
        ImGui::Text("Movers in snapshot: %zu  |  Traffic alive: %zu", snap.objects.size(),
                    snap.spawned.size());

        std::uint32_t busy = 0, traffic_m = 0, injured = 0, dead = 0, hidden = 0, in_veh = 0, in_house = 0,
                      airborne = 0, carried = 0;
        for (const sim::ObjectState& o : snap.objects) {
            if (o.flags & sim::kBusy)
                ++busy;
            if (o.flags & sim::kTraffic)
                ++traffic_m;
            if (o.flags & sim::kInjured)
                ++injured;
            if (o.flags & sim::kDead)
                ++dead;
            if (o.flags & sim::kHidden)
                ++hidden;
            if (o.flags & sim::kInVehicle)
                ++in_veh;
            if (o.flags & sim::kInHouse)
                ++in_house;
            if (o.flags & sim::kAirborne)
                ++airborne;
            if (o.flags & sim::kCarried)
                ++carried;
        }
        ImGui::Text("Mover flags: %u busy, %u traffic, %u injured, %u dead", busy, traffic_m, injured, dead);
        ImGui::Text("             %u hidden, %u in_veh, %u in_house, %u air, %u carried", hidden, in_veh,
                    in_house, airborne, carried);
    }

    // --- Navigation Stats ---
    if (ImGui::CollapsingHeader("Navigation (Read-Only)")) {
        const sim::RoadGraph& roads = game->roads();
        ImGui::Text("RoadGraph: %zu streets, %zu nodes, %zu edges, %zu components", roads.streets(),
                    roads.nodes().size(), roads.edges().size(), roads.components());
        const sim::NavGrid& grid = game->grid();
        ImGui::Text("NavGrid: %ux%u cells (%.0f u/cell), origin (%.0f, %.0f), %zu terrain types",
                    grid.width(), grid.height(), grid.cell_size(), grid.origin().x, grid.origin().y,
                    grid.types().size());
    }

    // --- Call Unit ---
    if (ImGui::CollapsingHeader("Call Unit")) {
        static char filter[64] = "";
        static bool free_call = true;
        ImGui::InputText("Filter", filter, sizeof(filter));
        ImGui::SameLine();
        ImGui::Checkbox("Free", &free_call);
        help_marker("Calls the unit at the map entry point (Free uses price 0).");

        const auto& callable = ctx.sim.callable();
        if (callable.empty()) {
            ImGui::TextDisabled("No callable units loaded.");
        } else {
            // EndChild belongs to every BeginChild, also to one scrolled out of view (false).
            const bool shown = ImGui::BeginChild("CallableUnits", ImVec2(0, 140), ImGuiChildFlags_Borders);
            for (std::size_t i = 0; shown && i < callable.size(); ++i) {
                const auto& u = callable[i];
                if (filter[0] != '\0') {
                    // Case-insensitive substring check.
                    auto it = std::search(u.prototype.begin(), u.prototype.end(), filter,
                                          filter + std::strlen(filter), [](char a, char b) {
                                              auto lo = [](char c) {
                                                  return c >= 'A' && c <= 'Z'
                                                             ? static_cast<char>(c - 'A' + 'a')
                                                             : c;
                                              };
                                              return lo(a) == lo(b);
                                          });
                    if (it == u.prototype.end()) {
                        continue;
                    }
                }
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton("Call")) {
                    ctx.sim.call_unit(u.id, u.service, free_call ? 0 : u.price, free_call);
                }
                ImGui::SameLine();
                ImGui::Text("[%s%s] %s", service_name(u.service), u.vehicle ? "" : "/P", u.prototype.c_str());
                ImGui::PopID();
            }
            ImGui::EndChild();
        }
    }
}

} // namespace

void set_time_of_day(DebugContext& ctx, double seconds) {
    if (auto* game = ctx.sim.game()) {
        game->submit(sim::cmd::SetTimeOfDay{static_cast<float>(seconds)});
    } else {
        ctx.scene.day_seconds = seconds;
    }
}

void add_sim_panels(DebugHud& hud) {
    hud.add_panel("Sim/Sim", draw_sim_panel);
}

} // namespace oe::viewer

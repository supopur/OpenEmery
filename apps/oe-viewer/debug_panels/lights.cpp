#include "debug_hud.hpp"
#include "light_tuning.hpp"
#include "panels.hpp"
#include "scene.hpp"
#include "sim_view.hpp"
#include "view_lights.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/model/light.hpp"
#include "oe/model/light_setup.hpp"
#include "oe/render/beacons.hpp"
#include "oe/render/graphics_settings.hpp"
#include "oe/render/lights.hpp"
#include "oe/sim/commands.hpp"
#include "oe/sim/lights.hpp"
#include "game_link.hpp"

#include "imgui.h"

#include <algorithm>
#include <cstdio>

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

void format_hhmm(double seconds, char* buf, std::size_t size) {
    int total_min = static_cast<int>(seconds / 60.0) % (24 * 60);
    if (total_min < 0) {
        total_min += 24 * 60;
    }
    std::snprintf(buf, size, "%02d:%02d", total_min / 60, total_min % 60);
}

const sim::ObjectLights* snapshot_lights(const sim::Snapshot& snap, sim::ObjectId id) {
    const auto it =
        std::lower_bound(snap.lights.begin(), snap.lights.end(), id,
                         [](const sim::ObjectLights& l, sim::ObjectId v) { return l.id.value < v.value; });
    return (it != snap.lights.end() && it->id == id) ? &*it : nullptr;
}

void draw_selection_section(DebugContext& ctx) {
    if (!ImGui::CollapsingHeader("Selection (--sim)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    GameLink* game = ctx.sim.game();
    if (!game) {
        ImGui::TextDisabled("Requires --sim");
        return;
    }
    const auto& sel = ctx.sim.selection();
    if (sel.empty()) {
        ImGui::TextDisabled("No selection");
        return;
    }
    const GameLink::View view = game->view();
    if (!view.latest) {
        ImGui::TextDisabled("Waiting for snapshot...");
        return;
    }
    const sim::Snapshot& snap = *view.latest;
    std::uint16_t any_groups = 0;
    for (sim::ObjectId id : sel) {
        if (const auto* lights = snapshot_lights(snap, id)) any_groups |= lights->groups;
    }

    ImGui::Text("Selected: %zu object(s)", sel.size());

    auto toggle_group = [&](const char* label, model::LightGroup group, sim::LightKind kind) {
        bool on = (any_groups & sim::light_bit(group)) != 0;
        if (ImGui::Checkbox(label, &on)) {
            const std::uint32_t val = on ? 1u : 0u;
            for (sim::ObjectId id : sel) {
                game->submit(sim::cmd::SetLight{id, kind, val});
            }
        }
    };

    toggle_group("Blue (F1)", model::LightGroup::Blue, sim::LightKind::Blue);
    ImGui::SameLine();
    toggle_group("Head (F2)", model::LightGroup::Head, sim::LightKind::Head);
    toggle_group("Brake", model::LightGroup::Brake, sim::LightKind::Brake);
    ImGui::SameLine();
    toggle_group("Special", model::LightGroup::Special, sim::LightKind::Special);
    bool search = false;
    for (const sim::SearchlightState& s : snap.searchlights) {
        search = search || std::find(sel.begin(), sel.end(), s.id) != sel.end();
    }
    if (ImGui::Checkbox("Searchlight", &search)) {
        for (sim::ObjectId id : sel) {
            game->submit(sim::cmd::SetLight{id, sim::LightKind::Searchlight, search ? 1u : 0u});
        }
    }
    help_marker("Special closes the road on a stationary ground vehicle and switches the searchlight "
                "on a helicopter.");

    if (game->client().host()) {
        ImGui::TextUnformatted("Traffic advisor");
        help_marker("Choose a direction relative to approaching traffic. Click the active mode to clear it. "
                    "Special still closes the road when no advisor mode is active.");
        const auto advisor = [&](const char* label, const char* group) {
            bool active = false;
            for (sim::ObjectId id : sel) {
                if (const auto* lights = snapshot_lights(snap, id)) {
                    const auto& groups = lights->on_groups;
                    active |= std::find(groups.begin(), groups.end(), group) != groups.end();
                }
            }
            if (ImGui::Checkbox(label, &active)) {
                for (sim::ObjectId id : sel) game->submit(sim::cmd::SetLightGroup{id, group, active});
            }
        };
        advisor("Left", "ta_left");
        ImGui::SameLine();
        advisor("Right", "ta_right");
        ImGui::SameLine();
        advisor("Center out", "ta_center");
        ImGui::SameLine();
        advisor("Road closed", "ta_closed");
    }

    const std::uint32_t blinker = ((any_groups & sim::light_bit(model::LightGroup::BlinkerLeft)) ? 1u : 0u) |
                                  ((any_groups & sim::light_bit(model::LightGroup::BlinkerRight)) ? 2u : 0u);
    ImGui::Text("Blinkers (F3):");
    auto blinker_btn = [&](const char* label, std::uint32_t mode) {
        ImGui::SameLine();
        const bool active = blinker == mode;
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::SmallButton(label)) {
            for (sim::ObjectId id : sel) {
                game->submit(sim::cmd::SetLight{id, sim::LightKind::Blinker, mode});
            }
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    };
    blinker_btn("Off", 0);
    blinker_btn("Left", 1);
    blinker_btn("Right", 2);
    blinker_btn("Hazard", 3);
}

// The groups, step patterns and beacons of the selected units' light sidecars.
void draw_setup_section(DebugContext& ctx) {
    GameLink* game = ctx.sim.game();
    if (!game || ctx.sim.selected_light_setups().empty() ||
        !ImGui::CollapsingHeader("Light sidecar (selection)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const GameLink::View view = game->view();
    if (!view.latest) {
        return;
    }
    for (const auto& [id, setup] : ctx.sim.selected_light_setups()) {
        ImGui::PushID(static_cast<int>(id.value));
        const sim::ObjectLights* state = snapshot_lights(*view.latest, id);
        ImGui::SeparatorText("Vehicle");
        ImGui::SameLine();
        ImGui::Text("%u", id.value);
        for (const model::LightGroupDef& group : setup->groups) {
            bool on = state && std::find(state->on_groups.begin(), state->on_groups.end(), group.name) !=
                                   state->on_groups.end();
            if (ImGui::Checkbox(group.name.c_str(), &on)) {
                game->submit(sim::cmd::SetLightGroup{id, group.name, on});
            }
            ImGui::SameLine();
            ImGui::TextDisabled("priority %d", group.priority);
        }
        const std::uint8_t sync_state = state ? state->sync : 0;
        bool synced = sync_state == 2 || (sync_state == 0 && setup->sync);
        if (ImGui::Checkbox("Synced to the world clock", &synced)) {
            game->submit(sim::cmd::SetLightSync{id, synced});
        }
        const double clock = ctx.sim.light_time() + (synced ? 0 : render::pattern_offset(id.value));
        for (const model::StepPattern& pattern : setup->patterns) {
            const std::uint32_t step = render::pattern_step(pattern.bpm, pattern.steps, clock);
            ImGui::Text("%s: step %u of %u", pattern.id.c_str(), step + 1, pattern.steps);
            for (const model::PatternRow& row : pattern.rows) {
                char cells[model::kMaxPatternSteps + 1] = {};
                for (std::uint32_t k = 0; k < pattern.steps && k < model::kMaxPatternSteps; ++k) {
                    const bool lit = ((row.on >> k) & 1) != 0;
                    cells[k] = k == step ? (lit ? '#' : '_') : (lit ? 'x' : '.');
                }
                const char* name = row.wigwag == model::WigWag::HeadLeft    ? "head left"
                                   : row.wigwag == model::WigWag::HeadRight ? "head right"
                                   : row.wigwag == model::WigWag::TailLeft  ? "tail left"
                                   : row.wigwag == model::WigWag::TailRight ? "tail right"
                                   : row.lights.empty()                     ? ""
                                                                            : row.lights.front().c_str();
                ImGui::TextDisabled("  %s %s", cells, name);
            }
        }
        for (const model::Beacon& beacon : setup->beacons) {
            ImGui::PushID(beacon.id.c_str());
            const std::span<const model::BeaconControl> controls =
                state ? std::span<const model::BeaconControl>(state->beacons)
                      : std::span<const model::BeaconControl>{};
            float angle = render::beacon_angle(beacon, controls, ctx.sim.light_time());
            bool frozen = false;
            for (const model::BeaconControl& c : controls) {
                frozen = (c.beacon.empty() || c.beacon == beacon.id) ? c.frozen : frozen;
            }
            ImGui::Text("Beacon %s", beacon.id.c_str());
            ImGui::SameLine();
            if (ImGui::Checkbox("Frozen", &frozen)) {
                game->submit(sim::cmd::SetBeacon{id, beacon.id,
                                                 frozen ? sim::BeaconOp::Freeze : sim::BeaconOp::Unfreeze});
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) {
                game->submit(sim::cmd::SetBeacon{id, beacon.id, sim::BeaconOp::Reset});
            }
            if (ImGui::SliderFloat("Aim", &angle, -180.0f, 180.0f, "%.0f deg")) {
                game->submit(sim::cmd::SetBeacon{id, beacon.id, sim::BeaconOp::Angle, angle});
            }
            ImGui::PopID();
        }
        ImGui::PopID();
    }
}

void draw_forced_section(ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Forced groups (all objects)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    auto bit_box = [&](const char* label, model::LightGroup g) {
        const std::uint16_t mask = sim::light_bit(g);
        bool on = (vl.forced_groups & mask) != 0;
        if (ImGui::Checkbox(label, &on)) {
            if (on) {
                vl.forced_groups |= mask;
            } else {
                vl.forced_groups &= static_cast<std::uint16_t>(~mask);
            }
        }
    };

    bit_box("Blue##force", model::LightGroup::Blue);
    ImGui::SameLine();
    bit_box("Head##force", model::LightGroup::Head);
    ImGui::SameLine();
    bit_box("Brake##force", model::LightGroup::Brake);
    ImGui::SameLine();
    bit_box("Special##force", model::LightGroup::Special);

    bit_box("Left##force", model::LightGroup::BlinkerLeft);
    ImGui::SameLine();
    bit_box("Right##force", model::LightGroup::BlinkerRight);
    ImGui::SameLine();
    const std::uint16_t hazard_mask =
        sim::light_bit(model::LightGroup::BlinkerLeft) | sim::light_bit(model::LightGroup::BlinkerRight);
    bool hazard = (vl.forced_groups & hazard_mask) == hazard_mask;
    if (ImGui::Checkbox("Hazard##force", &hazard)) {
        if (hazard) {
            vl.forced_groups |= hazard_mask;
        } else {
            vl.forced_groups &= static_cast<std::uint16_t>(~hazard_mask);
        }
    }
    ImGui::SameLine();
    bool search = (vl.forced_groups & kForcedSearch) != 0;
    if (ImGui::Checkbox("Search##force", &search)) {
        vl.forced_groups ^= kForcedSearch;
    }
    help_marker("As --lights search: searchlights of every helicopter that has one.");

    bit_box("Green##force", model::LightGroup::TrafficGreen);
    ImGui::SameLine();
    bit_box("Yellow##force", model::LightGroup::TrafficYellow);
    ImGui::SameLine();
    bit_box("Red##force", model::LightGroup::TrafficRed);
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {
        vl.forced_groups = 0;
    }
}

void draw_night_section(DebugContext& ctx) {
    if (!ImGui::CollapsingHeader("Time of day & night", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    double day_seconds = ctx.scene.day_seconds;
    bool night = ctx.scene.night();
    if (const GameLink* game = ctx.sim.game()) {
        if (const auto latest = game->view().latest) {
            day_seconds = latest->time_of_day;
            night = latest->night;
        }
    }
    char now_buf[16];
    format_hhmm(day_seconds, now_buf, sizeof(now_buf));
    ImGui::Text("Clock: %s  |  Night: %s", now_buf, night ? "Yes" : "No");
    if (ctx.scene.time_gradient) {
        char from_buf[16];
        char to_buf[16];
        format_hhmm(ctx.scene.day_cycle.night_from, from_buf, sizeof(from_buf));
        format_hhmm(ctx.scene.day_cycle.night_to, to_buf, sizeof(to_buf));
        ImGui::SameLine();
        ImGui::TextDisabled("(%s-%s)", from_buf, to_buf);
    } else {
        ImGui::TextDisabled("No time gradient (--time-of-day off or model view)");
    }
    if (ImGui::SmallButton("Day (12:00)")) {
        set_time_of_day(ctx, 12.0 * 3600.0);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Night (23:00)")) {
        set_time_of_day(ctx, 23.0 * 3600.0);
    }
    help_marker("Quick jump; full time-of-day slider lives in Sim/Sim.");
}

void draw_render_section(DebugContext& ctx, ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Passes & flash", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    // The same parts --light-parts chooses.
    unsigned parts = vl.parts;
    ImGui::CheckboxFlags("Coronas", &parts, render::kLightCoronas);
    ImGui::SameLine();
    ImGui::CheckboxFlags("Lit polygons", &parts, render::kLightPolygons);
    ImGui::SameLine();
    ImGui::CheckboxFlags("Radiation", &parts, render::kLightRadiation);
    vl.parts = static_cast<std::uint8_t>(parts);
    if (bool enhanced = vl.enhanced; ImGui::Checkbox("Better look (F4)", &enhanced)) {
        // As F4: the viewer's lights and the simulation's switch together.
        vl.enhanced = enhanced;
        if (ctx.model_lights) {
            ctx.model_lights->enhanced = enhanced;
        }
        ctx.sim.enhance_lights(enhanced);
    }
    help_marker("Lamps light their surroundings; off: the original's look (--lights legacy).");

    // Fields of the graphics settings (View/Graphics); main applies them to the lights.
    if (ctx.graphics) {
        render::GraphicsSettings& g = *ctx.graphics;
        ImGui::Checkbox("Beacons turn", &g.lights.beacons);
        help_marker("Rotating beacons of light sidecars; off: the lights they replace show (--beacons off).");
        using Emergency = render::ShadowSettings::Emergency;
        int casters = static_cast<int>(g.shadows.emergency);
        static_assert(static_cast<int>(Emergency::Off) == 0 && static_cast<int>(Emergency::Sidecar) == 1 &&
                      static_cast<int>(Emergency::All) == 2);
        if (ImGui::Combo("Emergency shadows", &casters, "off\0sidecar vehicles\0all vehicles\0")) {
            g.shadows.emergency = static_cast<Emergency>(casters);
        }
        help_marker("Which emergency lamps cast shadows (--emergency-shadows).");
    }

    ImGui::SliderFloat("Flash speed", &vl.flash_speed, 0.0f, 4.0f, "%.2fx");
    help_marker("Multiplier on flash curve time (0 freezes flashing).");
    ImGui::SameLine();
    if (ImGui::SmallButton("1x")) {
        vl.flash_speed = 1.0f;
    }
}

void draw_stats_section(DebugContext& ctx, const ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Counts drawn", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const drivers::FrameStats& gs = ctx.gpu.stats();
    ImGui::Text("GPU: %u light draws  |  %u corona slots", gs.light_draws, gs.corona_slots);

    const render::LightFrame* lf = vl.frame();
    if (!lf || lf->empty()) {
        ImGui::TextDisabled("No lit objects in view");
        return;
    }
    std::uint32_t coronas = 0;
    std::uint32_t poly_tris = 0;
    std::uint32_t rad_quads = 0;
    for (const render::LightDraw& d : lf->draws) {
        const render::LightSetRange& s = lf->library->set(d.set);
        coronas += d.count * s.corona_count;
        poly_tris += d.count * (s.brighten_count + s.darken_count) / 3;
        rad_quads += d.count * s.glow_count / 6;
    }
    ImGui::Text("Frame: %zu objects, %zu batches", lf->objects.size(), lf->draws.size());
    ImGui::Text("Emitters: %u coronas, %u poly tris, %u rad quads", coronas, poly_tris, rad_quads);
    if (lf->library) {
        ImGui::Text("Library: %zu sets, %zu records (%zu/%u corona, %zu/%u lightmap tex)",
                    lf->library->set_count(), lf->library->records().size(),
                    lf->library->corona_images().size(), render::kCoronaTextureLayers,
                    lf->library->lightmap_images().size(), render::kLightmapTextureLayers);
    }
}

// A measured cost against its budget, or that it is not measured yet.
void cost_line(const DebugContext& ctx, LightProbe::Variant without, float budget_ms) {
    const LightProbe* p = ctx.probe;
    if (!p || !p->done()) {
        ImGui::TextDisabled("GPU: not measured (budget %.1f ms)", budget_ms);
        return;
    }
    const float ms = p->median(LightProbe::All) - p->median(without);
    const ImVec4 colour = ms <= budget_ms ? ImVec4(0.5f, 0.9f, 0.5f, 1) : ImVec4(1.0f, 0.55f, 0.4f, 1);
    ImGui::TextColored(colour, "GPU: %+.2f ms (budget %.1f ms)", static_cast<double>(ms),
                       static_cast<double>(budget_ms));
}

double megabytes(std::uint32_t bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}

void draw_measure_section(DebugContext& ctx) {
    if (!ctx.probe || !ImGui::CollapsingHeader("GPU cost", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (ctx.probe->running()) {
        ImGui::TextDisabled("Measuring...");
    } else if (ImGui::Button("Measure")) {
        ctx.probe->start();
    }
    help_marker("Draws 720 frames, all features on and each one off in turn, waiting for the GPU after "
                "each, and compares the medians. Hold the camera still; off features read as about 0. "
                "The budgets are for the reference desktop GPU.");
}

void draw_lamp_map_section(DebugContext& ctx, ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Lamp map (baked street lamps)", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    bool on = !vl.no_lamps;
    if (ImGui::Checkbox("On##lampmap", &on)) {
        vl.no_lamps = !on;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Re-bake")) {
        vl.rebake_lamps();
    }
    const render::LampMap& map = vl.lamp_map();
    ImGui::Text("%zu lamps, %u chunks, %s, %.1f MB", map.lamps().size(), map.chunks(),
                map.baked() ? "baked" : "baking", megabytes(ctx.gpu.stats().lamp_map_bytes));
    cost_line(ctx, LightProbe::NoLampMap, 0.2f);
    help_marker("Without the map there are no lamp hero shadows either, so their cost is in this.");
}

void draw_hero_section(DebugContext& ctx, ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Hero shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (ctx.graphics) { // a field of the graphics settings, applied by main
        ImGui::Checkbox("On##hero", &ctx.graphics->shadows.light_shadows);
    }
    help_marker("As --light-shadows: off keeps the searchlight, unshadowed.");
    int limit = static_cast<int>(vl.hero_limit);
    if (ImGui::SliderInt("Most lights", &limit, 0, static_cast<int>(render::kMaxHeroLights))) {
        vl.hero_limit = static_cast<std::uint32_t>(limit);
    }
    std::size_t searchlights = 0;
    if (const GameLink* game = ctx.sim.game()) {
        if (const auto latest = game->view().latest) {
            searchlights = latest->searchlights.size();
        }
    }
    ImGui::Text("%u chosen, %zu searchlight(s) on", vl.hero_count(), searchlights);
    ImGui::Text("CPU: %.3f ms (budget 0.1 ms)", vl.hero_cpu_ms());
    cost_line(ctx, LightProbe::NoShadows, 0.5f);
}

void draw_extras_section(DebugContext& ctx) {
    if (!ctx.extras || !ImGui::CollapsingHeader("Bloom, wet road, fog", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    if (!ctx.graphics) {
        return;
    }
    LightExtras& e = *ctx.extras;
    render::LightSettings& l = ctx.graphics->lights; // the switches and quality: graphics settings
    const drivers::FrameStats& gs = ctx.gpu.stats();
    // The switch is a graphics setting; the amount is weather (--wet, --fog), for now set here.
    auto amount = [](const char* label, float& value, float max) {
        ImGui::PushID(label);
        ImGui::SliderFloat(label, &value, 0.0f, max, "%.2f");
        ImGui::PopID();
    };
    // On and off keep the strength chosen: off sets 0, on brings back the default.
    if (bool bloom_on = l.bloom > 0; ImGui::Checkbox("Bloom", &bloom_on)) {
        l.bloom = bloom_on ? 1.0f : 0.0f;
    }
    ImGui::SliderFloat("Strength##bloom", &l.bloom, 0.0f, 4.0f, "%.2f");
    int bloom_levels = l.bloom_levels;
    if (ImGui::SliderInt("Levels##bloom", &bloom_levels, 1, 6)) {
        l.bloom_levels = static_cast<std::uint8_t>(bloom_levels);
    }
    help_marker("Quality: halved textures; fewer give a tighter glow for less.");
    ImGui::Text("%.1f MB (budget 12 MB)", megabytes(gs.bloom_bytes));
    cost_line(ctx, LightProbe::NoBloom, 0.5f);
    ImGui::Separator();
    ImGui::Checkbox("Wet road", &l.wet_roads);
    amount("Wetness (weather)", e.wet, 1.0f);
    cost_line(ctx, LightProbe::NoWet, 0.4f);
    ImGui::Separator();
    ImGui::Checkbox("Fog light", &l.fog_light);
    amount("Fog (weather)", e.fog, 4.0f);
    int fog_divide = l.fog_divide;
    if (ImGui::SliderInt("Frame divided by##fog", &fog_divide, 2, 16)) {
        l.fog_divide = static_cast<std::uint8_t>(fog_divide);
    }
    help_marker("Quality: the fog's pass is this much smaller than the frame; higher is cheaper.");
    ImGui::Text("%.2f MB (budget 8 MB); rain alone adds a little mist", megabytes(gs.fog_bytes));
    cost_line(ctx, LightProbe::NoFog, 0.8f);
}

void draw_grid_section(DebugContext& ctx, const ViewLights& vl) {
    if (!ImGui::CollapsingHeader("Light grid", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const render::LightFrame* lf = vl.frame();
    ImGui::Text("Lights with surface light in view: %u", lf ? lf->surface_lights : 0);
    const drivers::ClusterStats c = ctx.gpu.cluster_stats();
    if (c.clusters == 0) {
        ImGui::TextDisabled("No grid (original's look, or nothing lit)");
        return;
    }
    ImGui::Text("Clusters lit: %u of %u", c.lit, c.clusters);
    ImGui::Text("Most lights in one: %u (a list holds %u)", c.most, c.capacity);
    if (c.full > 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.4f, 1), "Overflowing: %u clusters drop lights", c.full);
    } else {
        ImGui::TextUnformatted("No overflow");
    }
    ImGui::Text("Light memory on the GPU: %.1f MB", megabytes(ctx.gpu.stats().light_bytes));
}

void draw_lights_panel(DebugContext& ctx) {
    ViewLights* vl = ctx.sim.running() ? &ctx.sim.view_lights() : ctx.model_lights;
    draw_selection_section(ctx);
    draw_setup_section(ctx);
    if (vl) {
        draw_forced_section(*vl);
    }
    draw_night_section(ctx);
    if (vl) {
        draw_render_section(ctx, *vl);
        draw_stats_section(ctx, *vl);
    }
}

// What the enhanced look adds, with what each part costs.
void draw_features_panel(DebugContext& ctx) {
    ViewLights* vl = ctx.sim.running() ? &ctx.sim.view_lights() : ctx.model_lights;
    if (!vl) {
        return;
    }
    if (!vl->enhanced) {
        ImGui::TextDisabled("The original's look is on (F4): none of these is drawn");
    }
    draw_measure_section(ctx);
    draw_hero_section(ctx, *vl);
    draw_extras_section(ctx);
    draw_lamp_map_section(ctx, *vl);
    draw_grid_section(ctx, *vl);
}

} // namespace

void add_lights_panels(DebugHud& hud) {
    hud.add_panel("Lights/Lights", draw_lights_panel);
    hud.add_panel("Lights/Light features", draw_features_panel);
}

} // namespace oe::viewer
